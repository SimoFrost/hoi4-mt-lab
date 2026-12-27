#include "core/power_guard.hpp"

#include <windows.h>

namespace hoi4mt::core {

PowerGuardResult disable_windows_bg_throttling() noexcept {
    PowerGuardResult res{};

    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0; // Explicitly opt OUT of EcoQoS efficiency throttling
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
        res.eco_qos_disabled = true;
    }

#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
    PROCESS_POWER_THROTTLING_STATE timer_state{};
    timer_state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    timer_state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    timer_state.StateMask = 0; // Preserve high-resolution wait/timer precision when backgrounded
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &timer_state, sizeof(timer_state))) {
        res.timer_throttle_disabled = true;
    }
#endif

    return res;
}

} // namespace hoi4mt::core
