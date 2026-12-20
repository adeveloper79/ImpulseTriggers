#pragma once
#include "impulse_engine.h"

#include <cstdint>

namespace imp {

class PadOutput {
public:
    void start(bool testMode);
    void stop(bool waitThread);

    void setTriggers(float lt, float rt);
    bool isDriving() const;
    bool testMode() const { return testMode_; }

    /// Reads XInput slot 0 triggers (0..1) for brake/throttle.
    static void readPadTriggers(float* outBrake, float* outThrottle);

private:
    static unsigned long __stdcall threadEntry(void* param);
    void run();

    void* stopEvent_ = nullptr;
    void* thread_ = nullptr;
    bool testMode_ = false;
};

} // namespace imp
