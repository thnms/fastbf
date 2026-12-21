#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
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

    std::vector<std::optional<std::uint8_t>> tape(memory_size, std::uint8_t{0});
    std::vector<bool> dirty(memory_size, false); // true if runtime tape differs from compile-time value
    std::vector<std::size_t> dirty_cells;
    std::vector<Instruction> residual;
    std::size_t emitted_ptr = 0;
    std::size_t ptr = 0;
    std::size_t pc = 0;
    std::size_t loop_depth = 0;
    std::uint64_t steps = 0;
    bool completed = false;
    std::vector<std::uint8_t> pending_out;

    auto mark_dirty = [&](std::size_t cell) {
        if (!dirty[cell]) {
            dirty[cell] = true;
            dirty_cells.push_back(cell);
        }
    };

    auto emit_move_to = [&](std::size_t target) {
        if (emitted_ptr == target) {
            return;
        }
        std::size_t fwd = (target + memory_size - emitted_ptr) % memory_size;
        std::size_t bwd = (emitted_ptr + memory_size - target) % memory_size;
        if (fwd <= bwd) {
            residual.push_back({ .op = OpCode::Move, .arg = static_cast<std::uint32_t>(fwd) });
        } else {
            residual.push_back({ .op = OpCode::MoveBack, .arg = static_cast<std::uint32_t>(bwd) });
        }
        emitted_ptr = target;
    };

    auto flush_pending_out = [&] {
        if (no_output || pending_out.empty()) {
            pending_out.clear();
            return;
        }
        // Print constant bytes using a temporary slot only if we don't clobber live runtime state.
        // Emit Set+Print at emitted_ptr and restore its previous state afterwards.
        std::size_t scratch = emitted_ptr;
        if (!tape[scratch].has_value()) {
            for (std::size_t i = 0; i < memory_size; ++i) {
                if (tape[i].has_value()) {
                    scratch = i;
                    break;
                }
            }
        }
        emit_move_to(scratch);
        auto saved_val = tape[scratch];
        bool saved_dirty = dirty[scratch];
        for (std::uint8_t ch : pending_out) {
            residual.push_back({ .op = OpCode::Set, .arg = ch });
            residual.push_back({ .op = OpCode::Print, .arg = 1 });
        }
        pending_out.clear();
        if (saved_val.has_value()) {
            tape[scratch] = saved_val;
            dirty[scratch] = saved_dirty;
            if (!saved_dirty) {
                residual.push_back({ .op = OpCode::Set, .arg = *saved_val });
            } else {
                mark_dirty(scratch);
            }
        }
    };

    auto materialize_cell = [&](std::size_t cell) {
        if (dirty[cell] && tape[cell].has_value()) {
            emit_move_to(cell);
            residual.push_back({ .op = OpCode::Set, .arg = *tape[cell] });
            dirty[cell] = false;
        }
    };

    auto materialize_all = [&] {
        for (std::size_t cell : dirty_cells) {
            if (dirty[cell] && tape[cell].has_value()) {
                emit_move_to(cell);
                residual.push_back({ .op = OpCode::Set, .arg = *tape[cell] });
                dirty[cell] = false;
            }
        }
        dirty_cells.clear();
    };

    auto splice_rest = [&](std::size_t resume_pc) {
        if (loop_depth != 0) {
            return false;
        }
        flush_pending_out();
        materialize_all();
        emit_move_to(ptr);
        for (std::size_t i = resume_pc; i < program.size(); ++i) {
            residual.push_back(program[i]);
        }
        program = std::move(residual);
        return true;
    };

    while (steps < max_steps) {
        if (pc == program.size()) {
            completed = true;
            break;
        }
        const auto& inst = program[pc];
        steps++;

        switch (inst.op) {
            case OpCode::Add: {
                if (tape[ptr].has_value()) {
                    tape[ptr] = static_cast<std::uint8_t>(*tape[ptr] + static_cast<std::uint8_t>(inst.arg));
                    mark_dirty(ptr);
                } else {
                    flush_pending_out();
                    emit_move_to(ptr);
                    residual.push_back(inst);
                }
                break;
            }
            case OpCode::Set: {
                tape[ptr] = static_cast<std::uint8_t>(inst.arg);
                mark_dirty(ptr);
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
            case OpCode::MoveCell: {
                std::size_t target = (ptr + inst.arg) % memory_size;
                if (tape[ptr].has_value() && *tape[ptr] == 0) {
                    break;
                }
                if (tape[ptr].has_value() && tape[target].has_value()) {
                    tape[target] = static_cast<std::uint8_t>(*tape[target] + *tape[ptr]);
                    tape[ptr] = std::uint8_t{0};
                    mark_dirty(target);
                    mark_dirty(ptr);
                } else {
                    flush_pending_out();
                    materialize_cell(ptr);
                    materialize_cell(target);
                    emit_move_to(ptr);
                    residual.push_back(inst);
                    tape[ptr] = std::uint8_t{0};
                    dirty[ptr] = false;
                    tape[target] = std::nullopt;
                    dirty[target] = false;
                }
                break;
            }
            case OpCode::LinearLoop: {
                const auto& ops = linear_loops[inst.arg];
                if (tape[ptr].has_value() && *tape[ptr] == 0) {
                    break;
                }
                bool all_known = tape[ptr].has_value();
                if (all_known) {
                    for (const auto& [offset, factor] : ops) {
                        if (factor == 0) continue;
                        std::size_t target = (ptr + blob::normalize_offset(offset)) % memory_size;
                        if (!tape[target].has_value()) {
                            all_known = false;
                            break;
                        }
                    }
                }
                if (all_known) {
                    std::uint8_t src = *tape[ptr];
                    tape[ptr] = std::uint8_t{0};
                    mark_dirty(ptr);
                    for (const auto& [offset, factor] : ops) {
                        if (factor == 0) continue;
                        std::size_t target = (ptr + blob::normalize_offset(offset)) % memory_size;
                        auto delta = static_cast<std::uint8_t>(static_cast<std::int32_t>(src) * static_cast<std::int32_t>(factor));
                        tape[target] = static_cast<std::uint8_t>(*tape[target] + delta);
                        mark_dirty(target);
                    }
                } else {
                    flush_pending_out();
                    materialize_cell(ptr);
                    for (const auto& [offset, factor] : ops) {
                        if (factor == 0) continue;
                        std::size_t target = (ptr + blob::normalize_offset(offset)) % memory_size;
                        materialize_cell(target);
                    }
                    emit_move_to(ptr);
                    residual.push_back(inst);
                    tape[ptr] = std::uint8_t{0};
                    dirty[ptr] = false;
                    for (const auto& [offset, factor] : ops) {
                        if (factor == 0) continue;
                        std::size_t target = (ptr + blob::normalize_offset(offset)) % memory_size;
                        tape[target] = std::nullopt;
                        dirty[target] = false;
                    }
                }
                break;
            }
            case OpCode::ScanRight:
            case OpCode::ScanLeft: {
                bool right = (inst.op == OpCode::ScanRight);
                std::size_t step = inst.arg % memory_size;
                while (true) {
                    if (!tape[ptr].has_value()) {
                        (void)splice_rest(pc);
                        return;
                    }
                    if (*tape[ptr] == 0) {
                        break;
                    }
                    if (++steps >= max_steps) {
                        return;
                    }
                    ptr = right ? (ptr + step) % memory_size : (ptr + memory_size - step) % memory_size;
                }
                break;
            }
            case OpCode::LoopStart: {
                if (!tape[ptr].has_value()) {
                    (void)splice_rest(pc);
                    return;
                }
                if (*tape[ptr] == 0) {
                    pc = jump[pc];
                } else {
                    loop_depth++;
                }
                break;
            }
            case OpCode::LoopEnd: {
                if (!tape[ptr].has_value()) {
                    return;
                }
                if (*tape[ptr] != 0) {
                    pc = jump[pc];
                } else if (loop_depth > 0) {
                    loop_depth--;
                }
                break;
            }
            case OpCode::Print: {
                if (no_output) {
                    break;
                }
                if (tape[ptr].has_value()) {
                    pending_out.push_back(*tape[ptr]);
                } else {
                    flush_pending_out();
                    emit_move_to(ptr);
                    residual.push_back(inst);
                }
                break;
            }
            case OpCode::Input: {
                if (loop_depth != 0) {
                    return;
                }
                flush_pending_out();
                emit_move_to(ptr);
                residual.push_back(inst);
                tape[ptr] = std::nullopt;
                dirty[ptr] = false;
                break;
            }
            case OpCode::TrapInfLoop:
            case OpCode::PrintString: {
                (void)splice_rest(pc);
                return;
            }
        }
        pc++;
    }

    if (!completed) {
        return;
    }

    flush_pending_out();
    program = std::move(residual);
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
