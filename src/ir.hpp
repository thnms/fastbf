#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "blob.hpp"

constexpr std::size_t memory_size = blob::tape_size;

struct BrainfuckState {
    std::array<std::uint8_t, memory_size> memory{};
};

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

struct Program {
    std::vector<Instruction> code;
    std::vector<LinearLoop> linear_loops;
    std::vector<std::string> const_strings;
};

struct CompileOptions {
    bool no_output = false;
    bool trap_inf = false;
    bool use_avx2 = false;
    int opt_level = 2; // 0: minimal, 1: peephole + batching, 2: full (default)
    bool opt_mem = false;
    bool opt_size = false;
    std::size_t tape_size = blob::tape_size;
};

inline bool is_bf_char(char chr) {
    return (chr == '>' || chr == '<' || chr == '+' || chr == '-' ||
            chr == '[' || chr == ']' || chr == '.' || chr == ',' ||
            chr == '?');
}

inline std::vector<std::uint32_t> compute_matching_brackets(const std::vector<Instruction>& code) {
    std::vector<std::uint32_t> match_bracket(code.size(), 0);
    std::vector<std::uint32_t> bstack;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (code[i].op == OpCode::LoopStart) {
            bstack.push_back(static_cast<std::uint32_t>(i));
        } else if (code[i].op == OpCode::LoopEnd && !bstack.empty()) {
            std::uint32_t open = bstack.back();
            bstack.pop_back();
            match_bracket[open] = static_cast<std::uint32_t>(i);
            match_bracket[i] = open;
        }
    }
    return match_bracket;
}

struct CachedLoopPlan {
    std::map<std::int32_t, std::uint8_t> reg_map;
    std::vector<std::pair<std::int32_t, std::uint8_t>> cached_list;
    std::map<std::int32_t, bool> dirty;
};

inline std::optional<CachedLoopPlan> analyze_cached_loop(
    const Program& prog,
    std::size_t open_idx,
    std::size_t close_idx,
    std::size_t tape_size,
    std::size_t max_regs = 4
) {
    const auto& program = prog.code;
    const auto& linear_loops = prog.linear_loops;

    std::int32_t ptr = 0;
    std::vector<std::int32_t> loop_entry_ptr;
    std::map<std::int32_t, std::size_t> freq;
    CachedLoopPlan plan;

    auto bump_ptr = [&](std::int64_t delta) {
        std::int64_t mod = (static_cast<std::int64_t>(ptr) + delta) % static_cast<std::int64_t>(tape_size);
        if (mod < 0) mod += static_cast<std::int64_t>(tape_size);
        ptr = static_cast<std::int32_t>(mod);
    };

    auto touch = [&](std::int32_t off, bool is_write, std::size_t weight) {
        auto norm = static_cast<std::int32_t>(blob::normalize_offset(off, tape_size));
        freq[norm] += weight;
        if (is_write) {
            plan.dirty[norm] = true;
        }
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
                if (loop_entry_ptr.empty() || ptr != loop_entry_ptr.back()) {
                    return std::nullopt;
                }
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
                return std::nullopt;
        }
    }

    if (loop_entry_ptr.size() != 1 || ptr != loop_entry_ptr.back() || freq.empty()) {
        return std::nullopt;
    }

    std::vector<std::pair<std::int32_t, std::size_t>> ranked(freq.begin(), freq.end());
    std::ranges::sort(ranked, [](const auto& a, const auto& b) { return a.second > b.second; });

    std::size_t num_regs = std::min(max_regs, ranked.size());
    for (std::size_t r = 0; r < num_regs; ++r) {
        auto reg_id = static_cast<std::uint8_t>(r);
        plan.reg_map[ranked[r].first] = reg_id;
        plan.cached_list.emplace_back(ranked[r].first, reg_id);
    }
    return plan;
}

inline void dump_ir(std::ostream& out, const Program& prog) {
    out << "; fastbf IR: " << prog.code.size() << " instructions, "
        << prog.linear_loops.size() << " linear loops, "
        << prog.const_strings.size() << " const strings\n";

    if (!prog.const_strings.empty()) {
        out << "\n.const_strings:\n";
        for (std::size_t i = 0; i < prog.const_strings.size(); ++i) {
            out << "  S" << i << " = \"";
            for (char raw : prog.const_strings[i]) {
                auto ch = static_cast<unsigned char>(raw);
                switch (raw) {
                    case '\n': out << "\\n"; break;
                    case '\r': out << "\\r"; break;
                    case '\t': out << "\\t"; break;
                    case '\\': out << "\\\\"; break;
                    case '"': out << "\\\""; break;
                    default:
                        if (ch >= 0x20 && ch < 0x7F) {
                            out << raw;
                        } else {
                            out << "\\x" << std::hex << std::setw(2) << std::setfill('0')
                                << static_cast<unsigned int>(ch) << std::dec << std::setfill(' ');
                        }
                        break;
                }
            }
            out << "\" (len=" << prog.const_strings[i].size() << ")\n";
        }
    }

    if (!prog.linear_loops.empty()) {
        out << "\n.linear_loops:\n";
        for (std::size_t i = 0; i < prog.linear_loops.size(); ++i) {
            out << "  L" << i << ": ";
            const auto& ops = prog.linear_loops[i];
            for (std::size_t j = 0; j < ops.size(); ++j) {
                if (j > 0) out << ", ";
                out << "[" << (ops[j].first >= 0 ? "+" : "") << ops[j].first << "] += "
                    << static_cast<int>(ops[j].second) << "*src";
            }
            out << '\n';
        }
    }

    out << "\n.code:\n";
    std::size_t indent = 0;
    for (std::size_t i = 0; i < prog.code.size(); ++i) {
        const auto& inst = prog.code[i];
        if (inst.op == OpCode::LoopEnd && indent > 0) {
            indent--;
        }
        out << "  " << std::setw(5) << i << ": ";
        for (std::size_t k = 0; k < indent; ++k) {
            out << "  ";
        }
        switch (inst.op) {
            case OpCode::Add:
                out << "Add " << static_cast<int>(static_cast<std::int8_t>(inst.arg));
                break;
            case OpCode::Set:
                out << "Set " << static_cast<unsigned int>(static_cast<std::uint8_t>(inst.arg));
                break;
            case OpCode::Move:
                out << "Move +" << inst.arg;
                break;
            case OpCode::MoveBack:
                out << "MoveBack -" << inst.arg;
                break;
            case OpCode::Print:
                out << "Print";
                break;
            case OpCode::Input:
                out << "Input";
                break;
            case OpCode::LoopStart:
                out << "LoopStart [";
                indent++;
                break;
            case OpCode::LoopEnd:
                out << "LoopEnd ]";
                break;
            case OpCode::MoveCell:
                out << "MoveCell +" << inst.arg;
                break;
            case OpCode::LinearLoop:
                out << "LinearLoop L" << inst.arg;
                break;
            case OpCode::ScanRight:
                out << "ScanRight step=" << inst.arg;
                break;
            case OpCode::ScanLeft:
                out << "ScanLeft step=" << inst.arg;
                break;
            case OpCode::TrapInfLoop:
                out << "TrapInfLoop";
                break;
            case OpCode::PrintString:
                out << "PrintString S" << inst.arg;
                break;
        }
        out << '\n';
    }
}
