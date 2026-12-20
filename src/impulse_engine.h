#pragma once
#include <cstdint>
#include <string>

namespace imp {

struct Sample {
    bool valid = false;
    bool airborne = false;
    float speed = 0.0f;       // m/s
    float local[3] = {};      // right (lateral), forward, up (m/s)
    float engineHealth = 1.0f;// 0..1
    float throttle = 0.0f;    // 0..1
    float brake = 0.0f;       // 0..1
    uint64_t nowMs = 0;
};

struct Config {
    bool enabled = true;
    float gain = 1.0f;        // 0..2
    bool braking = true;
    bool traction = true;
    bool shifts = true;
    bool damage = true;
    bool crashes = true;
    bool landings = true;
    bool testMode = false;
    bool logReadings = false;

    float brakeGain = 0.14f;
    float absFreqHz = 15.0f;
    float absMinBrake = 0.55f;
    float absGain = 0.25f;
    float absMinDecel = 3.0f;
    float absMinSlipDeg = 6.0f;
    float launchMinThrottle = 0.75f;
    float launchGain = 0.45f;
    float launchMinSpeed = 1.0f;
    float launchMaxSpeed = 22.0f;
    float driftMinAngle = 8.0f;
    float driftGain = 0.55f;
    float driftMinSpeed = 8.0f;
    float shiftGain = 0.28f;
    float damageGain = 0.22f;
    float impactGain = 0.60f;
    float landingGain = 0.55f;
    float motorFloor = 0.08f;
    float maxTrigger = 1.0f;
};

struct Triggers {
    float left = 0.0f;
    float right = 0.0f;
};

struct FourMotors {
    float low = 0.0f;
    float high = 0.0f;
    float lt = 0.0f;
    float rt = 0.0f;
};

struct Pulse {
    uint64_t startMs = 0;
    uint64_t endMs = 0;
    float strength = 0.0f;

    float at(uint64_t nowMs) const;
    static Pulse start(uint64_t nowMs, uint64_t durationMs, float s);
};

class Engine {
public:
    void reset();
    Triggers update(const Sample& s, const Config& c);

private:
    bool havePrev_ = false;
    uint64_t prevMs_ = 0;
    float prevSpeed_ = 0.0f;
    float prevForward_ = 0.0f;
    float prevVertical_ = 0.0f;
    float aLong_ = 0.0f;
    bool wasAir_ = false;
    uint32_t prevGear_ = 1;
    float absPhase_ = 0.0f;
    float damagePhase_ = 0.0f;
    Pulse shift_;
    Pulse impact_;
    Pulse landing_;
};

FourMotors testLevels(uint64_t nowMs);
std::wstring moduleDir(void* hModule);
Config loadOrCreateConfig(const std::wstring& modDir);

} // namespace imp
