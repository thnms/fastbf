#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ir.hpp"

inline void emit_nasm(std::ostream& out, const Program& prog, const CompileOptions& opts) {
    const auto& program = prog.code;
    const auto& linear_loops = prog.linear_loops;
    const auto& const_strings = prog.const_strings;
    bool no_output = opts.no_output;
    bool use_avx2 = opts.use_avx2;
    bool opt_size = opts.opt_size;
    std::size_t tape_size = opts.tape_size;
    constexpr bool is_win = (current_os == OSType::WindowsNT);
    const bool is_u16 = (tape_size == 65536);

    bool uses_print_string = false;
    bool uses_trap_inf = false;
    for (const auto& inst : program) {
        if (inst.op == OpCode::PrintString && !no_output) {
            uses_print_string = true;
        }
        if (inst.op == OpCode::TrapInfLoop) {
            uses_trap_inf = true;
        }
    }

    // Deduplicate identical strings in .rodata when opt_size is enabled.
    std::vector<std::size_t> str_canonical(const_strings.size(), 0);
    std::vector<bool> str_is_canon(const_strings.size(), true);
    if (uses_print_string) {
        if (opt_size) {
            std::unordered_map<std::string, std::size_t> seen;
            for (std::size_t i = 0; i < const_strings.size(); ++i) {
                auto [it, inserted] = seen.emplace(const_strings[i], i);
                str_canonical[i] = it->second;
                str_is_canon[i] = inserted;
            }
        } else {
            for (std::size_t i = 0; i < const_strings.size(); ++i) {
                str_canonical[i] = i;
            }
        }
    }

    out << "BITS 64\n";
    out << "section .bss\n";
    out << "    tape: resb " << tape_size << "\n\n";

    if (uses_print_string || uses_trap_inf) {
        out << "section .rodata\n";
        if (uses_print_string) {
            for (std::size_t i = 0; i < const_strings.size(); ++i) {
                if (!str_is_canon[i]) continue;
                const auto& str = const_strings[i];
                out << "    str_" << i << ": db ";
                if (str.empty()) {
                    out << "0";
                } else {
                    for (std::size_t j = 0; j < str.size(); ++j) {
                        out << static_cast<unsigned int>(static_cast<std::uint8_t>(str[j]));
                        if (j + 1 < str.size()) {
                            out << ", ";
                        }
                    }
                }
                out << "\n";
            }
        }
        if (uses_trap_inf) {
            out << "    inf_msg: db \"[fastbf] Error: Infinite loop detected at runtime!\", 0\n";
        }
        out << "\n";
    }

    out << "section .text\n";
    out << "    global main\n";
    out << "    extern putchar, getchar";
    if (uses_print_string) {
        out << ", fwrite, " << (is_win ? "__acrt_iob_func" : "stdout");
    }
    if (uses_trap_inf) {
        out << ", puts, exit";
    }
    out << "\n\n";

    out << "main:\n";
    out << "    push rbx\n";
    out << "    push r12\n";
    out << "    push r13\n";
    out << "    push r14\n";
    out << "    sub rsp, " << (is_win ? 40 : 8) << "\n";
    out << "    lea rbx, [rel tape]\n";
    if constexpr (is_win) {
        out << "    mov r12, putchar\n";
        out << "    mov r13, getchar\n";
    } else {
        out << "    mov r12, [rel putchar wrt ..got]\n";
        out << "    mov r13, [rel getchar wrt ..got]\n";
    }
    out << "    xor r14d, r14d\n\n";

    auto emit_wrap_edx = [&](std::uint32_t pos_offset) {
        out << "    lea edx, [r14 + " << pos_offset << "]\n";
        if (is_u16) {
            out << "    movzx edx, dx\n";
        } else {
            out << "    lea eax, [rdx - " << tape_size << "]\n";
            out << "    cmp edx, " << tape_size << "\n";
            out << "    cmovae edx, eax\n";
        }
    };

    auto emit_move_r14 = [&](std::uint32_t amount, bool forward) {
        amount %= static_cast<std::uint32_t>(tape_size);
        if (amount == 0) {
            return;
        }
        if (forward) {
            out << "    add r14d, " << amount << "\n";
            if (is_u16) {
                out << "    movzx r14d, r14w\n";
            } else {
                out << "    lea edx, [r14 - " << tape_size << "]\n";
                out << "    cmp r14d, " << tape_size << "\n";
                out << "    cmovae r14d, edx\n";
            }
        } else {
            out << "    sub r14d, " << amount << "\n";
            if (is_u16) {
                out << "    movzx r14d, r14w\n";
            } else {
                out << "    lea edx, [r14 + " << tape_size << "]\n";
                out << "    cmovc r14d, edx\n";
            }
        }
    };

    auto emit_scale_cl_eax = [&](std::int8_t factor, bool& is_negated) {
        std::int32_t sf = static_cast<std::int32_t>(factor);
        std::int32_t af = (sf < 0) ? -sf : sf;
        int shift = blob::pow2_shift(af);
        if (shift >= 1) {
            out << "    movzx eax, cl\n";
            if (shift == 1) {
                out << "    add eax, eax\n";
            } else {
                out << "    shl eax, " << shift << "\n";
            }
            is_negated = (sf < 0);
        } else {
            out << "    movzx eax, cl\n";
            out << "    imul eax, eax, " << static_cast<int>(factor) << "\n";
            is_negated = false;
        }
    };

    struct PendingCellOp {
        bool is_set = false;
        std::uint8_t value = 0;
    };

    std::int32_t ptr_off = 0;
    std::map<std::int32_t, PendingCellOp> pending;
    std::vector<std::size_t> loop_stack;
    std::size_t label_counter = 0;

    auto flush_pending = [&] {
        bool has_cached_edx = false;
        std::uint32_t cached_edx = 0;

        for (const auto& [off, op] : pending) {
            std::uint32_t pos_off = blob::normalize_offset(off, tape_size);
            const char* addr = "[rbx + r14]";
            if (pos_off != 0) {
                if (!has_cached_edx || cached_edx != pos_off) {
                    emit_wrap_edx(pos_off);
                    cached_edx = pos_off;
                    has_cached_edx = true;
                }
                addr = "[rbx + rdx]";
            }

            if (op.is_set) {
                out << "    mov byte " << addr << ", " << static_cast<unsigned int>(op.value) << "\n";
            } else if (op.value != 0) {
                auto signed_val = static_cast<std::int8_t>(op.value);
                if (signed_val == 1) {
                    out << "    inc byte " << addr << "\n";
                } else if (signed_val == -1) {
                    out << "    dec byte " << addr << "\n";
                } else {
                    out << "    add byte " << addr << ", " << static_cast<unsigned int>(op.value) << "\n";
                }
            }
        }
        pending.clear();

        if (ptr_off > 0) {
            if (std::cmp_less_equal(ptr_off, tape_size / 2)) {
                emit_move_r14(static_cast<std::uint32_t>(ptr_off), true);
            } else {
                emit_move_r14(static_cast<std::uint32_t>(tape_size - ptr_off), false);
            }
        }
        ptr_off = 0;
    };

    std::vector<std::uint32_t> match_bracket;
    if (!opt_size) {
        match_bracket.assign(program.size(), 0);
        std::vector<std::uint32_t> bstack;
        for (std::size_t i = 0; i < program.size(); ++i) {
            if (program[i].op == OpCode::LoopStart) {
                bstack.push_back(static_cast<std::uint32_t>(i));
            } else if (program[i].op == OpCode::LoopEnd && !bstack.empty()) {
                std::uint32_t open = bstack.back();
                bstack.pop_back();
                match_bracket[open] = static_cast<std::uint32_t>(i);
                match_bracket[i] = open;
            }
        }
    }

    auto try_emit_cached_loop_nasm = [&](std::size_t open_idx, std::size_t close_idx) -> bool {
        static constexpr const char* reg8_names[4] = { "r8b", "r9b", "r10b", "r11b" };
        static constexpr const char* reg32_names[4] = { "r8d", "r9d", "r10d", "r11d" };

        std::int32_t ptr = 0;
        std::vector<std::int32_t> loop_entry_ptr;
        std::map<std::int32_t, std::size_t> freq;
        std::map<std::int32_t, bool> dirty;

        auto bump_ptr = [&](std::int64_t delta) {
            std::int64_t mod = (static_cast<std::int64_t>(ptr) + delta) % static_cast<std::int64_t>(tape_size);
            if (mod < 0) mod += static_cast<std::int64_t>(tape_size);
            ptr = static_cast<std::int32_t>(mod);
        };

        auto touch = [&](std::int32_t off, bool is_write, std::size_t weight) {
            auto norm = static_cast<std::int32_t>(blob::normalize_offset(off, tape_size));
            freq[norm] += weight;
            if (is_write) dirty[norm] = true;
        };

        loop_entry_ptr.push_back(0);
        touch(0, false, 1);

        for (std::size_t i = open_idx + 1; i < close_idx; ++i) {
            const auto& inner = program[i];
            std::size_t weight = 1U + (loop_entry_ptr.size() * 4U);
            switch (inner.op) {
                case OpCode::Move: bump_ptr(inner.arg); break;
                case OpCode::MoveBack: bump_ptr(-static_cast<std::int64_t>(inner.arg)); break;
                case OpCode::Add:
                case OpCode::Set: touch(ptr, true, weight); break;
                case OpCode::LoopStart: loop_entry_ptr.push_back(ptr); touch(ptr, false, weight); break;
                case OpCode::LoopEnd:
                    if (loop_entry_ptr.empty() || ptr != loop_entry_ptr.back()) return false;
                    touch(ptr, false, weight);
                    loop_entry_ptr.pop_back();
                    break;
                case OpCode::MoveCell:
                    touch(ptr, true, weight);
                    touch(ptr + static_cast<std::int32_t>(inner.arg), true, weight);
                    break;
                case OpCode::LinearLoop:
                    touch(ptr, true, weight);
                    for (const auto& [rel_off, factor] : linear_loops[inner.arg]) {
                        if (factor != 0) touch(ptr + rel_off, true, weight);
                    }
                    break;
                case OpCode::Print:
                case OpCode::Input:
                case OpCode::ScanRight:
                case OpCode::ScanLeft:
                case OpCode::TrapInfLoop:
                case OpCode::PrintString:
                    return false;
            }
        }

        if (loop_entry_ptr.size() != 1 || ptr != loop_entry_ptr.back() || freq.empty()) {
            return false;
        }

        std::vector<std::pair<std::int32_t, std::size_t>> ranked(freq.begin(), freq.end());
        std::ranges::sort(ranked, [](const auto& a, const auto& b) { return a.second > b.second; });

        std::map<std::int32_t, std::uint8_t> reg_map;
        std::vector<std::pair<std::int32_t, std::uint8_t>> cached_list;
        std::size_t num_regs = std::min<std::size_t>(4, ranked.size());
        for (std::size_t r = 0; r < num_regs; ++r) {
            auto reg_id = static_cast<std::uint8_t>(r);
            reg_map[ranked[r].first] = reg_id;
            cached_list.emplace_back(ranked[r].first, reg_id);
        }

        std::size_t outer_id = label_counter++;
        out << "    cmp byte [rbx + r14], 0\n";
        out << "    je .L" << outer_id << "_end\n";

        for (const auto& [off, reg_id] : cached_list) {
            if (off == 0) {
                out << "    mov " << reg8_names[reg_id] << ", byte [rbx + r14]\n";
            } else {
                emit_wrap_edx(static_cast<std::uint32_t>(off));
                out << "    mov " << reg8_names[reg_id] << ", byte [rbx + rdx]\n";
            }
        }

        out << ".L" << outer_id << "_start:\n";
        ptr = 0;
        std::vector<std::size_t> inner_ids;
        bool has_cached_edx = false;
        std::uint32_t cached_edx = 0;

        auto ensure_edx = [&](std::uint32_t off) {
            if (!has_cached_edx || cached_edx != off) {
                emit_wrap_edx(off);
                cached_edx = off;
                has_cached_edx = true;
            }
        };

        for (std::size_t i = open_idx + 1; i < close_idx; ++i) {
            const auto& inner = program[i];
            auto cur_off = static_cast<std::int32_t>(blob::normalize_offset(ptr, tape_size));
            switch (inner.op) {
                case OpCode::Move: bump_ptr(inner.arg); break;
                case OpCode::MoveBack: bump_ptr(-static_cast<std::int64_t>(inner.arg)); break;
                case OpCode::Add: {
                    auto sval = static_cast<std::int8_t>(inner.arg);
                    if (sval == 0) break;
                    if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                        const char* rname = reg8_names[it->second];
                        if (sval == 1) out << "    inc " << rname << "\n";
                        else if (sval == -1) out << "    dec " << rname << "\n";
                        else out << "    add " << rname << ", " << static_cast<unsigned int>(static_cast<std::uint8_t>(sval)) << "\n";
                    } else {
                        const char* addr = "[rbx + r14]";
                        if (cur_off != 0) {
                            ensure_edx(static_cast<std::uint32_t>(cur_off));
                            addr = "[rbx + rdx]";
                        }
                        if (sval == 1) out << "    inc byte " << addr << "\n";
                        else if (sval == -1) out << "    dec byte " << addr << "\n";
                        else out << "    add byte " << addr << ", " << static_cast<unsigned int>(static_cast<std::uint8_t>(sval)) << "\n";
                    }
                    break;
                }
                case OpCode::Set: {
                    auto uval = static_cast<std::uint8_t>(inner.arg);
                    if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                        if (uval == 0) out << "    xor " << reg32_names[it->second] << ", " << reg32_names[it->second] << "\n";
                        else out << "    mov " << reg8_names[it->second] << ", " << static_cast<unsigned int>(uval) << "\n";
                    } else {
                        const char* addr = "[rbx + r14]";
                        if (cur_off != 0) {
                            ensure_edx(static_cast<std::uint32_t>(cur_off));
                            addr = "[rbx + rdx]";
                        }
                        out << "    mov byte " << addr << ", " << static_cast<unsigned int>(uval) << "\n";
                    }
                    break;
                }
                case OpCode::LoopStart: {
                    has_cached_edx = false;
                    std::size_t lid = label_counter++;
                    inner_ids.push_back(lid);
                    if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                        out << "    test " << reg8_names[it->second] << ", " << reg8_names[it->second] << "\n";
                    } else {
                        if (cur_off == 0) out << "    cmp byte [rbx + r14], 0\n";
                        else {
                            emit_wrap_edx(static_cast<std::uint32_t>(cur_off));
                            out << "    cmp byte [rbx + rdx], 0\n";
                        }
                    }
                    out << "    je .L" << lid << "_end\n";
                    out << ".L" << lid << "_start:\n";
                    break;
                }
                case OpCode::LoopEnd: {
                    has_cached_edx = false;
                    std::size_t lid = inner_ids.back();
                    inner_ids.pop_back();
                    if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                        out << "    test " << reg8_names[it->second] << ", " << reg8_names[it->second] << "\n";
                    } else {
                        if (cur_off == 0) out << "    cmp byte [rbx + r14], 0\n";
                        else {
                            emit_wrap_edx(static_cast<std::uint32_t>(cur_off));
                            out << "    cmp byte [rbx + rdx], 0\n";
                        }
                    }
                    out << "    jne .L" << lid << "_start\n";
                    out << ".L" << lid << "_end:\n";
                    break;
                }
                case OpCode::MoveCell:
                case OpCode::LinearLoop: {
                    has_cached_edx = false;
                    if (auto src_it = reg_map.find(cur_off); src_it != reg_map.end()) {
                        out << "    mov cl, " << reg8_names[src_it->second] << "\n";
                        out << "    xor " << reg32_names[src_it->second] << ", " << reg32_names[src_it->second] << "\n";
                    } else if (cur_off == 0) {
                        out << "    mov cl, byte [rbx + r14]\n";
                        out << "    mov byte [rbx + r14], 0\n";
                    } else {
                        emit_wrap_edx(static_cast<std::uint32_t>(cur_off));
                        out << "    mov cl, byte [rbx + rdx]\n";
                        out << "    mov byte [rbx + rdx], 0\n";
                    }

                    auto emit_target = [&](std::int32_t dst_off, std::int8_t factor) {
                        if (dst_off == cur_off || factor == 0) return;
                        if (auto dst_it = reg_map.find(dst_off); dst_it != reg_map.end()) {
                            const char* dname = reg8_names[dst_it->second];
                            if (factor == 1) out << "    add " << dname << ", cl\n";
                            else if (factor == -1) out << "    sub " << dname << ", cl\n";
                            else {
                                bool is_neg = false;
                                emit_scale_cl_eax(factor, is_neg);
                                out << (is_neg ? "    sub " : "    add ") << dname << ", al\n";
                            }
                        } else {
                            const char* addr = "[rbx + r14]";
                            if (dst_off != 0) {
                                emit_wrap_edx(static_cast<std::uint32_t>(dst_off));
                                addr = "[rbx + rdx]";
                            }
                            if (factor == 1) out << "    add byte " << addr << ", cl\n";
                            else if (factor == -1) out << "    sub byte " << addr << ", cl\n";
                            else {
                                bool is_neg = false;
                                emit_scale_cl_eax(factor, is_neg);
                                out << (is_neg ? "    sub byte " : "    add byte ") << addr << ", al\n";
                            }
                        }
                    };

                    if (inner.op == OpCode::MoveCell) {
                        emit_target(static_cast<std::int32_t>(blob::normalize_offset(cur_off + static_cast<std::int32_t>(inner.arg), tape_size)), 1);
                    } else {
                        for (const auto& [rel_off, factor] : linear_loops[inner.arg]) {
                            emit_target(static_cast<std::int32_t>(blob::normalize_offset(cur_off + rel_off, tape_size)), factor);
                        }
                    }
                    break;
                }
                default:
                    return false;
            }
        }

        if (auto it = reg_map.find(0); it != reg_map.end()) {
            out << "    test " << reg8_names[it->second] << ", " << reg8_names[it->second] << "\n";
        } else {
            out << "    cmp byte [rbx + r14], 0\n";
        }
        out << "    jne .L" << outer_id << "_start\n";

        for (const auto& [off, reg_id] : cached_list) {
            if (dirty[off]) {
                if (off == 0) {
                    out << "    mov byte [rbx + r14], " << reg8_names[reg_id] << "\n";
                } else {
                    emit_wrap_edx(static_cast<std::uint32_t>(off));
                    out << "    mov byte [rbx + rdx], " << reg8_names[reg_id] << "\n";
                }
            }
        }
        out << ".L" << outer_id << "_end:\n";
        return true;
    };

    for (std::size_t idx = 0; idx < program.size(); ++idx) {
        const auto& inst = program[idx];
        switch (inst.op) {
            case OpCode::Add: {
                auto& op = pending[ptr_off];
                op.value = static_cast<std::uint8_t>(op.value + static_cast<std::uint8_t>(inst.arg));
                break;
            }
            case OpCode::Set: {
                pending[ptr_off] = { .is_set = true, .value = static_cast<std::uint8_t>(inst.arg) };
                break;
            }
            case OpCode::Move: {
                std::int64_t next = static_cast<std::int64_t>(ptr_off) + static_cast<std::int64_t>(inst.arg);
                ptr_off = static_cast<std::int32_t>(next % static_cast<std::int64_t>(tape_size));
                break;
            }
            case OpCode::MoveBack: {
                std::int64_t next = static_cast<std::int64_t>(ptr_off) - static_cast<std::int64_t>(inst.arg);
                std::int64_t mod = next % static_cast<std::int64_t>(tape_size);
                if (mod < 0) mod += static_cast<std::int64_t>(tape_size);
                ptr_off = static_cast<std::int32_t>(mod);
                break;
            }
            case OpCode::Print: {
                flush_pending();
                if (!no_output) {
                    if constexpr (is_win) {
                        out << "    movzx ecx, byte [rbx + r14]\n";
                        out << "    call r12\n";
                    } else {
                        out << "    movzx edi, byte [rbx + r14]\n";
                        out << "    call r12\n";
                    }
                }
                break;
            }
            case OpCode::Input: {
                flush_pending();
                out << "    call r13\n";
                out << "    mov byte [rbx + r14], al\n";
                break;
            }
            case OpCode::LoopStart: {
                flush_pending();
                if (!opt_size) {
                    std::size_t close_idx = match_bracket[idx];
                    if (close_idx > idx && try_emit_cached_loop_nasm(idx, close_idx)) {
                        idx = close_idx;
                        break;
                    }
                }
                std::size_t id = label_counter++;
                loop_stack.push_back(id);
                out << "    cmp byte [rbx + r14], 0\n";
                out << "    je .L" << id << "_end\n";
                out << ".L" << id << "_start:\n";
                break;
            }
            case OpCode::LoopEnd: {
                flush_pending();
                if (loop_stack.empty()) {
                    throw std::runtime_error("일치하는 대괄호가 없습니다.");
                }
                std::size_t id = loop_stack.back();
                loop_stack.pop_back();
                out << "    cmp byte [rbx + r14], 0\n";
                out << "    jne .L" << id << "_start\n";
                out << ".L" << id << "_end:\n";
                break;
            }
            case OpCode::MoveCell: {
                flush_pending();
                std::uint32_t pos_off = static_cast<std::uint32_t>(inst.arg % tape_size);
                if (pos_off != 0) {
                    out << "    mov cl, byte [rbx + r14]\n";
                    out << "    mov byte [rbx + r14], 0\n";
                    emit_wrap_edx(pos_off);
                    out << "    add byte [rbx + rdx], cl\n";
                }
                break;
            }
            case OpCode::LinearLoop: {
                flush_pending();
                out << "    mov cl, byte [rbx + r14]\n";
                out << "    mov byte [rbx + r14], 0\n";
                for (const auto& [offset, factor] : linear_loops[inst.arg]) {
                    if (offset == 0 || factor == 0) continue;
                    std::uint32_t pos_off = blob::normalize_offset(offset, tape_size);
                    if (pos_off == 0) continue;
                    emit_wrap_edx(pos_off);
                    if (factor == 1) {
                        out << "    add byte [rbx + rdx], cl\n";
                    } else if (factor == -1) {
                        out << "    sub byte [rbx + rdx], cl\n";
                    } else {
                        bool is_neg = false;
                        emit_scale_cl_eax(factor, is_neg);
                        out << (is_neg ? "    sub byte [rbx + rdx], al\n" : "    add byte [rbx + rdx], al\n");
                    }
                }
                break;
            }
            case OpCode::ScanRight:
            case OpCode::ScanLeft: {
                flush_pending();
                std::size_t id = label_counter++;
                bool right = (inst.op == OpCode::ScanRight);
                auto step = static_cast<std::uint32_t>(inst.arg);
                out << "    cmp byte [rbx + r14], 0\n";
                out << "    je .S" << id << "_done\n";
                if (!opt_size && is_u16 && step == 1 && use_avx2) {
                    out << "    vpxor ymm0, ymm0, ymm0\n";
                    out << ".S" << id << "_avx:\n";
                    if (right) {
                        out << "    cmp r14d, " << (tape_size - 32) << "\n";
                        out << "    ja .S" << id << "_scalar\n";
                        out << "    vmovdqu ymm1, [rbx + r14]\n";
                        out << "    vpcmpeqb ymm1, ymm1, ymm0\n";
                        out << "    vpmovmskb eax, ymm1\n";
                        out << "    test eax, eax\n";
                        out << "    jnz .S" << id << "_found\n";
                        out << "    add r14d, 32\n";
                        out << "    jmp .S" << id << "_avx\n";
                        out << ".S" << id << "_found:\n";
                        out << "    bsf eax, eax\n";
                        out << "    add r14d, eax\n";
                        out << "    vzeroupper\n";
                        out << "    jmp .S" << id << "_done\n";
                    } else {
                        out << "    cmp r14d, 31\n";
                        out << "    jb .S" << id << "_scalar\n";
                        out << "    vmovdqu ymm1, [rbx + r14 - 31]\n";
                        out << "    vpcmpeqb ymm1, ymm1, ymm0\n";
                        out << "    vpmovmskb eax, ymm1\n";
                        out << "    test eax, eax\n";
                        out << "    jnz .S" << id << "_found\n";
                        out << "    sub r14d, 32\n";
                        out << "    movzx r14d, r14w\n";
                        out << "    jmp .S" << id << "_avx\n";
                        out << ".S" << id << "_found:\n";
                        out << "    bsr eax, eax\n";
                        out << "    lea r14d, [r14 + rax - 31]\n";
                        out << "    vzeroupper\n";
                        out << "    jmp .S" << id << "_done\n";
                    }
                    out << ".S" << id << "_scalar:\n";
                    out << "    cmp byte [rbx + r14], 0\n";
                    out << "    je .S" << id << "_done_vu\n";
                    emit_move_r14(1, right);
                    out << "    jmp .S" << id << "_avx\n";
                    out << ".S" << id << "_done_vu:\n";
                    out << "    vzeroupper\n";
                } else if (!opt_size && is_u16 && step == 1) {
                    out << "    pxor xmm0, xmm0\n";
                    out << ".S" << id << "_sse:\n";
                    if (right) {
                        out << "    cmp r14d, " << (tape_size - 16) << "\n";
                        out << "    ja .S" << id << "_scalar\n";
                        out << "    movdqu xmm1, [rbx + r14]\n";
                        out << "    pcmpeqb xmm1, xmm0\n";
                        out << "    pmovmskb eax, xmm1\n";
                        out << "    test eax, eax\n";
                        out << "    jnz .S" << id << "_found\n";
                        out << "    add r14d, 16\n";
                        out << "    jmp .S" << id << "_sse\n";
                        out << ".S" << id << "_found:\n";
                        out << "    bsf eax, eax\n";
                        out << "    add r14d, eax\n";
                        out << "    jmp .S" << id << "_done\n";
                    } else {
                        out << "    cmp r14d, 15\n";
                        out << "    jb .S" << id << "_scalar\n";
                        out << "    movdqu xmm1, [rbx + r14 - 15]\n";
                        out << "    pcmpeqb xmm1, xmm0\n";
                        out << "    pmovmskb eax, xmm1\n";
                        out << "    test eax, eax\n";
                        out << "    jnz .S" << id << "_found\n";
                        out << "    sub r14d, 16\n";
                        out << "    movzx r14d, r14w\n";
                        out << "    jmp .S" << id << "_sse\n";
                        out << ".S" << id << "_found:\n";
                        out << "    bsr eax, eax\n";
                        out << "    lea r14d, [r14 + rax - 15]\n";
                        out << "    jmp .S" << id << "_done\n";
                    }
                    out << ".S" << id << "_scalar:\n";
                    out << "    cmp byte [rbx + r14], 0\n";
                    out << "    je .S" << id << "_done\n";
                    emit_move_r14(1, right);
                    out << "    jmp .S" << id << "_sse\n";
                } else if (!opt_size && is_u16 && step >= 2 && step <= 31) {
                    out << ".S" << id << "_fast:\n";
                    if (right) {
                        out << "    cmp r14d, " << (tape_size - 1U - (4U * step)) << "\n";
                        out << "    ja .S" << id << "_scalar\n";
                        out << "    cmp byte [rbx + r14 + " << step << "], 0\n";
                        out << "    je .S" << id << "_hit1\n";
                        out << "    cmp byte [rbx + r14 + " << (2U * step) << "], 0\n";
                        out << "    je .S" << id << "_hit2\n";
                        out << "    cmp byte [rbx + r14 + " << (3U * step) << "], 0\n";
                        out << "    je .S" << id << "_hit3\n";
                        out << "    add r14d, " << (4U * step) << "\n";
                        out << "    cmp byte [rbx + r14], 0\n";
                        out << "    jne .S" << id << "_fast\n";
                        out << "    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit1:\n    add r14d, " << step << "\n    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit2:\n    add r14d, " << (2U * step) << "\n    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit3:\n    add r14d, " << (3U * step) << "\n    jmp .S" << id << "_done\n";
                    } else {
                        out << "    cmp r14d, " << (3U * step) << "\n";
                        out << "    jb .S" << id << "_scalar\n";
                        out << "    cmp byte [rbx + r14 - " << step << "], 0\n";
                        out << "    je .S" << id << "_hit1\n";
                        out << "    cmp byte [rbx + r14 - " << (2U * step) << "], 0\n";
                        out << "    je .S" << id << "_hit2\n";
                        out << "    cmp byte [rbx + r14 - " << (3U * step) << "], 0\n";
                        out << "    je .S" << id << "_hit3\n";
                        out << "    sub r14d, " << (4U * step) << "\n";
                        out << "    movzx r14d, r14w\n";
                        out << "    cmp byte [rbx + r14], 0\n";
                        out << "    jne .S" << id << "_fast\n";
                        out << "    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit1:\n    sub r14d, " << step << "\n    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit2:\n    sub r14d, " << (2U * step) << "\n    jmp .S" << id << "_done\n";
                        out << ".S" << id << "_hit3:\n    sub r14d, " << (3U * step) << "\n    jmp .S" << id << "_done\n";
                    }
                    out << ".S" << id << "_scalar:\n";
                    emit_move_r14(step, right);
                    out << "    cmp byte [rbx + r14], 0\n";
                    out << "    jne .S" << id << "_fast\n";
                } else {
                    out << ".S" << id << "_loop:\n";
                    emit_move_r14(step, right);
                    out << "    cmp byte [rbx + r14], 0\n";
                    out << "    jne .S" << id << "_loop\n";
                }
                out << ".S" << id << "_done:\n";
                break;
            }
            case OpCode::TrapInfLoop: {
                flush_pending();
                out << "    cmp byte [rbx + r14], 0\n";
                out << "    jne .trap_inf\n";
                break;
            }
            case OpCode::PrintString: {
                flush_pending();
                if (!no_output) {
                    std::size_t canon_idx = str_canonical[inst.arg];
                    std::size_t len = const_strings[inst.arg].size();
                    if (opt_size) {
                        if constexpr (is_win) {
                            out << "    lea rcx, [rel str_" << canon_idx << "]\n";
                            out << "    mov r8d, " << len << "\n";
                            out << "    call .print_str\n";
                        } else {
                            out << "    lea rdi, [rel str_" << canon_idx << "]\n";
                            out << "    mov edx, " << len << "\n";
                            out << "    call .print_str\n";
                        }
                    } else if constexpr (is_win) {
                        out << "    mov ecx, 1\n";
                        out << "    call __acrt_iob_func\n";
                        out << "    mov r9, rax\n";
                        out << "    lea rcx, [rel str_" << canon_idx << "]\n";
                        out << "    mov edx, 1\n";
                        out << "    mov r8d, " << len << "\n";
                        out << "    call fwrite\n";
                    } else {
                        out << "    lea rdi, [rel str_" << canon_idx << "]\n";
                        out << "    mov esi, 1\n";
                        out << "    mov edx, " << len << "\n";
                        out << "    mov rcx, [rel stdout wrt ..got]\n";
                        out << "    mov rcx, [rcx]\n";
                        out << "    call fwrite wrt ..plt\n";
                    }
                }
                break;
            }
        }
    }

    flush_pending();

    out << "\n    xor eax, eax\n";
    out << "    add rsp, " << (is_win ? 40 : 8) << "\n";
    out << "    pop r14\n";
    out << "    pop r13\n";
    out << "    pop r12\n";
    out << "    pop rbx\n";
    out << "    ret\n";

    if (opt_size && uses_print_string) {
        out << "\n.print_str:\n";
        if constexpr (is_win) {
            out << "    push rcx\n";
            out << "    push r8\n";
            out << "    sub rsp, 40\n";
            out << "    mov ecx, 1\n";
            out << "    call __acrt_iob_func\n";
            out << "    mov r9, rax\n";
            out << "    add rsp, 40\n";
            out << "    pop r8\n";
            out << "    pop rcx\n";
            out << "    mov edx, 1\n";
            out << "    sub rsp, 40\n";
            out << "    call fwrite\n";
            out << "    add rsp, 40\n";
            out << "    ret\n";
        } else {
            out << "    mov esi, 1\n";
            out << "    mov rcx, [rel stdout wrt ..got]\n";
            out << "    mov rcx, [rcx]\n";
            out << "    jmp fwrite wrt ..plt\n";
        }
    }

    if (uses_trap_inf) {
        out << "\n.trap_inf:\n";
        if constexpr (is_win) {
            out << "    lea rcx, [rel inf_msg]\n";
            out << "    call puts\n";
            out << "    mov ecx, 1\n";
            out << "    call exit\n";
        } else {
            out << "    lea rdi, [rel inf_msg]\n";
            out << "    call puts wrt ..plt\n";
            out << "    mov edi, 1\n";
            out << "    call exit wrt ..plt\n";
        }
    }
}
