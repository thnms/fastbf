#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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
