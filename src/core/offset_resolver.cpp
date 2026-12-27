#include "core/offset_resolver.hpp"

#include <Zydis/Zydis.h>

#include <vector>

namespace hoi4mt::core {

namespace {

struct DecodedInsn {
    uint64_t addr = 0;
    ZydisDecodedInstruction insn{};
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
};

std::vector<DecodedInsn> decode_window(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr, bool stop_on_int3) {

    std::vector<DecodedInsn> out;
    if (!code || max_bytes == 0) return out;

    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);

    out.reserve(max_bytes / 4);
    size_t off = 0;
    while (off < max_bytes) {
        DecodedInsn di{};
        di.addr = runtime_addr + off;
        const ZyanStatus st = ZydisDecoderDecodeFull(
            &decoder, code + off, max_bytes - off, &di.insn, di.ops);
        if (!ZYAN_SUCCESS(st) || di.insn.length == 0) {
            // Skip invalid/padding byte so decoding can continue past assert traps
            ++off;
            continue;
        }
        if (stop_on_int3 && di.insn.mnemonic == ZYDIS_MNEMONIC_INT3) {
            break;
        }
        out.push_back(di);
        off += di.insn.length;
    }
    return out;
}

bool is_non_stack_reg_disp(const ZydisDecodedOperand& op, uintptr_t& out_disp) noexcept {
    if (op.type != ZYDIS_OPERAND_TYPE_MEMORY) return false;
    if (op.mem.base == ZYDIS_REGISTER_NONE ||
        op.mem.base == ZYDIS_REGISTER_RSP ||
        op.mem.base == ZYDIS_REGISTER_RIP) {
        return false;
    }
    if (op.mem.index != ZYDIS_REGISTER_NONE) return false;
    if (!op.mem.disp.has_displacement || op.mem.disp.value <= 0 || op.mem.disp.value > 0x10000) {
        return false;
    }
    out_disp = static_cast<uintptr_t>(op.mem.disp.value);
    return true;
}

std::optional<uint64_t> resolve_direct_call_target(const DecodedInsn& di) noexcept {
    if (di.insn.mnemonic != ZYDIS_MNEMONIC_CALL) return std::nullopt;
    if (di.insn.operand_count_visible < 1) return std::nullopt;
    const auto& op0 = di.ops[0];
    if (op0.type != ZYDIS_OPERAND_TYPE_IMMEDIATE || !op0.imm.is_relative) {
        return std::nullopt;
    }
    ZyanU64 target = 0;
    if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&di.insn, &op0, di.addr, &target))) {
        return static_cast<uint64_t>(target);
    }
    return std::nullopt;
}

} // namespace

std::optional<WorkerEntryOffsets> OffsetResolver::extract_worker_entry_offsets(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, true);
    std::optional<uintptr_t> idx_off;
    std::optional<uintptr_t> prio_off;
    bool saw_first_call = false;

    for (const auto& di : insns) {
        if (di.insn.mnemonic == ZYDIS_MNEMONIC_CALL) {
            if (idx_off.has_value()) {
                saw_first_call = true;
            }
            continue;
        }
        if (di.insn.mnemonic == ZYDIS_MNEMONIC_MOV && di.insn.operand_count_visible >= 2) {
            const auto& dst = di.ops[0];
            const auto& src = di.ops[1];
            uintptr_t disp = 0;
            if (dst.type == ZYDIS_OPERAND_TYPE_REGISTER && src.size == 32 && is_non_stack_reg_disp(src, disp)) {
                if (!idx_off.has_value() && dst.reg.value == ZYDIS_REGISTER_EDX) {
                    idx_off = disp;
                } else if (saw_first_call && !prio_off.has_value() && dst.reg.value == ZYDIS_REGISTER_ECX) {
                    prio_off = disp;
                    break;
                }
            }
        }
    }

    if (idx_off && prio_off && *idx_off != *prio_off) {
        return WorkerEntryOffsets{ *idx_off, *prio_off };
    }
    return std::nullopt;
}

std::optional<uintptr_t> OffsetResolver::extract_wake_signal_state_offset(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, true);
    for (const auto& di : insns) {
        if (di.insn.mnemonic == ZYDIS_MNEMONIC_CMP && di.insn.operand_count_visible >= 2) {
            const auto& op0 = di.ops[0];
            const auto& op1 = di.ops[1];
            uintptr_t disp = 0;
            if (op0.size == 8 && is_non_stack_reg_disp(op0, disp) &&
                op1.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op1.imm.value.u == 2) {
                return disp;
            }
        }
    }
    return std::nullopt;
}

std::optional<uintptr_t> OffsetResolver::extract_gamestate_speed_offset(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, true);
    for (const auto& di : insns) {
        if (di.insn.mnemonic == ZYDIS_MNEMONIC_MOV && di.insn.operand_count_visible >= 2) {
            const auto& dst = di.ops[0];
            const auto& src = di.ops[1];
            uintptr_t disp = 0;
            if (dst.type == ZYDIS_OPERAND_TYPE_REGISTER && dst.reg.value == ZYDIS_REGISTER_EAX &&
                src.size == 32 && is_non_stack_reg_disp(src, disp)) {
                return disp;
            }
        }
    }
    return std::nullopt;
}

std::optional<uintptr_t> OffsetResolver::extract_gamestate_num_players_offset(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept {

    // Must decode past assert int3 traps inside CTickCommand::Execute!
    const auto insns = decode_window(code, max_bytes, runtime_addr, false);
    for (size_t i = 0; i + 1 < insns.size(); ++i) {
        const auto& di = insns[i];
        const auto& next = insns[i + 1];
        if (di.insn.mnemonic == ZYDIS_MNEMONIC_CMP && di.insn.operand_count_visible >= 2 &&
            next.insn.mnemonic == ZYDIS_MNEMONIC_JLE) {
            const auto& op0 = di.ops[0];
            const auto& op1 = di.ops[1];
            uintptr_t disp = 0;
            if (op0.size == 32 && is_non_stack_reg_disp(op0, disp) &&
                op1.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op1.imm.value.u == 1) {
                return disp;
            }
        }
    }
    return std::nullopt;
}

std::optional<IdlerPauseOffsets> OffsetResolver::extract_idler_pause_offsets(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr,
    uint64_t update_speed_timer_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, false);
    for (size_t i = 0; i < insns.size(); ++i) {
        const auto tgt = resolve_direct_call_target(insns[i]);
        if (!tgt || *tgt != update_speed_timer_addr) continue;

        // Walk backward up to 80 instructions from `call UpdateSpeedTimer` to locate the two
        // consecutive `cmp byte ptr [r13 + disp], 0; jne ...` guards (is_paused & modal_paused).
        std::vector<std::pair<ZydisRegister, uintptr_t>> byte_zero_cmps;
        const size_t min_idx = (i > 80) ? (i - 80) : 0;
        for (size_t j = min_idx; j + 1 < i; ++j) {
            const auto& di = insns[j];
            const auto& nxt = insns[j + 1];
            if (di.insn.mnemonic == ZYDIS_MNEMONIC_CMP && di.insn.operand_count_visible >= 2 &&
                nxt.insn.mnemonic == ZYDIS_MNEMONIC_JNZ) {
                const auto& op0 = di.ops[0];
                const auto& op1 = di.ops[1];
                uintptr_t disp = 0;
                if (op0.size == 8 && is_non_stack_reg_disp(op0, disp) &&
                    op1.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op1.imm.value.u == 0) {
                    byte_zero_cmps.emplace_back(op0.mem.base, disp);
                }
            }
        }

        // Look for the consecutive pair sharing the same non-stack base register (e.g. r13)
        for (size_t k = 0; k + 1 < byte_zero_cmps.size(); ++k) {
            if (byte_zero_cmps[k].first == byte_zero_cmps[k + 1].first &&
                byte_zero_cmps[k].second != byte_zero_cmps[k + 1].second &&
                (byte_zero_cmps[k + 1].second - byte_zero_cmps[k].second) <= 0x20) {
                return IdlerPauseOffsets{ byte_zero_cmps[k].second, byte_zero_cmps[k + 1].second };
            }
        }
    }
    return std::nullopt;
}

std::optional<uintptr_t> OffsetResolver::extract_gamestate_navy_mgr_offset(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr,
    uint64_t navy_daily_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, false);
    for (size_t i = 0; i < insns.size(); ++i) {
        const auto tgt = resolve_direct_call_target(insns[i]);
        if (!tgt || *tgt != navy_daily_addr) continue;

        // Walk backward up to 8 instructions to find `lea rcx, [reg + disp]` passed to GetNavyManager
        const size_t min_idx = (i > 8) ? (i - 8) : 0;
        for (size_t j = i; j-- > min_idx; ) {
            const auto& di = insns[j];
            if (di.insn.mnemonic == ZYDIS_MNEMONIC_LEA && di.insn.operand_count_visible >= 2) {
                const auto& dst = di.ops[0];
                const auto& src = di.ops[1];
                uintptr_t disp = 0;
                if (dst.type == ZYDIS_OPERAND_TYPE_REGISTER && dst.reg.value == ZYDIS_REGISTER_RCX &&
                    is_non_stack_reg_disp(src, disp)) {
                    return disp;
                }
            }
        }
    }
    return std::nullopt;
}

std::optional<ModifierDefLayout> OffsetResolver::extract_modifier_def_layout(
    const uint8_t* code, size_t max_bytes, uint64_t runtime_addr) noexcept {

    const auto insns = decode_window(code, max_bytes, runtime_addr, true);
    ModifierDefLayout out{};
    bool got_ptr = false;
    bool got_stride = false;
    bool got_dlc = false;
    bool got_flags = false;

    for (const auto& di : insns) {
        // 1. First `mov rcx, qword ptr [rip + disp]` -> global CModifierDef* table pointer
        if (!got_ptr && di.insn.mnemonic == ZYDIS_MNEMONIC_MOV && di.insn.operand_count_visible >= 2) {
            const auto& dst = di.ops[0];
            const auto& src = di.ops[1];
            if (dst.type == ZYDIS_OPERAND_TYPE_REGISTER && dst.reg.value == ZYDIS_REGISTER_RCX &&
                src.type == ZYDIS_OPERAND_TYPE_MEMORY && src.mem.base == ZYDIS_REGISTER_RIP && src.size == 64) {
                ZyanU64 abs_addr = 0;
                if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&di.insn, &src, di.addr, &abs_addr))) {
                    out.defs_global_ptr_addr = static_cast<uintptr_t>(abs_addr);
                    got_ptr = true;
                }
            }
        }
        // 2. `imul r14, rax, 0x78` -> CModifierDef stride
        else if (got_ptr && !got_stride && di.insn.mnemonic == ZYDIS_MNEMONIC_IMUL && di.insn.operand_count_visible == 3) {
            const auto& imm = di.ops[2];
            if (imm.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && imm.imm.value.u >= 0x40 && imm.imm.value.u <= 0x200) {
                out.def_stride = static_cast<uintptr_t>(imm.imm.value.u);
                got_stride = true;
            }
        }
        // 3. `cmp dword ptr [r14 + rcx + 0x68], edi` -> dlc_mask offset
        else if (got_stride && !got_dlc && di.insn.mnemonic == ZYDIS_MNEMONIC_CMP && di.insn.operand_count_visible >= 2) {
            const auto& op0 = di.ops[0];
            if (op0.type == ZYDIS_OPERAND_TYPE_MEMORY && op0.size == 32 &&
                op0.mem.index != ZYDIS_REGISTER_NONE && op0.mem.disp.has_displacement &&
                op0.mem.disp.value > 0 && static_cast<uintptr_t>(op0.mem.disp.value) < out.def_stride) {
                out.dlc_mask_off = static_cast<uintptr_t>(op0.mem.disp.value);
                got_dlc = true;
            }
        }
        // 4. `mov ecx, dword ptr [r14 + rcx + 0x60]` -> flags offset
        else if (got_dlc && !got_flags && di.insn.mnemonic == ZYDIS_MNEMONIC_MOV && di.insn.operand_count_visible >= 2) {
            const auto& dst = di.ops[0];
            const auto& src = di.ops[1];
            if (dst.type == ZYDIS_OPERAND_TYPE_REGISTER && dst.reg.value == ZYDIS_REGISTER_ECX &&
                src.type == ZYDIS_OPERAND_TYPE_MEMORY && src.size == 32 &&
                src.mem.index != ZYDIS_REGISTER_NONE && src.mem.disp.has_displacement &&
                src.mem.disp.value > 0 && static_cast<uintptr_t>(src.mem.disp.value) < out.def_stride) {
                out.flags_off = static_cast<uintptr_t>(src.mem.disp.value);
                got_flags = true;
                break;
            }
        }
    }

    if (got_ptr && got_stride && got_dlc && got_flags) {
        return out;
    }
    return std::nullopt;
}

} // namespace hoi4mt::core
