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

enum class OpCode : std::uint8_t {
    Add,         // mem[ptr] += static_cast<int8_t>(arg) (wrapped mod 256)
    Set,         // mem[ptr] = static_cast<uint8_t>(arg) (0 covers reset)
    Move,        // ptr += arg
    MoveBack,    // ptr -= arg
    Print,       // putchar(mem[ptr])
    Input,       // mem[ptr] = getchar()
    LoopStart,   // [
    LoopEnd,     // ]
    MoveCell,    // [->+<] / [-<+>], target offset in arg
    LinearLoop,  // index into linear_loops
    ScanRight,   // [>>>...], step in arg (1..127)
    ScanLeft,    // [<<<...], step in arg (1..127)
    TrapInfLoop, // guaranteed infinite loop trap (--trap-inf)
    PrintString, // index into const_strings
};

struct Instruction {
    OpCode op;
    std::uint32_t arg = 0;
};
static_assert(sizeof(Instruction) == 8);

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

void parse(std::istream& file, std::vector<Instruction> &program, std::vector<LinearLoop> &linear_loops, bool trap_inf) {
    std::vector<std::size_t> loop_stack;
    char chr;
    while (file.get(chr)) {
        if (!isBFChar(chr)) { continue; }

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

void optimize(std::vector<Instruction>& program, const std::vector<LinearLoop>& linear_loops) {
    // Runs lightweight peephole + block-level constant propagation passes directly on the instruction vector.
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

            // Drop zero-length moves / adds
            if ((cur.op == OpCode::Move || cur.op == OpCode::MoveBack || cur.op == OpCode::Add) &&
                cur.arg == 0) {
                changed = true;
                continue;
            }

            // Track block-level relative pointer and known cell values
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
                        // Expand linear loop with known source constant into reset + constant adds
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
                    // Unknown source: src becomes 0, all targets become unknown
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
                case OpCode::Input:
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

                // Dead store / fold Set followed by Set or Add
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

                // Linear loop leaves current cell at 0, so a following Set(0) is redundant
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

void partial_eval(std::vector<Instruction>& program, const std::vector<LinearLoop>& linear_loops, bool no_output) {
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

void batch_const_outputs(std::vector<Instruction>& program, std::vector<std::string>& const_strings, bool no_output) {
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

std::uint64_t write_bf(JitFunction& jfn, std::vector<Instruction>& program, const std::vector<LinearLoop>& linear_loops, const std::vector<std::string>& const_strings, bool is_aot = false, bool no_output = false) {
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
        switch (inst.op) {
            case OpCode::Add: {
                auto& op = pending[ptr_off];
                op.value = static_cast<std::uint8_t>(op.value + static_cast<std::uint8_t>(inst.arg));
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

            case OpCode::Set: {
                pending[ptr_off] = { .is_set = true, .value = static_cast<std::uint8_t>(inst.arg) };
                break;
            }

            case OpCode::Print: {
                flush_pending();
                if (!no_output) {
                    blob::add_print(content);
                }
                break;
            }

            case OpCode::Input: {
                flush_pending();
                blob::add_input(content);
                break;
            }

            case OpCode::LoopStart: {
                flush_pending();
                loop_stack.push_back(content - jfn.content);
                // 임시 값
                blob::add_loop_start(content, 0);
                break;
            }

            case OpCode::LoopEnd: {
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

            case OpCode::MoveCell: {
                flush_pending();
                blob::add_move_cell(content, inst.arg % memory_size);
                break;
            }

            case OpCode::LinearLoop: {
                flush_pending();
                blob::emit_linear_loop(content, linear_loops[inst.arg]);
                break;
            }

            case OpCode::ScanRight: {
                flush_pending();
                blob::emit_scan_right_imm8(content, static_cast<std::uint8_t>(inst.arg));
                break;
            }

            case OpCode::ScanLeft: {
                flush_pending();
                blob::emit_scan_left_imm8(content, static_cast<std::uint8_t>(inst.arg));
                break;
            }

            case OpCode::TrapInfLoop: {
                flush_pending();
                blob::emit_infinite_loop_trap(content, reinterpret_cast<std::uint64_t>(&on_infinite_loop));
                break;
            }

            case OpCode::PrintString: {
                flush_pending();
                if (!no_output) {
                    const auto& str = const_strings[inst.arg];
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

void emit_nasm(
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

    std::filesystem::path src_path(parsed_args["file"].as<std::string>());
    std::ifstream file(src_path, std::ios::binary);

    if (!file.good()) {
        std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m 파일을 찾을 수 없습니다: " << src_path.string() << '\n';
        return 1;
    }
    if (compile_output_name.has_value()) {
        std::vector<Instruction> program{};
        std::vector<LinearLoop> linear_loops{};
        std::vector<std::string> const_strings{};
        try {
            parse(file, program, linear_loops, trap_inf);
            optimize(program, linear_loops);
            partial_eval(program, linear_loops, parsed_args["no-output"].as<bool>());
            batch_const_outputs(program, const_strings, parsed_args["no-output"].as<bool>());
        } catch (std::runtime_error &e) {
            std::cerr << "\x1b[1;31m[fastbf] 파싱 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }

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

        try {
            emit_nasm(out, program, linear_loops, const_strings, parsed_args["no-output"].as<bool>());
        } catch (std::runtime_error &e) {
            out.close();
            cleanup_tmp();
            std::cerr << "\x1b[1;31m[fastbf] 코드 생성 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }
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
        JitFunction jfn(jit_function_size); // 5 MiB
        std::vector<Instruction> program{};
        std::vector<LinearLoop> linear_loops{};
        std::vector<std::string> const_strings{};
        try {
            parse(file, program, linear_loops, trap_inf);
            optimize(program, linear_loops);
            partial_eval(program, linear_loops, parsed_args["no-output"].as<bool>());
            batch_const_outputs(program, const_strings, parsed_args["no-output"].as<bool>());
            (void)write_bf(jfn, program, linear_loops, const_strings, false, parsed_args["no-output"].as<bool>());
        } catch (std::runtime_error &e) {
            std::cerr << "\x1b[1;31m[fastbf] 파싱 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }
        jfn.end();

        BrainfuckState state;
        std::int64_t putchar_addr = reinterpret_cast<std::int64_t>(&putchar); // NOLINT
        jfn.call(&state, putchar_addr, reinterpret_cast<std::int64_t>(&getchar)); // NOLINT
    }

    return 0;
}
