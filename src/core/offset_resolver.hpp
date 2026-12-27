#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace hoi4mt::core {

struct WorkerEntryOffsets {
    uintptr_t worker_index = 0;    // expected ~0x38
    uintptr_t worker_priority = 0; // expected ~0x3c
};

struct IdlerPauseOffsets {
    uintptr_t is_paused = 0;    // expected ~0x6c1
    uintptr_t modal_paused = 0; // expected ~0x6c4
};

struct ModifierDefLayout {
    uintptr_t defs_global_ptr_addr = 0; // address of global CModifierDef* pointer
    uintptr_t def_stride = 0;           // expected 0x78
    uintptr_t dlc_mask_off = 0;         // expected 0x68
    uintptr_t flags_off = 0;            // expected 0x60
};

// Pillar 4D: Cross-version automatic struct-offset extraction via Zydis x86-64 disassembly.
// Eliminates all hardcoded struct field offsets so future HOI4 patches either adapt seamlessly
// or fail-safe sleep the affected hook without reading shifted memory.
class OffsetResolver {
public:
    // Extracts [rcx + disp1] (worker_index) and [rbx + disp2] (worker_priority) from CTaskWorker::ThreadEntry.
    [[nodiscard]] static std::optional<WorkerEntryOffsets> extract_worker_entry_offsets(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept;

    // Extracts [rbx + disp] from `cmp byte ptr [reg + disp], 2` inside CTaskWorker::Sleep.
    [[nodiscard]] static std::optional<uintptr_t> extract_wake_signal_state_offset(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept;

    // Extracts [rcx + disp] from `mov eax, dword ptr [rcx + disp]` inside CGameState::UpdateSpeedTimer.
    [[nodiscard]] static std::optional<uintptr_t> extract_gamestate_speed_offset(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept;

    // Extracts [reg + disp] from `cmp dword ptr [reg + disp], 1; jle ...` inside CTickCommand::Execute.
    [[nodiscard]] static std::optional<uintptr_t> extract_gamestate_num_players_offset(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept;

    // Locates `call update_speed_timer_addr` inside CInGameIdler::Idle and walks backward to extract
    // the two `cmp byte ptr [r13 + disp], 0` guard offsets (is_paused & modal_paused).
    [[nodiscard]] static std::optional<IdlerPauseOffsets> extract_idler_pause_offsets(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr,
        uint64_t update_speed_timer_addr) noexcept;

    // Locates `call navy_daily_addr` inside CGameState::DailyUpdate and walks backward to extract
    // `lea rcx, [reg + disp]` (m_pStrategicNavy offset).
    [[nodiscard]] static std::optional<uintptr_t> extract_gamestate_navy_mgr_offset(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr,
        uint64_t navy_daily_addr) noexcept;

    // Extracts global CModifierDef* address, stride (0x78), dlc_mask offset (0x68), and flags offset (0x60)
    // directly from CModifier::GetValue machine code via Zydis.
    [[nodiscard]] static std::optional<ModifierDefLayout> extract_modifier_def_layout(
        const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept;
};

} // namespace hoi4mt::core
