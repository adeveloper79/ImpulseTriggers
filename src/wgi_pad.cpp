#include "wgi_pad.h"

#include <windows.h>
#include <xinput.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <windows.gaming.input.h>

extern "C" void __cdecl logLine(const char* utf8);

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <vector>

using Microsoft::WRL::ComPtr;
using ABI::Windows::Foundation::Collections::IVectorView;
using ABI::Windows::Gaming::Input::Gamepad;
using ABI::Windows::Gaming::Input::GamepadVibration;
using ABI::Windows::Gaming::Input::IGamepad;
using ABI::Windows::Gaming::Input::IGamepadStatics;

namespace imp {
namespace {

using XInputSetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

std::atomic<bool> g_driving{false};
std::atomic<bool> g_xinputSeen{false};
std::atomic<uint32_t> g_grip{0}; // (low << 16) | high
std::atomic<uint32_t> g_ltBits{0};
std::atomic<uint32_t> g_rtBits{0};

struct IatSlot {
    void** slot = nullptr;
    void* original = nullptr;
};

std::vector<IatSlot> g_hooks;
XInputSetStateFn g_origXInputSetState = nullptr;

float loadAtomicFloat(const std::atomic<uint32_t>& a) {
    uint32_t bits = a.load(std::memory_order_relaxed);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return std::isfinite(f) ? f : 0.0f;
}

void storeAtomicFloat(std::atomic<uint32_t>& a, float v) {
    if (!std::isfinite(v)) v = 0.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    a.store(bits, std::memory_order_relaxed);
}

bool isXInputDllName(const char* name) {
    if (!name) return false;
    return _stricmp(name, "xinput1_4.dll") == 0 ||
           _stricmp(name, "xinput1_3.dll") == 0 ||
           _stricmp(name, "xinput9_1_0.dll") == 0 ||
           _stricmp(name, "xinput1_2.dll") == 0 ||
           _stricmp(name, "xinput1_1.dll") == 0;
}

DWORD WINAPI hookedXInputSetState(DWORD userIndex, XINPUT_VIBRATION* pVib) {
    if (userIndex == 0 && pVib) {
        g_xinputSeen.store(true, std::memory_order_relaxed);
        uint32_t packed = (uint32_t(pVib->wLeftMotorSpeed) << 16) | uint32_t(pVib->wRightMotorSpeed);
        g_grip.store(packed, std::memory_order_relaxed);
        if (g_driving.load(std::memory_order_acquire)) {
            return ERROR_SUCCESS;
        }
    }
    return g_origXInputSetState ? g_origXInputSetState(userIndex, pVib) : ERROR_DEVICE_NOT_CONNECTED;
}

void hookModuleXInput(HMODULE mod) {
    if (!mod) return;
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return;

    auto* impDesc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; impDesc->Name; ++impDesc) {
        const char* dllName = reinterpret_cast<const char*>(base + impDesc->Name);
        if (!isXInputDllName(dllName)) continue;

        auto* origThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (impDesc->OriginalFirstThunk ? impDesc->OriginalFirstThunk : impDesc->FirstThunk));
        auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + impDesc->FirstThunk);

        for (; origThunk->u1.AddressOfData; ++origThunk, ++thunk) {
            bool match = false;
            if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) {
                // XInputSetState is ordinal 3 on xinput1_x / xinput9_1_0.
                match = (IMAGE_ORDINAL(origThunk->u1.Ordinal) == 3);
            } else {
                auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
                match = (std::strcmp(reinterpret_cast<const char*>(ibn->Name), "XInputSetState") == 0);
            }
            if (!match) continue;

            void** slot = reinterpret_cast<void**>(&thunk->u1.Function);
            if (*slot == reinterpret_cast<void*>(&hookedXInputSetState)) continue;

            DWORD oldProt = 0;
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                IatSlot saved;
                saved.slot = slot;
                saved.original = *slot;
                if (!g_origXInputSetState) {
                    g_origXInputSetState = reinterpret_cast<XInputSetStateFn>(saved.original);
                }
                *slot = reinterpret_cast<void*>(&hookedXInputSetState);
                DWORD tmp = 0;
                VirtualProtect(slot, sizeof(void*), oldProt, &tmp);
                g_hooks.push_back(saved);
            }
        }
    }
}

void installXInputHooks() {
    hookModuleXInput(GetModuleHandleW(nullptr));
    hookModuleXInput(GetModuleHandleW(L"SDL3.dll"));
    if (!g_hooks.empty()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "[ImpulseTriggers] hooked %zu XInputSetState IAT slot(s)", g_hooks.size());
        logLine(buf);
    }
}

void removeXInputHooks() {
    for (const IatSlot& h : g_hooks) {
        DWORD oldProt = 0;
        if (VirtualProtect(h.slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            *h.slot = h.original;
            DWORD tmp = 0;
            VirtualProtect(h.slot, sizeof(void*), oldProt, &tmp);
        }
    }
    g_hooks.clear();
}

bool singleXboxPadConnected() {
    int count = 0;
    bool slot0 = false;
    for (DWORD s = 0; s < 4; ++s) {
        XINPUT_STATE st = {};
        if (XInputGetState(s, &st) == ERROR_SUCCESS) {
            ++count;
            if (s == 0) slot0 = true;
        }
    }
    return count == 1 && slot0;
}

ComPtr<IGamepad> findSingleWgiPad(IGamepadStatics* statics) {
    if (!statics || !singleXboxPadConnected()) return nullptr;
    ComPtr<IVectorView<Gamepad*>> pads;
    if (FAILED(statics->get_Gamepads(&pads)) || !pads) return nullptr;
    unsigned int size = 0;
    if (FAILED(pads->get_Size(&size)) || size != 1) return nullptr;
    ComPtr<IGamepad> pad;
    if (FAILED(pads->GetAt(0, &pad)) || !pad) return nullptr;
    return pad;
}

void sendVibration(IGamepad* pad, double low, double high, double lt, double rt) {
    if (!pad) return;
    GamepadVibration vib = {};
    vib.LeftMotor = low < 0.0 ? 0.0 : (low > 1.0 ? 1.0 : low);
    vib.RightMotor = high < 0.0 ? 0.0 : (high > 1.0 ? 1.0 : high);
    vib.LeftTrigger = lt < 0.0 ? 0.0 : (lt > 1.0 ? 1.0 : lt);
    vib.RightTrigger = rt < 0.0 ? 0.0 : (rt > 1.0 ? 1.0 : rt);
    pad->put_Vibration(vib);
}

} // namespace

void PadOutput::readPadTriggers(float* outBrake, float* outThrottle) {
    if (outBrake) *outBrake = 0.0f;
    if (outThrottle) *outThrottle = 0.0f;
    XINPUT_STATE st = {};
    if (XInputGetState(0, &st) != ERROR_SUCCESS) return;
    if (outBrake) *outBrake = static_cast<float>(st.Gamepad.bLeftTrigger) / 255.0f;
    if (outThrottle) *outThrottle = static_cast<float>(st.Gamepad.bRightTrigger) / 255.0f;
}

void PadOutput::setTriggers(float lt, float rt) {
    storeAtomicFloat(g_ltBits, lt);
    storeAtomicFloat(g_rtBits, rt);
}

bool PadOutput::isDriving() const {
    return g_driving.load(std::memory_order_acquire);
}

void PadOutput::start(bool testMode) {
    if (thread_) return;
    testMode_ = testMode;
    installXInputHooks();
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = CreateThread(nullptr, 0, &PadOutput::threadEntry, this, 0, nullptr);
}

void PadOutput::stop(bool waitThread) {
    g_driving.store(false, std::memory_order_release);
    storeAtomicFloat(g_ltBits, 0.0f);
    storeAtomicFloat(g_rtBits, 0.0f);

    if (stopEvent_) SetEvent(static_cast<HANDLE>(stopEvent_));
    if (thread_) {
        if (waitThread) {
            WaitForSingleObject(static_cast<HANDLE>(thread_), 2000);
        }
        CloseHandle(static_cast<HANDLE>(thread_));
        thread_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
    if (waitThread) {
        removeXInputHooks();
    }
}

unsigned long __stdcall PadOutput::threadEntry(void* param) {
    static_cast<PadOutput*>(param)->run();
    return 0;
}

void PadOutput::run() {
    HRESULT hrInit = RoInitialize(RO_INIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(hrInit);

    const wchar_t* className = RuntimeClass_Windows_Gaming_Input_Gamepad;
    HSTRING hName = nullptr;
    ComPtr<IGamepadStatics> statics;
    if (SUCCEEDED(WindowsCreateString(className, static_cast<UINT32>(std::wcslen(className)), &hName))) {
        RoGetActivationFactory(hName, __uuidof(IGamepadStatics), reinterpret_cast<void**>(statics.GetAddressOf()));
        WindowsDeleteString(hName);
    }

    if (!statics) {
        logLine("[ImpulseTriggers] Windows.Gaming.Input.Gamepad factory unavailable");
        if (needUninit) RoUninitialize();
        return;
    }

    const ULONGLONG tStart = GetTickCount64();
    ULONGLONG lastLookMs = 0;
    bool firstLook = true;
    bool saidWaiting = false;
    bool sentTriggerNonZero = false;
    ComPtr<IGamepad> pad;

    for (;;) {
        if (WaitForSingleObject(static_cast<HANDLE>(stopEvent_), 12) == WAIT_OBJECT_0) {
            break;
        }

        const ULONGLONG nowMs = GetTickCount64();
        if (firstLook || (nowMs - lastLookMs) >= 2000) {
            firstLook = false;
            lastLookMs = nowMs;
            ComPtr<IGamepad> found = findSingleWgiPad(statics.Get());
            if (!pad && found) {
                logLine("[ImpulseTriggers] Xbox pad connected via Windows.Gaming.Input (impulse triggers active)");
                saidWaiting = false;
            } else if (pad && !found) {
                sendVibration(pad.Get(), 0.0, 0.0, 0.0, 0.0);
                sentTriggerNonZero = false;
                logLine("[ImpulseTriggers] Xbox pad lost; grips returned to host");
            } else if (!pad && !found && !saidWaiting && singleXboxPadConnected()) {
                saidWaiting = true;
                logLine("[ImpulseTriggers] waiting for Windows.Gaming.Input to expose the single Xbox pad");
            }
            pad = found;
            g_driving.store(pad != nullptr && (testMode_ || g_xinputSeen.load(std::memory_order_relaxed)),
                            std::memory_order_release);
        }

        if (!pad) continue;

        double low = 0.0, high = 0.0, lt = 0.0, rt = 0.0;
        if (testMode_) {
            FourMotors m = testLevels(nowMs - tStart);
            low = m.low;
            high = m.high;
            lt = m.lt;
            rt = m.rt;
            g_driving.store(true, std::memory_order_release);
            sendVibration(pad.Get(), low, high, lt, rt);
            sentTriggerNonZero = (lt > 0.0 || rt > 0.0);
            continue;
        }

        lt = loadAtomicFloat(g_ltBits);
        rt = loadAtomicFloat(g_rtBits);

        if (g_xinputSeen.load(std::memory_order_relaxed)) {
            g_driving.store(true, std::memory_order_release);
            const uint32_t packed = g_grip.load(std::memory_order_relaxed);
            low = double((packed >> 16) & 0xFFFFu) / 65535.0;
            high = double(packed & 0xFFFFu) / 65535.0;
            sendVibration(pad.Get(), low, high, lt, rt);
            sentTriggerNonZero = (lt > 0.0 || rt > 0.0);
        } else {
            // Host may be using SDL3/WGI directly: only send trigger updates when active
            // (plus one trailing zero clear), preserving existing grip motor values.
            if (lt > 0.0 || rt > 0.0) {
                GamepadVibration cur = {};
                if (SUCCEEDED(pad->get_Vibration(&cur))) {
                    low = cur.LeftMotor;
                    high = cur.RightMotor;
                }
                sendVibration(pad.Get(), low, high, lt, rt);
                sentTriggerNonZero = true;
            } else if (sentTriggerNonZero) {
                GamepadVibration cur = {};
                if (SUCCEEDED(pad->get_Vibration(&cur))) {
                    low = cur.LeftMotor;
                    high = cur.RightMotor;
                }
                sendVibration(pad.Get(), low, high, 0.0, 0.0);
                sentTriggerNonZero = false;
            }
        }
    }

    if (pad) {
        sendVibration(pad.Get(), 0.0, 0.0, 0.0, 0.0);
    }
    g_driving.store(false, std::memory_order_release);
    if (needUninit) RoUninitialize();
}

} // namespace imp
