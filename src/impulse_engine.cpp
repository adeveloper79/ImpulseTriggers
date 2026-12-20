#include "impulse_engine.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace imp {
namespace {

constexpr float kTau = 6.28318530717958647692f;
constexpr float kRadToDeg = 57.2957795130823208768f;

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint32_t gearForSpeed(float speed) {
    if (speed < 5.0f) return 1;
    if (speed < 12.0f) return 2;
    if (speed < 22.0f) return 3;
    if (speed < 35.0f) return 4;
    return 5;
}

float shape(float v, const Config& c) {
    if (std::isnan(v) || v <= 0.0f || c.gain <= 0.0f) return 0.0f;
    v *= c.gain;
    if (v < 0.02f) return 0.0f;
    return clampf(std::max(v, c.motorFloor), 0.0f, c.maxTrigger);
}

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lowerStr(const std::string& s) {
    std::string out = s;
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool parseBool(const std::string& v, bool fallback) {
    std::string lv = lowerStr(trim(v));
    if (lv == "1" || lv == "true" || lv == "yes" || lv == "on") return true;
    if (lv == "0" || lv == "false" || lv == "no" || lv == "off") return false;
    return fallback;
}

float parseFloat(const std::string& v, float fallback, float lo, float hi) {
    char* end = nullptr;
    float f = std::strtof(trim(v).c_str(), &end);
    if (end == v.c_str() || !std::isfinite(f)) return fallback;
    return clampf(f, lo, hi);
}

} // namespace

float Pulse::at(uint64_t nowMs) const {
    if (endMs <= startMs || nowMs >= endMs) return 0.0f;
    float t = static_cast<float>(nowMs >= startMs ? (nowMs - startMs) : 0) /
              static_cast<float>(endMs - startMs);
    return strength * (1.0f - clamp01(t));
}

Pulse Pulse::start(uint64_t nowMs, uint64_t durationMs, float s) {
    Pulse p;
    p.startMs = nowMs;
    p.endMs = nowMs + durationMs;
    p.strength = s;
    return p;
}

void Engine::reset() {
    *this = Engine{};
}

Triggers Engine::update(const Sample& s, const Config& c) {
    if (!s.valid) {
        reset();
        return Triggers{};
    }
    const float lateral = s.local[0];
    const float forward = s.local[1];
    const float vertical = s.local[2];

    if (!havePrev_) {
        reset();
        havePrev_ = true;
        prevMs_ = s.nowMs;
        prevSpeed_ = s.speed;
        prevForward_ = forward;
        prevVertical_ = vertical;
        wasAir_ = s.airborne;
        prevGear_ = gearForSpeed(s.speed);
        return Triggers{};
    }

    float dt = static_cast<float>(s.nowMs >= prevMs_ ? (s.nowMs - prevMs_) : 0) / 1000.0f;
    if (dt <= 0.0001f || dt > 0.15f) dt = 1.0f / 60.0f;
    prevMs_ = s.nowMs;

    const float speed = std::max(0.0f, s.speed);
    const float slip = std::atan2(std::fabs(lateral), std::max(std::fabs(forward), 2.5f)) * kRadToDeg;
    const float rawLong = (forward - prevForward_) / dt;
    aLong_ += (clampf(rawLong, -60.0f, 60.0f) - aLong_) * 0.25f;

    const float drop = prevSpeed_ - speed;
    if (c.crashes && !s.airborne && drop > 5.0f) {
        impact_ = Pulse::start(s.nowMs, 250, c.impactGain * clampf(drop / 20.0f, 0.3f, 1.0f));
    }
    if (c.landings && wasAir_ && !s.airborne) {
        landing_ = Pulse::start(s.nowMs, 180, c.landingGain * clampf(std::fabs(prevVertical_) / 15.0f, 0.2f, 1.0f));
    }
    const uint32_t gear = gearForSpeed(speed);
    if (c.shifts && gear > prevGear_ && s.throttle > 0.25f) {
        shift_ = Pulse::start(s.nowMs, 120, c.shiftGain * s.throttle);
    }
    prevGear_ = gear;

    const float throttle = clamp01(s.throttle);
    const float brake = clamp01(s.brake);

    // Left trigger: light brake hum + 15 Hz ABS pulses under hard braking/slip.
    float lt = 0.0f;
    if (c.braking) {
        if (!s.airborne && brake > 0.18f && speed > 3.0f) {
            lt = c.brakeGain * brake;
        }
        const bool absActive = !s.airborne && brake > c.absMinBrake && speed > 3.0f &&
                               (aLong_ < -c.absMinDecel || slip > c.absMinSlipDeg);
        if (absActive) {
            absPhase_ += kTau * std::max(c.absFreqHz, 1.0f) * dt;
            if (absPhase_ > kTau) absPhase_ -= kTau;
            lt = std::max(lt, c.absGain * brake * (0.5f + 0.5f * std::sin(absPhase_)));
        }
    }

    // Right trigger: launch traction loss, drift angle, upshifts, engine damage.
    float rt = 0.0f;
    if (c.traction) {
        if (!s.airborne && throttle > c.launchMinThrottle &&
            speed >= c.launchMinSpeed && speed < c.launchMaxSpeed && aLong_ > 1.0f) {
            rt = std::max(rt, c.launchGain * throttle * clamp01((aLong_ - 1.0f) / 5.0f));
        }
        if (!s.airborne && speed > c.driftMinSpeed && slip > c.driftMinAngle) {
            const float angle = clamp01((slip - c.driftMinAngle) / std::max(35.0f - c.driftMinAngle, 1.0f));
            rt = std::max(rt, c.driftGain * angle * clamp01(speed / 15.0f));
        }
    }
    if (c.damage && s.engineHealth < 0.4f && throttle > 0.1f) {
        damagePhase_ += kTau * 9.0f * dt;
        if (damagePhase_ > kTau) damagePhase_ -= kTau;
        rt = std::max(rt, c.damageGain * ((0.4f - s.engineHealth) / 0.4f) * throttle *
                              (0.5f + 0.5f * std::sin(damagePhase_)));
    }
    rt = std::max(rt, shift_.at(s.nowMs));

    const float both = std::max(impact_.at(s.nowMs), landing_.at(s.nowMs));
    lt = std::max(lt, both);
    rt = std::max(rt, both);

    prevSpeed_ = speed;
    prevForward_ = forward;
    prevVertical_ = vertical;
    wasAir_ = s.airborne;
    return Triggers{shape(lt, c), shape(rt, c)};
}

FourMotors testLevels(uint64_t nowMs) {
    uint64_t slot = nowMs % 12000;
    if (slot < 2000) return {0.0f, 0.0f, 1.0f, 0.0f};
    if (slot < 4000) return {0.0f, 0.0f, 0.0f, 1.0f};
    if (slot < 6000) return {0.0f, 0.0f, 1.0f, 1.0f};
    if (slot < 8000) return {0.5f, 0.5f, 0.0f, 0.0f};
    if (slot < 10000) return {1.0f, 1.0f, 1.0f, 1.0f};
    return {0.0f, 0.0f, 0.0f, 0.0f};
}

std::wstring moduleDir(void* hModule) {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(static_cast<HMODULE>(hModule), buf, MAX_PATH);
    std::wstring s(buf, len);
    size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? L".\\" : s.substr(0, slash + 1);
}

Config loadOrCreateConfig(const std::wstring& modDir) {
    Config cfg;
    const std::wstring path = modDir + L"ImpulseTriggers.ini";
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::ofstream out(path, std::ios::binary);
        if (out) {
            out << "# ImpulseTriggers for ViceHook (ported from Darner impulse.rs)\n"
                << "# Drives Xbox One/Series impulse trigger motors via Windows.Gaming.Input (~80 Hz).\n"
                << "# USB or Xbox Wireless Adapter recommended (Bluetooth may not expose trigger motors).\n"
                << "Enabled=1\n"
                << "Gain=1.0\n"
                << "Braking=1\n"
                << "Traction=1\n"
                << "Shifts=1\n"
                << "Damage=1\n"
                << "Crashes=1\n"
                << "Landings=1\n"
                << "MotorFloor=0.08\n"
                << "MaxTrigger=1.0\n"
                << "TestMode=0\n"
                << "LogReadings=0\n";
        }
        return cfg;
    }

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = lowerStr(trim(t.substr(0, eq)));
        std::string v = trim(t.substr(eq + 1));

        if (k == "enabled") cfg.enabled = parseBool(v, cfg.enabled);
        else if (k == "gain") cfg.gain = parseFloat(v, cfg.gain, 0.0f, 2.0f);
        else if (k == "braking") cfg.braking = parseBool(v, cfg.braking);
        else if (k == "traction") cfg.traction = parseBool(v, cfg.traction);
        else if (k == "shifts") cfg.shifts = parseBool(v, cfg.shifts);
        else if (k == "damage") cfg.damage = parseBool(v, cfg.damage);
        else if (k == "crashes") cfg.crashes = parseBool(v, cfg.crashes);
        else if (k == "landings") cfg.landings = parseBool(v, cfg.landings);
        else if (k == "motorfloor") cfg.motorFloor = parseFloat(v, cfg.motorFloor, 0.0f, 0.5f);
        else if (k == "maxtrigger") cfg.maxTrigger = parseFloat(v, cfg.maxTrigger, 0.0f, 1.0f);
        else if (k == "testmode") cfg.testMode = parseBool(v, cfg.testMode);
        else if (k == "logreadings") cfg.logReadings = parseBool(v, cfg.logReadings);
    }
    return cfg;
}

} // namespace imp
