#include <cstddef>
#include <limits>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>

#include <iostream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <map>
#include <vector>
#include <fstream>
#include <filesystem>
#include <array>
#include <cxxopts.hpp>
#include "jit_func.hpp"
#include "blob.hpp"

constexpr std::size_t jit_function_size = static_cast<const std::size_t>(64 * 1024 * 1024 * 5); // 5 MiB
constexpr std::size_t memory_size = blob::tape_size;

struct BrainfuckState {
    std::array<std::uint8_t, memory_size> memory{};
};

struct BFInstruction {
    char opchar;
    /*
    Custom opchars:
    r: reset (현재 cell을 0으로 만듦)
    s: set (현재 cell을 length_or_distance로 설정함)
    m: move (현재 cell을 length_or_distance만큼 오른쪽으로 옮김, 현재 cell은 0이 됨)
    L: linear loop (현재 cell을 0으로 만들며 여러 오프셋에 factor * src를 더함)
    F: scan right ([>>>...], step in 1..127)
    B: scan left ([<<<...], step in 1..127)
    I: guaranteed infinite loop when entered (detected by --trap-inf)
    P: print constant string (index into const_strings, batched fwrite in JIT mode)
    */
    std::uint32_t length_or_distance = 0;
};

using LinearLoop = std::vector<std::pair<std::int32_t, std::int8_t>>;

bool isBFChar(char chr) {
    return (chr == '>' || chr == '<' || chr == '+' || chr == '-' ||
        chr == '[' || chr == ']' || chr == '.' || chr == ',' ||
        chr == '?');
}

void on_infinite_loop(std::uint64_t cell_index) {
    std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m "
              << "\x1b[33m무한 루프가 감지되어 실행을 중단했습니다.\x1b[0m "
              << "(\x1b[36m셀 위치: " << cell_index << "\x1b[0m)\n";
    std::exit(1);
}

void print_const_string(const char* data, std::uint64_t len) {
    (void)std::fwrite(data, 1, len, stdout);
}

void parse(std::istream& file, std::vector<BFInstruction> &program, std::vector<LinearLoop> &linear_loops, bool trap_inf) {
    std::vector<std::size_t> loop_stack;
    char chr;
    while (file.get(chr)) {
        if (!isBFChar(chr)) { continue; }

        BFInstruction inst;
        inst.opchar = chr;
        inst.length_or_distance = 1;
        
        switch (chr) {
            case '.':
            case ',':
            case '?': {
                program.push_back(inst);
                break;
            }

            case '[': {
                loop_stack.push_back(program.size());
                program.push_back(inst);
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
                        switch (body_inst.opchar) {
                            case '>': pos += body_inst.length_or_distance; break;
                            case '<': pos -= body_inst.length_or_distance; break;
                            case '+': deltas[static_cast<std::int32_t>(pos)] += static_cast<std::int32_t>(body_inst.length_or_distance); break;
                            case '-': deltas[static_cast<std::int32_t>(pos)] -= static_cast<std::int32_t>(body_inst.length_or_distance); break;
                            default: is_linear = false; break;
                        }
                        if (!is_linear) break;
                    }

                    if (is_linear && pos == 0) {
                        std::int8_t self_delta = static_cast<std::int8_t>(deltas[0]);
                        if (self_delta == 0 && trap_inf) {
                            program.resize(open_idx);
                            program.push_back({ .opchar = 'I', .length_or_distance = 0 });
                            break;
                        }
                        if (self_delta == -1 || self_delta == 1) {
                            LinearLoop loop_ops;
                            for (const auto& [offset, raw_delta] : deltas) {
                                if (offset == 0) continue;
                                auto delta = static_cast<std::int8_t>(raw_delta);
                                if (self_delta == 1) {
                                    delta = static_cast<std::int8_t>(-delta);
                                }
                                if (delta != 0) {
                                    loop_ops.emplace_back(offset, delta);
                                }
                            }

                            program.resize(open_idx);
                            if (loop_ops.empty()) {
                                program.push_back({ .opchar = 'r', .length_or_distance = 0 });
                            } else {
                                auto loop_idx = static_cast<std::uint32_t>(linear_loops.size());
                                linear_loops.push_back(std::move(loop_ops));
                                program.push_back({ .opchar = 'L', .length_or_distance = loop_idx });
                            }
                            break;
                        }
                    }

                    if (instructions.size() == 1) {
                        auto &i = instructions[0];
                        if ((i.opchar == '+' || i.opchar == '-') && i.length_or_distance % 2 == 1) {
                            program.resize(program.size() - 2);
                            program.push_back({ .opchar = 'r', .length_or_distance = 0 });
                            break;
                        }
                        if ((i.opchar == '>' || i.opchar == '<') &&
                            i.length_or_distance >= 1 && i.length_or_distance <= 127) {
                            char scan_op = (i.opchar == '>') ? 'F' : 'B';
                            std::uint32_t step = i.length_or_distance;
                            program.resize(open_idx);
                            program.push_back({ .opchar = scan_op, .length_or_distance = step });
                            break;
                        }
                    }
                }
                program.push_back(inst);
                break;
            }

            case '>':
            case '<': {
                if (program.empty()) {
                    program.push_back(inst);
                    break;
                }

                BFInstruction &last_inst = program.back();
                if (last_inst.opchar == inst.opchar) {
                    last_inst.length_or_distance += inst.length_or_distance;
                } else if (last_inst.opchar == '>' || last_inst.opchar == '<') {
                    if (last_inst.length_or_distance == inst.length_or_distance) {
                        program.pop_back();
                    } else if (last_inst.length_or_distance > inst.length_or_distance) {
                        last_inst.length_or_distance -= inst.length_or_distance;
                    } else {
                        last_inst.opchar = inst.opchar;
                        last_inst.length_or_distance = inst.length_or_distance - last_inst.length_or_distance;
                    }
                } else {
                    program.push_back(inst);
                }
                break;
            }

            case '+':
            case '-': {
                if (program.empty()) {
                    program.push_back(inst);
                    break;
                }

                BFInstruction &last_inst = program.back();
                if (last_inst.opchar == inst.opchar) {
                    last_inst.length_or_distance += inst.length_or_distance;
                } else if (last_inst.opchar == '+' || last_inst.opchar == '-') {
                    if (last_inst.length_or_distance == inst.length_or_distance) {
                        program.pop_back();
                    } else if (last_inst.length_or_distance > inst.length_or_distance) {
                        last_inst.length_or_distance -= inst.length_or_distance;
                    } else {
                        last_inst.opchar = inst.opchar;
                        last_inst.length_or_distance = inst.length_or_distance - last_inst.length_or_distance;
                    }
                } else if (last_inst.opchar == 'r' || last_inst.opchar == 's') {
                    std::uint32_t base = (last_inst.opchar == 'r') ? 0 : last_inst.length_or_distance;
                    last_inst.opchar = 's';
                    last_inst.length_or_distance = static_cast<std::uint8_t>(
                        inst.opchar == '+' ? base + inst.length_or_distance : base - inst.length_or_distance
                    );
                } else {
                    program.push_back(inst);
                }
                break;
            }
            default: {
                continue;
            }
        }
    }
}

void optimize(std::vector<BFInstruction>& program, const std::vector<LinearLoop>& linear_loops) {
    // Runs lightweight peephole + block-level constant propagation passes directly on the instruction vector.
    bool changed = true;
    while (changed) {
        changed = false;
        std::vector<BFInstruction> out;
        out.reserve(program.size());

        std::int32_t ptr = 0;
        std::map<std::int32_t, std::uint8_t> known;

        auto reset_known = [&] {
            ptr = 0;
            known.clear();
        };

        for (std::size_t idx = 0; idx < program.size(); ++idx) {
            BFInstruction cur = program[idx];

            // Drop zero-length moves / adds
            if ((cur.opchar == '>' || cur.opchar == '<' || cur.opchar == '+' || cur.opchar == '-') &&
                cur.length_or_distance == 0) {
                changed = true;
                continue;
            }

            // Track block-level relative pointer and known cell values
            if (cur.opchar == '>') {
                std::int64_t next = static_cast<std::int64_t>(ptr) + static_cast<std::int64_t>(cur.length_or_distance);
                ptr = static_cast<std::int32_t>(next % static_cast<std::int64_t>(memory_size));
            } else if (cur.opchar == '<') {
                std::int64_t next = static_cast<std::int64_t>(ptr) - static_cast<std::int64_t>(cur.length_or_distance);
                std::int64_t mod = next % static_cast<std::int64_t>(memory_size);
                if (mod < 0) mod += static_cast<std::int64_t>(memory_size);
                ptr = static_cast<std::int32_t>(mod);
            } else if (cur.opchar == 'r') {
                if (auto it = known.find(ptr); it != known.end() && it->second == 0) {
                    changed = true;
                    continue;
                }
                known[ptr] = 0;
            } else if (cur.opchar == 's') {
                auto val = static_cast<std::uint8_t>(cur.length_or_distance);
                if (auto it = known.find(ptr); it != known.end() && it->second == val) {
                    changed = true;
                    continue;
                }
                known[ptr] = val;
            } else if (cur.opchar == '+' || cur.opchar == '-') {
                if (auto it = known.find(ptr); it != known.end()) {
                    std::uint8_t delta = (cur.opchar == '+')
                        ? static_cast<std::uint8_t>(cur.length_or_distance)
                        : static_cast<std::uint8_t>(-cur.length_or_distance);
                    it->second = static_cast<std::uint8_t>(it->second + delta);
                }
            } else if (cur.opchar == 'L') {
                const auto& ops = linear_loops[cur.length_or_distance];
                if (auto it = known.find(ptr); it != known.end()) {
                    std::uint8_t src = it->second;
                    if (src == 0) {
                        changed = true;
                        continue;
                    }
                    // Expand linear loop with known source constant into reset + constant adds
                    out.push_back({ .opchar = 'r', .length_or_distance = 0 });
                    known[ptr] = 0;
                    std::int64_t rel_pos = 0;
                    for (const auto& [offset, factor] : ops) {
                        std::int64_t move_delta = static_cast<std::int64_t>(offset) - rel_pos;
                        if (move_delta > 0) {
                            out.push_back({ .opchar = '>', .length_or_distance = static_cast<std::uint32_t>(move_delta) });
                        } else if (move_delta < 0) {
                            out.push_back({ .opchar = '<', .length_or_distance = static_cast<std::uint32_t>(-move_delta) });
                        }
                        rel_pos = offset;

                        auto add_val = static_cast<std::uint8_t>(static_cast<std::int32_t>(src) * static_cast<std::int32_t>(factor));
                        auto target_off = static_cast<std::int32_t>(blob::normalize_offset(ptr + offset));
                        if (add_val != 0) {
                            out.push_back({ .opchar = '+', .length_or_distance = add_val });
                            if (auto tit = known.find(target_off); tit != known.end()) {
                                tit->second = static_cast<std::uint8_t>(tit->second + add_val);
                            }
                        }
                    }
                    if (rel_pos > 0) {
                        out.push_back({ .opchar = '<', .length_or_distance = static_cast<std::uint32_t>(rel_pos) });
                    } else if (rel_pos < 0) {
                        out.push_back({ .opchar = '>', .length_or_distance = static_cast<std::uint32_t>(-rel_pos) });
                    }
                    changed = true;
                    continue;
                }
                // Unknown source: src becomes 0, all targets become unknown
                known[ptr] = 0;
                for (const auto& [offset, factor] : ops) {
                    (void)factor;
                    auto target_off = static_cast<std::int32_t>(blob::normalize_offset(ptr + offset));
                    known.erase(target_off);
                }
            } else if ((cur.opchar == 'F' || cur.opchar == 'B') &&
                       known.contains(ptr) && known[ptr] == 0) {
                changed = true;
                continue;
            } else if (cur.opchar == '[' && known.contains(ptr) && known[ptr] == 0) {
                std::size_t depth = 1;
                std::size_t j = idx + 1;
                while (j < program.size() && depth > 0) {
                    if (program[j].opchar == '[') depth++;
                    else if (program[j].opchar == ']') depth--;
                    j++;
                }
                if (depth == 0) {
                    idx = j - 1;
                    changed = true;
                    continue;
                }
                reset_known();
            } else if (cur.opchar == ',' || cur.opchar == '[' || cur.opchar == ']' ||
                       cur.opchar == 'F' || cur.opchar == 'B' || cur.opchar == 'I' || cur.opchar == 'm') {
                reset_known();
            }

            if (!out.empty()) {
                BFInstruction& prev = out.back();

                // Dead store / fold r/s followed by r/s or +/-
                if (prev.opchar == 'r' || prev.opchar == 's') {
                    std::uint8_t prev_val = (prev.opchar == 'r') ? 0 : static_cast<std::uint8_t>(prev.length_or_distance);

                    if (cur.opchar == 'r' || cur.opchar == 's') {
                        prev = cur;
                        changed = true;
                        continue;
                    }
                    if (cur.opchar == '+' || cur.opchar == '-') {
                        std::uint8_t delta = (cur.opchar == '+')
                            ? static_cast<std::uint8_t>(cur.length_or_distance)
                            : static_cast<std::uint8_t>(-cur.length_or_distance);
                        auto next_val = static_cast<std::uint8_t>(prev_val + delta);
                        prev.opchar = (next_val == 0) ? 'r' : 's';
                        prev.length_or_distance = next_val;
                        changed = true;
                        continue;
                    }
                }

                // Linear loop L leaves current cell at 0, so a following 'r' is redundant
                if (prev.opchar == 'L' && cur.opchar == 'r') {
                    changed = true;
                    continue;
                }
            }

            out.push_back(cur);
        }

        program = std::move(out);
    }
}

void partial_eval(std::vector<BFInstruction>& program, const std::vector<LinearLoop>& linear_loops, bool no_output) {
    constexpr std::uint64_t max_steps = 1'000'000;
    std::vector<std::size_t> jump(program.size(), 0);
    std::vector<std::size_t> stack;
    for (std::size_t i = 0; i < program.size(); ++i) {
        if (program[i].opchar == '[') {
            stack.push_back(i);
        } else if (program[i].opchar == ']') {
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

        switch (inst.opchar) {
            case '+': {
                tape[ptr] = static_cast<std::uint8_t>(tape[ptr] + static_cast<std::uint8_t>(inst.length_or_distance));
                break;
            }
            case '-': {
                tape[ptr] = static_cast<std::uint8_t>(tape[ptr] - static_cast<std::uint8_t>(inst.length_or_distance));
                break;
            }
            case '>': {
                ptr = (ptr + inst.length_or_distance) % memory_size;
                break;
            }
            case '<': {
                std::size_t shift = inst.length_or_distance % memory_size;
                ptr = (ptr + memory_size - shift) % memory_size;
                break;
            }
            case 'r': {
                tape[ptr] = 0;
                break;
            }
            case 's': {
                tape[ptr] = static_cast<std::uint8_t>(inst.length_or_distance);
                break;
            }
            case 'm': {
                std::size_t target = (ptr + inst.length_or_distance) % memory_size;
                tape[target] = static_cast<std::uint8_t>(tape[target] + tape[ptr]);
                tape[ptr] = 0;
                break;
            }
            case 'L': {
                std::uint8_t src = tape[ptr];
                tape[ptr] = 0;
                if (src != 0) {
                    for (const auto& [offset, factor] : linear_loops[inst.length_or_distance]) {
                        auto pos_off = blob::normalize_offset(offset);
                        std::size_t target = (ptr + pos_off) % memory_size;
                        auto delta = static_cast<std::uint8_t>(static_cast<std::int32_t>(src) * static_cast<std::int32_t>(factor));
                        tape[target] = static_cast<std::uint8_t>(tape[target] + delta);
                    }
                }
                break;
            }
            case 'F': {
                std::size_t step = inst.length_or_distance % memory_size;
                while (tape[ptr] != 0) {
                    if (++steps >= max_steps) return;
                    ptr = (ptr + step) % memory_size;
                }
                break;
            }
            case 'B': {
                std::size_t step = inst.length_or_distance % memory_size;
                while (tape[ptr] != 0) {
                    if (++steps >= max_steps) return;
                    ptr = (ptr + memory_size - step) % memory_size;
                }
                break;
            }
            case '[': {
                if (tape[ptr] == 0) {
                    pc = jump[pc];
                }
                break;
            }
            case ']': {
                if (tape[ptr] != 0) {
                    pc = jump[pc];
                }
                break;
            }
            case '.': {
                if (!no_output) {
                    output.push_back(tape[ptr]);
                }
                break;
            }
            case ',':
            case 'I':
            default: {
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
            program.push_back({ .opchar = 's', .length_or_distance = ch });
            program.push_back({ .opchar = '.', .length_or_distance = 1 });
        }
    }
}

void batch_const_outputs(std::vector<BFInstruction>& program, std::vector<std::string>& const_strings, bool no_output) {
    if (no_output) {
        return;
    }

    std::vector<BFInstruction> out;
    out.reserve(program.size());

    std::size_t idx = 0;
    while (idx < program.size()) {
        std::string buf;
        std::size_t run_end = idx;
        std::uint8_t last_val = 0;

        while (run_end + 1 < program.size()) {
            const auto& set_inst = program[run_end];
            const auto& dot_inst = program[run_end + 1];
            if ((set_inst.opchar == 'r' || set_inst.opchar == 's') && dot_inst.opchar == '.') {
                auto val = (set_inst.opchar == 'r') ? std::uint8_t{0} : static_cast<std::uint8_t>(set_inst.length_or_distance);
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
            out.push_back({ .opchar = 'P', .length_or_distance = str_idx });
            out.push_back({ .opchar = (last_val == 0) ? 'r' : 's', .length_or_distance = last_val });
            idx = run_end;
        } else {
            out.push_back(program[idx]);
            idx++;
        }
    }

    program = std::move(out);
}

std::uint64_t write_bf(JitFunction& jfn, std::vector<BFInstruction>& program, const std::vector<LinearLoop>& linear_loops, const std::vector<std::string>& const_strings, bool is_aot = false, bool no_output = false) {
    uint8_t* content = jfn.content;
    std::vector<std::size_t> loop_stack;

    if (!is_aot) {
        blob::add_prologue(content);
        blob::add_move_args(content);
    }

    struct PendingCellOp {
        bool is_set = false;
        std::uint8_t value = 0;
    };

    std::int32_t ptr_off = 0;
    std::map<std::int32_t, PendingCellOp> pending;

    auto flush_pending = [&] {
        std::uint32_t cached_edx_offset = 0;
        bool has_cached_edx = false;
        for (const auto& [off, op] : pending) {
            if (op.is_set) {
                blob::emit_set_at_offset(content, off, op.value, cached_edx_offset, has_cached_edx);
            } else if (op.value != 0) {
                blob::emit_add_at_offset(content, off, static_cast<std::int8_t>(op.value), cached_edx_offset, has_cached_edx);
            }
        }
        pending.clear();

        if (ptr_off > 0) {
            if (std::cmp_less_equal(ptr_off, memory_size / 2)) {
                blob::add_move(content, static_cast<std::uint32_t>(ptr_off));
            } else {
                blob::add_move_back(content, static_cast<std::uint32_t>(memory_size - ptr_off));
            }
        }
        ptr_off = 0;
    };

    for (auto& inst : program) {
        switch (inst.opchar) {
            case '+':
            case '-': {
                std::uint8_t delta = (inst.opchar == '+')
                    ? static_cast<std::uint8_t>(inst.length_or_distance)
                    : static_cast<std::uint8_t>(-inst.length_or_distance);
                auto& op = pending[ptr_off];
                op.value = static_cast<std::uint8_t>(op.value + delta);
                break;
            }

            case '>': {
                std::int64_t next = static_cast<std::int64_t>(ptr_off) + static_cast<std::int64_t>(inst.length_or_distance);
                ptr_off = static_cast<std::int32_t>(next % static_cast<std::int64_t>(memory_size));
                break;
            }

            case '<': {
                std::int64_t next = static_cast<std::int64_t>(ptr_off) - static_cast<std::int64_t>(inst.length_or_distance);
                std::int64_t mod = next % static_cast<std::int64_t>(memory_size);
                if (mod < 0) mod += static_cast<std::int64_t>(memory_size);
                ptr_off = static_cast<std::int32_t>(mod);
                break;
            }

            case 'r': {
                pending[ptr_off] = { .is_set = true, .value = 0 };
                break;
            }

            case 's': {
                pending[ptr_off] = { .is_set = true, .value = static_cast<std::uint8_t>(inst.length_or_distance) };
                break;
            }

            case '.': {
                flush_pending();
                if (!no_output) {
                    blob::add_print(content);
                }
                break;
            }

            case ',': {
                flush_pending();
                blob::add_input(content);
                break;
            }

            case '[': {
                flush_pending();
                loop_stack.push_back(content - jfn.content);
                // 임시 값
                blob::add_loop_start(content, 0);
                break;
            }

            case ']': {
                flush_pending();
                if (loop_stack.empty()) {
                    throw std::runtime_error("일치하는 대괄호가 없습니다.");
                }

                std::size_t open_idx = loop_stack.back();
                loop_stack.pop_back();

                std::size_t raw_distance = content - jfn.content - open_idx;
                if (raw_distance > std::numeric_limits<std::int32_t>::max()) {
                    throw std::runtime_error("대괄호 사이의 거리가 너무 멉니다."); // TODO: thnms - improve this
                }

                auto distance = static_cast<std::int32_t>(raw_distance); // distance
                std::int32_t fw_d = distance; // forward
                std::int32_t bw_d = -distance; // back

                std::uint8_t *patch_ptr = jfn.content + open_idx + blob::templates::loop_start_patch.offset;
                memcpy(patch_ptr, &fw_d, 4);

                blob::add_loop_end(content, bw_d);
                break;
            }

            case 'm': {
                flush_pending();
                blob::add_move_cell(content, inst.length_or_distance % memory_size);
                break;
            }

            case 'L': {
                flush_pending();
                blob::emit_linear_loop(content, linear_loops[inst.length_or_distance]);
                break;
            }

            case 'F': {
                flush_pending();
                blob::emit_scan_right_imm8(content, static_cast<std::uint8_t>(inst.length_or_distance));
                break;
            }

            case 'B': {
                flush_pending();
                blob::emit_scan_left_imm8(content, static_cast<std::uint8_t>(inst.length_or_distance));
                break;
            }

            case 'I': {
                flush_pending();
                blob::emit_infinite_loop_trap(content, reinterpret_cast<std::uint64_t>(&on_infinite_loop));
                break;
            }

            case 'P': {
                flush_pending();
                if (!no_output) {
                    const auto& str = const_strings[inst.length_or_distance];
                    if (is_aot) {
                        for (char ch : str) {
                            blob::add_set_cell(content, static_cast<std::uint8_t>(ch));
                            blob::add_print(content);
                        }
                    } else {
                        blob::emit_print_string(
                            content,
                            reinterpret_cast<std::uint64_t>(&print_const_string),
                            reinterpret_cast<std::uint64_t>(str.data()),
                            static_cast<std::uint64_t>(str.size())
                        );
                    }
                }
                break;
            }

            default: break;
        }
    }

    flush_pending();

    if (!is_aot) { blob::add_epilogue(content); }

    return content - jfn.content;
}

enum class OSType : std::uint8_t {
    Unknown,
    WindowsNT,
    Unix, // including Unix like
};

#if defined(_WIN32) || defined(_WIN64)
    constexpr OSType current_os = OSType::WindowsNT;
#elif defined(__unix__) || defined(__unix) || (defined(__APPLE__) && defined(__MACH__))
    constexpr OSType current_os = OSType::Unix;
#else
    constexpr OSType current_os = OSType::Unknown;
#endif

static_assert(current_os != OSType::Unknown, "지원되지 않는 OS에서 컴파일을 시도했습니다.");

void dummy() {} // Some empty function

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif
constexpr std::uint8_t aot_prologue[] = { // NOLINT(modernize-avoid-c-arrays)
    #embed "../aot_asm/aot_prologue.asm"
};

constexpr std::uint8_t aot_epilogue[] = { // NOLINT(modernize-avoid-c-arrays)
    #embed "../aot_asm/aot_epilogue.asm"
};
#ifdef __clang__
#pragma clang diagnostic pop
#endif

int main(int argc, char *argv[]) {
    cxxopts::Options options("fastbf", "Simple JIT Interpreter for Brainfuck");
    options.add_options()
        ("h,help", "Show help")
        ("f,file", "Brainfuck program file to run", cxxopts::value<std::string>())
        ("q,no-output", "No output (ignores '.' (print), but does not ignore ',' (input))")
        ("c,compile", "Compiles program and saves executable at specified path.",
            cxxopts::value<std::string>()
        )
        ("k,keep-tmp", "Keep temporary files")
        ("trap-inf", "Detect guaranteed infinite loops and abort with a message at runtime (JIT mode)");
    options.parse_positional({ "file" });

    cxxopts::ParseResult parsed_args;
    try {
        parsed_args = options.parse(argc, argv);
    } catch (const cxxopts::exceptions::exception& e) {
        std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m " << e.what() << '\n';
        return 1;
    }

    if (parsed_args.contains("help") || !parsed_args.contains("file")) {
        std::cout << options.help() << '\n';
        return parsed_args.contains("help") ? 0 : 1;
    }

    std::optional<std::string> compile_output_name = parsed_args["compile"].as_optional<std::string>();
    bool keep_tmp = parsed_args["keep-tmp"].as<bool>();
    bool trap_inf = parsed_args["trap-inf"].as<bool>();
    if (trap_inf && compile_output_name.has_value()) {
        std::cerr << "\x1b[1;33m[fastbf] 경고:\x1b[0m --trap-inf는 현재 JIT 모드에서만 지원됩니다. (-c에서는 비활성화)\n";
        trap_inf = false;
    }

    std::filesystem::path src_path(parsed_args["file"].as<std::string>());
    std::ifstream file(src_path, std::ios::binary);

    if (!file.good()) {
        std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m 파일을 찾을 수 없습니다: " << src_path.string() << '\n';
        return 1;
    }
    JitFunction jfn(jit_function_size); // 5 MiB
    std::size_t len;
    {
        std::vector<BFInstruction> program{};
        std::vector<LinearLoop> linear_loops{};
        std::vector<std::string> const_strings{};
        try {
            parse(file, program, linear_loops, trap_inf);
            optimize(program, linear_loops);
            partial_eval(program, linear_loops, parsed_args["no-output"].as<bool>());
            batch_const_outputs(program, const_strings, parsed_args["no-output"].as<bool>());
            len = write_bf(jfn, program, linear_loops, const_strings, compile_output_name.has_value(), parsed_args["no-output"].as<bool>());
        } catch (std::runtime_error &e) {
            std::cerr << "\x1b[1;31m[fastbf] 파싱 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }
        jfn.end();

    if (compile_output_name.has_value()) {
        auto cleanup_tmp = [&] {
            if (!keep_tmp) {
                std::error_code ec;
                std::filesystem::remove(".temp.s", ec);
                std::filesystem::remove(".temp.o", ec);
            }
        };

        std::ofstream out(".temp.s");
        if (!out.good()) {
            std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m 임시 파일(.temp.s)을 생성할 수 없습니다.\n";
            return 1;
        }

        out << aot_prologue;
        if (len == 0) {
            out << "0x90"; // nop when program is empty (e.g. -q with compile-time folded program)
        } else {
            std::uint8_t *content_end = jfn.content + len;
            for (std::uint8_t *ptr = jfn.content; ptr < content_end; ptr++) {
                out << static_cast<int>(*ptr);
                if (ptr != content_end - 1) { out << ", "; }
            }
        }
        out << '\n' << aot_epilogue;
        out.close();

        std::string nasm_cmd = std::string("nasm -f ") + (current_os == OSType::WindowsNT ? "win64" : "elf64") + " .temp.s -o .temp.o";
        if (std::system(nasm_cmd.c_str()) != 0) {
            std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m nasm 어셈블에 실패했습니다.\n";
            cleanup_tmp();
            return 1;
        }

        std::string quoted_out = "\"" + *compile_output_name + "\"";
        std::string clang_cmd = (current_os == OSType::WindowsNT)
            ? ("clang .temp.o -target x86_64-w64-windows-gnu -o " + quoted_out + " -lucrt")
            : ("clang .temp.o -target x86_64-unknown-linux-gnu -o " + quoted_out + " -lc");
        if (std::system(clang_cmd.c_str()) != 0) {
            std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m clang 링크에 실패했습니다.\n";
            cleanup_tmp();
            return 1;
        }

        cleanup_tmp();
    } else {
        BrainfuckState state;
        std::int64_t putchar_addr;
        putchar_addr = reinterpret_cast<std::int64_t>(&putchar);
        jfn.call(&state, putchar_addr, reinterpret_cast<std::int64_t>(&getchar)); // NOLINT
    }
    }

    return 0;
}
