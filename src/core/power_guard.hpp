#pragma once

namespace hoi4mt::core {

struct PowerGuardResult {
    bool eco_qos_disabled = false;
    bool timer_throttle_disabled = false;
};

// Pillar 4A: Disables Windows 11 EcoQoS background CPU throttling and timer resolution coalescing
// for the hoi4.exe process (zero hooks; fails safely on older OS versions).
PowerGuardResult disable_windows_bg_throttling() noexcept;

} // namespace hoi4mt::core
