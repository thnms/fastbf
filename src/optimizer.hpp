#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ir.hpp"

inline void optimize(std::vector<Instruction>& program, const std::vector<LinearLoop>& linear_loops) {
    bool changed = true;
    while (changed) {
        changed = false;
        std::vector<Instruction> out;
        out.reserve(program.size());

        std::int32_t ptr = 0;
        std::map<std::int32_t, std::uint8_t> known;

        auto reset_known = [&] {
            ptr = 0;
            known.clear();
        };

        for (std::size_t idx = 0; idx < program.size(); ++idx) {
            Instruction cur = program[idx];

            if ((cur.op == OpCode::Move || cur.op == OpCode::MoveBack || cur.op == OpCode::Add) &&
                cur.arg == 0) {
                changed = true;
                continue;
            }

            switch (cur.op) {
                case OpCode::Move: {
                    std::int64_t next = static_cast<std::int64_t>(ptr) + static_cast<std::int64_t>(cur.arg);
                    ptr = static_cast<std::int32_t>(next % static_cast<std::int64_t>(memory_size));
                    break;
                }
                case OpCode::MoveBack: {
                    std::int64_t next = static_cast<std::int64_t>(ptr) - static_cast<std::int64_t>(cur.arg);
                    std::int64_t mod = next % static_cast<std::int64_t>(memory_size);
                    if (mod < 0) mod += static_cast<std::int64_t>(memory_size);
                    ptr = static_cast<std::int32_t>(mod);
                    break;
                }
                case OpCode::Set: {
                    auto val = static_cast<std::uint8_t>(cur.arg);
                    if (auto it = known.find(ptr); it != known.end() && it->second == val) {
                        changed = true;
                        continue;
                    }
                    known[ptr] = val;
                    break;
                }
                case OpCode::Add: {
                    if (auto it = known.find(ptr); it != known.end()) {
                        it->second = static_cast<std::uint8_t>(it->second + static_cast<std::uint8_t>(cur.arg));
                    }
                    break;
                }
                case OpCode::LinearLoop: {
                    const auto& ops = linear_loops[cur.arg];
                    if (auto it = known.find(ptr); it != known.end()) {
                        std::uint8_t src = it->second;
                        if (src == 0) {
                            changed = true;
                            continue;
                        }
                        out.push_back({ .op = OpCode::Set, .arg = 0 });
                        known[ptr] = 0;
                        std::int64_t rel_pos = 0;
                        for (const auto& [offset, factor] : ops) {
                            std::int64_t move_delta = static_cast<std::int64_t>(offset) - rel_pos;
                            if (move_delta > 0) {
                                out.push_back({ .op = OpCode::Move, .arg = static_cast<std::uint32_t>(move_delta) });
                            } else if (move_delta < 0) {
                                out.push_back({ .op = OpCode::MoveBack, .arg = static_cast<std::uint32_t>(-move_delta) });
                            }
                            rel_pos = offset;

                            auto add_val = static_cast<std::uint8_t>(static_cast<std::int32_t>(src) * static_cast<std::int32_t>(factor));
                            auto target_off = static_cast<std::int32_t>(blob::normalize_offset(ptr + offset));
                            if (add_val != 0) {
                                out.push_back({ .op = OpCode::Add, .arg = add_val });
                                if (auto tit = known.find(target_off); tit != known.end()) {
                                    tit->second = static_cast<std::uint8_t>(tit->second + add_val);
                                }
                            }
                        }
                        if (rel_pos > 0) {
                            out.push_back({ .op = OpCode::MoveBack, .arg = static_cast<std::uint32_t>(rel_pos) });
                        } else if (rel_pos < 0) {
                            out.push_back({ .op = OpCode::Move, .arg = static_cast<std::uint32_t>(-rel_pos) });
                        }
                        changed = true;
                        continue;
                    }
                    known[ptr] = 0;
                    for (const auto& [offset, factor] : ops) {
                        (void)factor;
                        auto target_off = static_cast<std::int32_t>(blob::normalize_offset(ptr + offset));
                        known.erase(target_off);
                    }
                    break;
                }
                case OpCode::ScanRight:
                case OpCode::ScanLeft: {
                    if (known.contains(ptr) && known[ptr] == 0) {
                        changed = true;
                        continue;
                    }
                    reset_known();
                    break;
                }
                case OpCode::LoopStart: {
                    if (known.contains(ptr) && known[ptr] == 0) {
                        std::size_t depth = 1;
                        std::size_t j = idx + 1;
                        while (j < program.size() && depth > 0) {
                            if (program[j].op == OpCode::LoopStart) depth++;
                            else if (program[j].op == OpCode::LoopEnd) depth--;
                            j++;
                        }
                        if (depth == 0) {
                            idx = j - 1;
                            changed = true;
                            continue;
                        }
                    }
                    reset_known();
                    break;
                }
                case OpCode::Input: {
                    known.erase(ptr);
                    break;
                }
                case OpCode::LoopEnd:
                case OpCode::TrapInfLoop:
                case OpCode::MoveCell: {
                    reset_known();
                    break;
                }
                case OpCode::Print:
                case OpCode::PrintString: {
                    break;
                }
            }

            if (!out.empty()) {
                Instruction& prev = out.back();

                if (prev.op == OpCode::Set) {
                    if (cur.op == OpCode::Set) {
                        prev = cur;
                        changed = true;
                        continue;
                    }
                    if (cur.op == OpCode::Add) {
                        prev.arg = static_cast<std::uint8_t>(static_cast<std::uint8_t>(prev.arg) + static_cast<std::uint8_t>(cur.arg));
                        changed = true;
                        continue;
                    }
                }

                if (prev.op == OpCode::LinearLoop && cur.op == OpCode::Set && cur.arg == 0) {
                    changed = true;
                    continue;
                }
            }

            out.push_back(cur);
        }

        program = std::move(out);
    }
}

inline void partial_eval(std::vector<Instruction>& program, const std::vector<LinearLoop>& linear_loops, bool no_output) {
    constexpr std::uint64_t max_steps = 1'000'000;
    std::vector<std::size_t> jump(program.size(), 0);
    std::vector<std::size_t> stack;
    for (std::size_t i = 0; i < program.size(); ++i) {
        if (program[i].op == OpCode::LoopStart) {
            stack.push_back(i);
        } else if (program[i].op == OpCode::LoopEnd) {
            if (stack.empty()) {
                return;
            }
            std::size_t open = stack.back();
            stack.pop_back();
            jump[open] = i;
            jump[i] = open;
        }
    }
    if (!stack.empty()) {
        return;
    }

    std::vector<std::uint8_t> tape(memory_size, 0);
    std::size_t ptr = 0;
    std::size_t pc = 0;
    std::uint64_t steps = 0;
    std::vector<std::uint8_t> output;
    bool completed = false;

    while (steps < max_steps) {
        if (pc == program.size()) {
            completed = true;
            break;
        }
        const auto& inst = program[pc];
        steps++;

        switch (inst.op) {
            case OpCode::Add: {
                tape[ptr] = static_cast<std::uint8_t>(tape[ptr] + static_cast<std::uint8_t>(inst.arg));
                break;
            }
            case OpCode::Move: {
                ptr = (ptr + inst.arg) % memory_size;
                break;
            }
            case OpCode::MoveBack: {
                std::size_t shift = inst.arg % memory_size;
                ptr = (ptr + memory_size - shift) % memory_size;
                break;
            }
            case OpCode::Set: {
                tape[ptr] = static_cast<std::uint8_t>(inst.arg);
                break;
            }
            case OpCode::MoveCell: {
                std::size_t target = (ptr + inst.arg) % memory_size;
                tape[target] = static_cast<std::uint8_t>(tape[target] + tape[ptr]);
                tape[ptr] = 0;
                break;
            }
            case OpCode::LinearLoop: {
                std::uint8_t src = tape[ptr];
                tape[ptr] = 0;
                if (src != 0) {
                    for (const auto& [offset, factor] : linear_loops[inst.arg]) {
                        auto pos_off = blob::normalize_offset(offset);
                        std::size_t target = (ptr + pos_off) % memory_size;
                        auto delta = static_cast<std::uint8_t>(static_cast<std::int32_t>(src) * static_cast<std::int32_t>(factor));
                        tape[target] = static_cast<std::uint8_t>(tape[target] + delta);
                    }
                }
                break;
            }
            case OpCode::ScanRight: {
                std::size_t step = inst.arg % memory_size;
                while (tape[ptr] != 0) {
                    if (++steps >= max_steps) return;
                    ptr = (ptr + step) % memory_size;
                }
                break;
            }
            case OpCode::ScanLeft: {
                std::size_t step = inst.arg % memory_size;
                while (tape[ptr] != 0) {
                    if (++steps >= max_steps) return;
                    ptr = (ptr + memory_size - step) % memory_size;
                }
                break;
            }
            case OpCode::LoopStart: {
                if (tape[ptr] == 0) {
                    pc = jump[pc];
                }
                break;
            }
            case OpCode::LoopEnd: {
                if (tape[ptr] != 0) {
                    pc = jump[pc];
                }
                break;
            }
            case OpCode::Print: {
                if (!no_output) {
                    output.push_back(tape[ptr]);
                }
                break;
            }
            case OpCode::Input:
            case OpCode::TrapInfLoop:
            case OpCode::PrintString: {
                return;
            }
        }
        pc++;
    }

    if (!completed) {
        return;
    }

    program.clear();
    if (!no_output && !output.empty()) {
        program.reserve(output.size() * 2);
        for (std::uint8_t ch : output) {
            program.push_back({ .op = OpCode::Set, .arg = ch });
            program.push_back({ .op = OpCode::Print, .arg = 1 });
        }
    }
}

inline void batch_const_outputs(std::vector<Instruction>& program, std::vector<std::string>& const_strings, bool no_output) {
    if (no_output) {
        return;
    }

    std::vector<Instruction> out;
    out.reserve(program.size());

    std::size_t idx = 0;
    while (idx < program.size()) {
        std::string buf;
        std::size_t run_end = idx;
        std::uint8_t last_val = 0;

        while (run_end + 1 < program.size()) {
            const auto& set_inst = program[run_end];
            const auto& dot_inst = program[run_end + 1];
            if (set_inst.op == OpCode::Set && dot_inst.op == OpCode::Print) {
                auto val = static_cast<std::uint8_t>(set_inst.arg);
                buf.push_back(static_cast<char>(val));
                last_val = val;
                run_end += 2;
            } else {
                break;
            }
        }

        if (buf.size() >= 2) {
            auto str_idx = static_cast<std::uint32_t>(const_strings.size());
            const_strings.push_back(std::move(buf));
            out.push_back({ .op = OpCode::PrintString, .arg = str_idx });
            out.push_back({ .op = OpCode::Set, .arg = last_val });
            idx = run_end;
        } else {
            out.push_back(program[idx]);
            idx++;
        }
    }

    program = std::move(out);
}
