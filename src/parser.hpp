#pragma once

#include <cstddef>
#include <cstdint>
#include <istream>
#include <map>
#include <span>
#include <vector>

#include "ir.hpp"

inline void parse(std::istream& file, Program& prog, const CompileOptions& opts) {
    auto& program = prog.code;
    auto& linear_loops = prog.linear_loops;
    bool trap_inf = opts.trap_inf;
    std::vector<std::size_t> loop_stack;
    char chr;
    while (file.get(chr)) {
        if (!is_bf_char(chr)) { continue; }

        switch (chr) {
            case '.': {
                program.push_back({ .op = OpCode::Print, .arg = 1 });
                break;
            }
            case ',': {
                program.push_back({ .op = OpCode::Input, .arg = 1 });
                break;
            }
            case '?': {
                break;
            }
            case '[': {
                loop_stack.push_back(program.size());
                program.push_back({ .op = OpCode::LoopStart, .arg = 1 });
                break;
            }
            case ']': {
                if (!loop_stack.empty()) {
                    std::size_t open_idx = loop_stack.back();
                    loop_stack.pop_back();
                    auto instructions = std::span(program).subspan(open_idx + 1);

                    // Try generalized linear loop optimization (covers [-], [+], [->+<], [-<+>], [->+>+<<], [->++>+++<<], etc.)
                    bool is_linear = true;
                    std::int64_t pos = 0;
                    std::map<std::int32_t, std::int32_t> deltas;
                    for (const auto& body_inst : instructions) {
                        switch (body_inst.op) {
                            case OpCode::Move: pos += body_inst.arg; break;
                            case OpCode::MoveBack: pos -= body_inst.arg; break;
                            case OpCode::Add: deltas[static_cast<std::int32_t>(pos)] += static_cast<std::int8_t>(body_inst.arg); break;
                            default: is_linear = false; break;
                        }
                        if (!is_linear) break;
                    }

                    if (is_linear && pos == 0) {
                        auto self_delta = static_cast<std::int8_t>(deltas[0]);
                        if (self_delta == 0 && trap_inf) {
                            program.resize(open_idx);
                            program.push_back({ .op = OpCode::TrapInfLoop, .arg = 0 });
                            break;
                        }
                        if ((static_cast<std::uint8_t>(self_delta) & 1U) == 1U) {
                            // Any odd self_delta has a multiplicative inverse mod 256:
                            // neg_self * inv === 1 (mod 256), so loop runs n = (src * inv) mod 256 times.
                            auto neg_self = static_cast<std::uint8_t>(-self_delta);
                            auto inv = neg_self;
                            inv = static_cast<std::uint8_t>(inv * (2U - neg_self * inv));
                            inv = static_cast<std::uint8_t>(inv * (2U - neg_self * inv));

                            LinearLoop loop_ops;
                            for (const auto& [offset, raw_delta] : deltas) {
                                if (offset == 0) continue;
                                auto scaled = static_cast<std::int8_t>(static_cast<std::uint8_t>(raw_delta) * inv);
                                if (scaled != 0) {
                                    loop_ops.emplace_back(offset, scaled);
                                }
                            }

                            program.resize(open_idx);
                            if (loop_ops.empty()) {
                                program.push_back({ .op = OpCode::Set, .arg = 0 });
                            } else {
                                auto loop_idx = static_cast<std::uint32_t>(linear_loops.size());
                                linear_loops.push_back(std::move(loop_ops));
                                program.push_back({ .op = OpCode::LinearLoop, .arg = loop_idx });
                            }
                            break;
                        }
                    }

                    if (instructions.size() == 1) {
                        const auto& inner = instructions[0];
                        if (inner.op == OpCode::Add && (inner.arg & 1U) == 1U) {
                            program.resize(open_idx);
                            program.push_back({ .op = OpCode::Set, .arg = 0 });
                            break;
                        }
                        if ((inner.op == OpCode::Move || inner.op == OpCode::MoveBack) &&
                            inner.arg >= 1 && inner.arg <= 127) {
                            OpCode scan_op = (inner.op == OpCode::Move) ? OpCode::ScanRight : OpCode::ScanLeft;
                            std::uint32_t step = inner.arg;
                            program.resize(open_idx);
                            program.push_back({ .op = scan_op, .arg = step });
                            break;
                        }
                    }
                }
                program.push_back({ .op = OpCode::LoopEnd, .arg = 1 });
                break;
            }
            case '>':
            case '<': {
                OpCode move_op = (chr == '>') ? OpCode::Move : OpCode::MoveBack;
                if (program.empty()) {
                    program.push_back({ .op = move_op, .arg = 1 });
                    break;
                }

                Instruction& last_inst = program.back();
                if (last_inst.op == move_op) {
                    last_inst.arg += 1;
                } else if (last_inst.op == OpCode::Move || last_inst.op == OpCode::MoveBack) {
                    if (last_inst.arg == 1) {
                        program.pop_back();
                    } else {
                        last_inst.arg -= 1;
                    }
                } else {
                    program.push_back({ .op = move_op, .arg = 1 });
                }
                break;
            }
            case '+':
            case '-': {
                auto delta = static_cast<std::uint8_t>((chr == '+') ? 1 : -1);
                if (program.empty()) {
                    program.push_back({ .op = OpCode::Add, .arg = delta });
                    break;
                }

                Instruction& last_inst = program.back();
                if (last_inst.op == OpCode::Add) {
                    auto next = static_cast<std::uint8_t>(static_cast<std::uint8_t>(last_inst.arg) + delta);
                    if (next == 0) {
                        program.pop_back();
                    } else {
                        last_inst.arg = next;
                    }
                } else if (last_inst.op == OpCode::Set) {
                    last_inst.arg = static_cast<std::uint8_t>(static_cast<std::uint8_t>(last_inst.arg) + delta);
                } else {
                    program.push_back({ .op = OpCode::Add, .arg = delta });
                }
                break;
            }
            default: {
                continue;
            }
        }
    }
}
