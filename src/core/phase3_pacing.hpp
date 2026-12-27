#pragma once

#include "core/config.hpp"

#include <cstdint>

namespace hoi4mt::core {

// Pure, lock-free decision state for Phase 3A Adaptive Speed-5 Frame-Budget Tick Pacing.
// Separated into a pure struct so all 7 safety guards can be rigorously unit-tested.
struct Speed5FrameState {
    int32_t num_players = 1;       // [CGameState + 0x104]: <= 1 is Singleplayer
    int32_t game_speed = 0;        // [CGameState + 0x4bc]: 4 is Speed 5
    bool is_paused = true;         // [CInGameIdler + 0x6c1] != 0
    bool is_modal_blocked = false; // [CInGameIdler + 0x6c4] != 0
    bool input_pending = false;    // GetQueueStatus(QS_KEY | QS_MOUSEBUTTON) != 0
    bool tick_advanced = false;    // HourlyUpdate actually executed in the previous tick
    bool daily_occurred = false;   // DailyUpdate executed in the previous tick
};

struct Speed5PacingDecision {
    bool should_continue = false;
    enum class StopReason : uint8_t {
        Continue = 0,
        Disabled,
        MaxTicksReached,
        NotSingleplayer,
        NotSpeed5,
        PausedOrModal,
        InputPending,
        TickDidNotAdvance,
        DailyBoundary,
        BudgetExceeded,
    } reason = StopReason::Disabled;
};

[[nodiscard]] inline Speed5PacingDecision evaluate_speed5_next_tick(
    const Phase3Config& cfg,
    int ticks_done_this_frame,
    double elapsed_frame_ms,
    double estimated_next_tick_ms,
    const Speed5FrameState& st) noexcept {

    if (!cfg.enable_speed5_frame_pacing || cfg.speed5_max_ticks_per_frame <= 1) {
        return { false, Speed5PacingDecision::StopReason::Disabled };
    }
    if (ticks_done_this_frame >= cfg.speed5_max_ticks_per_frame) {
        return { false, Speed5PacingDecision::StopReason::MaxTicksReached };
    }
    if (!st.tick_advanced) {
        return { false, Speed5PacingDecision::StopReason::TickDidNotAdvance };
    }
    if (st.num_players > 1) {
        return { false, Speed5PacingDecision::StopReason::NotSingleplayer };
    }
    if (st.game_speed != 4) {
        return { false, Speed5PacingDecision::StopReason::NotSpeed5 };
    }
    if (st.is_paused || st.is_modal_blocked) {
        return { false, Speed5PacingDecision::StopReason::PausedOrModal };
    }
    if (st.input_pending) {
        return { false, Speed5PacingDecision::StopReason::InputPending };
    }
    if (cfg.stop_batch_on_daily && st.daily_occurred) {
        return { false, Speed5PacingDecision::StopReason::DailyBoundary };
    }

    // Reserve frame budget for rendering + UI responsiveness.
    // Predict next tick duration using smoothed EMA (with a small floor of 0.5ms to avoid runaway).
    const double est = (estimated_next_tick_ms > 0.5) ? estimated_next_tick_ms : 0.5;
    if ((elapsed_frame_ms + est) > cfg.speed5_frame_budget_ms) {
        return { false, Speed5PacingDecision::StopReason::BudgetExceeded };
    }
    return { true, Speed5PacingDecision::StopReason::Continue };
}

[[nodiscard]] inline bool should_throttle_alert_update(
    const Phase3Config& cfg,
    const Speed5FrameState& st,
    int64_t now_qpc,
    int64_t last_run_qpc,
    int64_t min_interval_qpc) noexcept {

    if (cfg.speed5_alert_interval_ms <= 0 || min_interval_qpc <= 0) {
        return false;
    }
    if (st.num_players > 1 || st.game_speed != 4 || st.is_paused || st.is_modal_blocked || st.input_pending) {
        return false;
    }
    if (last_run_qpc == 0) {
        return false;
    }
    return (now_qpc - last_run_qpc) < min_interval_qpc;
}

} // namespace hoi4mt::core
