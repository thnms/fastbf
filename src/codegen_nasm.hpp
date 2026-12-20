#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ir.hpp"

inline void emit_nasm(
    std::ostream& out,
    const std::vector<Instruction>& program,
    const std::vector<LinearLoop>& linear_loops,
    const std::vector<std::string>& const_strings,
    bool no_output
) {
    constexpr bool is_win = (current_os == OSType::WindowsNT);
    constexpr bool is_u16 = (memory_size == 65536);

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

    out << "BITS 64\n";
    out << "section .bss\n";
    out << "    tape: resb " << memory_size << "\n\n";

    if (uses_print_string || uses_trap_inf) {
        out << "section .rodata\n";
        if (uses_print_string) {
            for (std::size_t i = 0; i < const_strings.size(); ++i) {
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
    out << "    mov rbx, tape\n";
    out << "    mov r12, putchar\n";
    out << "    mov r13, getchar\n";
    out << "    xor r14d, r14d\n\n";

    auto emit_wrap_edx = [&](std::uint32_t pos_offset) {
        out << "    lea edx, [r14 + " << pos_offset << "]\n";
        if constexpr (is_u16) {
            out << "    movzx edx, dx\n";
        } else {
            out << "    lea eax, [rdx - " << memory_size << "]\n";
            out << "    cmp edx, " << memory_size << "\n";
            out << "    cmovae edx, eax\n";
        }
    };

    auto emit_move_r14 = [&](std::uint32_t amount, bool forward) {
        amount %= memory_size;
        if (amount == 0) {
            return;
        }
        if (forward) {
            out << "    add r14d, " << amount << "\n";
            if constexpr (is_u16) {
                out << "    movzx r14d, r14w\n";
            } else {
                out << "    lea rdx, [r14 - " << memory_size << "]\n";
                out << "    cmp r14d, " << memory_size << "\n";
                out << "    cmovae r14d, edx\n";
            }
        } else {
            out << "    sub r14d, " << amount << "\n";
            if constexpr (is_u16) {
                out << "    movzx r14d, r14w\n";
            } else {
                out << "    lea edx, [r14 + " << memory_size << "]\n";
                out << "    cmovc r14d, edx\n";
            }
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
            std::uint32_t pos_off = blob::normalize_offset(off);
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
            if (std::cmp_less_equal(ptr_off, memory_size / 2)) {
                emit_move_r14(static_cast<std::uint32_t>(ptr_off), true);
            } else {
                emit_move_r14(static_cast<std::uint32_t>(memory_size - ptr_off), false);
            }
        }
        ptr_off = 0;
    };

    for (const auto& inst : program) {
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
                ptr_off = static_cast<std::int32_t>(next % static_cast<std::int64_t>(memory_size));
                break;
            }
            case OpCode::MoveBack: {
                std::int64_t next = static_cast<std::int64_t>(ptr_off) - static_cast<std::int64_t>(inst.arg);
                std::int64_t mod = next % static_cast<std::int64_t>(memory_size);
                if (mod < 0) mod += static_cast<std::int64_t>(memory_size);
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
                std::uint32_t pos_off = inst.arg % memory_size;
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
                    std::uint32_t pos_off = blob::normalize_offset(offset);
                    if (pos_off == 0) continue;
                    emit_wrap_edx(pos_off);
                    if (factor == 1) {
                        out << "    add byte [rbx + rdx], cl\n";
                    } else if (factor == -1) {
                        out << "    sub byte [rbx + rdx], cl\n";
                    } else {
                        out << "    movzx eax, cl\n";
                        out << "    imul eax, eax, " << static_cast<int>(factor) << "\n";
                        out << "    add byte [rbx + rdx], al\n";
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
                if (is_u16 && step == 1) {
                    out << "    pxor xmm0, xmm0\n";
                    out << ".S" << id << "_sse:\n";
                    if (right) {
                        out << "    cmp r14d, " << (memory_size - 16) << "\n";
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
                    std::size_t len = const_strings[inst.arg].size();
                    if constexpr (is_win) {
                        out << "    mov ecx, 1\n";
                        out << "    call __acrt_iob_func\n";
                        out << "    mov r9, rax\n";
                        out << "    lea rcx, [rel str_" << inst.arg << "]\n";
                        out << "    mov edx, 1\n";
                        out << "    mov r8d, " << len << "\n";
                        out << "    call fwrite\n";
                    } else {
                        out << "    lea rdi, [rel str_" << inst.arg << "]\n";
                        out << "    mov esi, 1\n";
                        out << "    mov edx, " << len << "\n";
                        out << "    mov rcx, [rel stdout]\n";
                        out << "    call fwrite\n";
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

    if (uses_trap_inf) {
        out << "\n.trap_inf:\n";
        if constexpr (is_win) {
            out << "    lea rcx, [rel inf_msg]\n";
            out << "    call puts\n";
            out << "    mov ecx, 1\n";
            out << "    call exit\n";
        } else {
            out << "    lea rdi, [rel inf_msg]\n";
            out << "    call puts\n";
            out << "    mov edi, 1\n";
            out << "    call exit\n";
        }
    }
}
