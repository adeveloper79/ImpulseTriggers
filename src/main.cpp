#include "impulse_engine.h"
#include "wgi_pad.h"

#include "main.h"
#include "natives.h"

#include <windows.h>

#include <cstdio>

namespace {

HMODULE g_module = nullptr;
imp::Config g_cfg;
imp::Engine g_engine;
imp::PadOutput g_output;
bool g_started = false;
ULONGLONG g_startMs = 0;
ULONGLONG g_lastLogMs = 0;

// Verified GTA VI 1.0.2.1 native hashes (matching Darner impulse.rs & ViceHook natives.h).
constexpr uint64_t kPlayerPedId = 0x6471F11FF69D8A77ull;
constexpr uint64_t kGetVehiclePedIsIn = 0xE5D157829F6B52FEull;
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFull;
constexpr uint64_t kGetEntitySpeedVector = 0x95BE623A0D24F67Eull;
constexpr uint64_t kIsEntityInAir = 0xB68DFF497791C813ull;
constexpr uint64_t kGetVehicleEngineHealth = 0xBC4DDF7E6F240053ull;

bool bool8(uint64_t v) { return (v & 0xFF) != 0; }

void tickVehicle() {
    if (!g_cfg.enabled || g_cfg.testMode) {
        g_engine.reset();
        g_output.setTriggers(0.0f, 0.0f);
        return;
    }

    const ULONGLONG nowMs = GetTickCount64() - g_startMs;
    const Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me)) {
        g_engine.reset();
        g_output.setTriggers(0.0f, 0.0f);
        return;
    }

    const Vehicle veh = PED::GET_VEHICLE_PED_IS_USING(me, FALSE);
    imp::Sample sample;
    sample.nowMs = nowMs;

    if (veh.valid() && ENTITY::DOES_ENTITY_EXIST(veh)) {
        const float speed = vh::invoke<float>(kGetEntitySpeed, veh);
        const bool air = bool8(vh::invoke<uint64_t>(kIsEntityInAir, veh));
        const float health = vh::invoke<float>(kGetVehicleEngineHealth, veh);
        // Invoke directly with Entity (natives.h wrapper incorrectly typed p0 as Vector3).
        const Vector3 local = vh::invoke<Vector3>(kGetEntitySpeedVector, veh, TRUE);

        float brake = 0.0f, throttle = 0.0f;
        imp::PadOutput::readPadTriggers(&brake, &throttle);

        sample.valid = true;
        sample.airborne = air;
        sample.speed = speed;
        sample.local[0] = local.x;
        sample.local[1] = local.y;
        sample.local[2] = local.z;
        sample.engineHealth = (health > 1.0f) ? (health / 1000.0f) : health;
        sample.throttle = throttle;
        sample.brake = brake;
    }

    const imp::Triggers tr = g_engine.update(sample, g_cfg);
    g_output.setTriggers(tr.left, tr.right);

    if (g_cfg.logReadings && (nowMs - g_lastLogMs) >= 1000) {
        g_lastLogMs = nowMs;
        char msg[256];
        std::snprintf(msg, sizeof(msg),
                      "[ImpulseTriggers] veh=%d speed=%.1f air=%d hp=%.2f gas=%.2f brk=%.2f local=(%.1f,%.1f,%.1f) out=(%.2f,%.2f)",
                      sample.valid ? 1 : 0, sample.speed, sample.airborne ? 1 : 0, sample.engineHealth,
                      sample.throttle, sample.brake, sample.local[0], sample.local[1], sample.local[2],
                      tr.left, tr.right);
        logLine(msg);
    }
}

void scriptMain() {
    if (!g_started) {
        g_started = true;
        g_startMs = GetTickCount64();
        g_cfg = imp::loadOrCreateConfig(imp::moduleDir(g_module));

        const bool nativesOk = nativeExists(kPlayerPedId) && nativeExists(kGetVehiclePedIsIn) &&
                               nativeExists(kGetEntitySpeed) && nativeExists(kGetEntitySpeedVector) &&
                               nativeExists(kIsEntityInAir) && nativeExists(kGetVehicleEngineHealth);

        char msg[256];
        std::snprintf(msg, sizeof(msg),
                      "[ImpulseTriggers] loaded (enabled=%d gain=%.2f test=%d natives=%d)",
                      g_cfg.enabled ? 1 : 0, g_cfg.gain, g_cfg.testMode ? 1 : 0, nativesOk ? 1 : 0);
        logLine(msg);

        if (g_cfg.enabled && (nativesOk || g_cfg.testMode)) {
            g_output.start(g_cfg.testMode);
        }
    }

    for (;;) {
        tickVehicle();
        WAIT(0);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hModule;
        DisableThreadLibraryCalls(hModule);
        scriptRegister(hModule, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(hModule);
        g_output.stop(lpReserved == nullptr);
    }
    return TRUE;
}
