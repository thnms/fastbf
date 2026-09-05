// #define THREADED // Enable threaded (disable JIT)
#include <ostream>
#include <stdexcept>
// #define DEBUG_JIT // Prints everything

#include <iostream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <fstream>
#include <filesystem>
#include <array>
#ifndef THREADED
#include "jit_func.hpp"
#include "blob.hpp"
#endif

struct BrainfuckState;

#ifdef THREADED
struct FunctionCall {
    void(*fn)(BrainfuckState&, std::int64_t);
    std::int64_t arg;
};
#endif

struct BrainfuckState {
    std::array<std::uint8_t, 30000> memory{};
    #ifdef THREADED
    std::size_t pointer = 0; // 실행
    #endif
    std::size_t cursor = 0; // 메모리

    #ifdef THREADED
    void run(std::vector<FunctionCall>& calls) {
        while (pointer < calls.size()) {
            FunctionCall call = calls[pointer];
            call.fn(*this, call.arg);
            pointer++;
        }
    }
    #endif
};

struct BFInstruction {
    char opchar;
    std::uint32_t length_or_distance;
};

int isBFChar(char a) {
    return (a == '>' || a == '<' || a == '+' || a == '-' ||
        a == '[' || a == ']' || a == '.' || a == ',' ||
        a == '?');
}

void parse(std::istream& file, std::vector<BFInstruction> &program) {
    std::vector<std::size_t> jump_stack;

    char ch;
    char tmp;
    while (file.get(ch)) {
        if (!isBFChar(ch)) continue;

        BFInstruction inst;
        inst.opchar = ch;
        inst.length_or_distance = 1;
        std::size_t i = program.size();
        
        switch (ch) {
            case '.':
            case ',':
            case '?': {
                program.push_back(inst);
                break;
            }
            case '[': {
                jump_stack.push_back(i);
                program.push_back(inst);
                break;
            }
            case '>':
            case '<':
            case '+':
            case '-': {
                inst.length_or_distance = 1;
                int found = 0;
                while (file.get(tmp)) {
                if (!isBFChar(tmp)) continue;
                if (tmp != ch) {
                    file.seekg(-1, std::ios::cur);
                    found = 1;
                    break;
                }
                inst.length_or_distance++;
                }
                if (!found) file.seekg(-1, std::ios::cur);

                program.push_back(inst);
                break;
            }
            case ']': {
                if (jump_stack.empty()) {
                    throw std::runtime_error(std::string("Syntax Error: Unmatched [ at instruction index ") + std::to_string(i));
                }

                std::size_t open_idx = jump_stack.back();
                jump_stack.pop_back();

                std::size_t close_idx = program.size();
                program.push_back(inst);

                std::uint32_t diff = close_idx - open_idx;
                program[open_idx].length_or_distance = diff;
                program[close_idx].length_or_distance = diff;
                break;
            }
            default: {
                continue;
            }
        }
    }
}

#ifdef THREADED
namespace bf_op {
    using PutCharFunc = int(*)(int);
    using GetCharFunc = int(*)();

    void __attribute__((noinline)) add(BrainfuckState& state, std::int64_t amount) {
        state.memory.data()[state.cursor] += amount;
    }

    void __attribute__((noinline)) move(BrainfuckState& state, std::int64_t amount) {
        std::int64_t new_cursor = static_cast<std::int64_t>(state.cursor) + amount;
        new_cursor = (new_cursor % 30000 + 30000) % 30000;
        state.cursor = static_cast<std::size_t>(new_cursor);
    }

    void __attribute__((noinline)) print(BrainfuckState& state, std::int64_t putfn) {
        reinterpret_cast<PutCharFunc>(putfn)(state.memory.data()[state.cursor]);
    }

    void __attribute__((noinline)) input(BrainfuckState& state, std::int64_t getfn) {
        state.memory.data()[state.cursor] = reinterpret_cast<GetCharFunc>(getfn)();
    }

    void __attribute__((noinline)) loop_start(BrainfuckState& state, std::int64_t arg) {
        if (state.memory.data()[state.cursor] == 0) state.pointer = arg - 1;
    }

    void __attribute__((noinline)) loop_end(BrainfuckState& state, std::int64_t arg) {
        if (state.memory.data()[state.cursor] != 0) state.pointer = arg - 1;
    }
}

std::vector<FunctionCall> to_call_list(std::vector<BFInstruction> &program) {
    std::vector<FunctionCall> call_list{};
    std::stack<std::size_t> loop_stack{};

    for (BFInstruction inst : program) {
        size_t current_idx = call_list.size();

        switch (inst.opchar) {
            case '+': call_list.push_back({ bf_op::add, inst.length_or_distance }); break;
            case '-': call_list.push_back({ bf_op::add, -inst.length_or_distance }); break;
            case '>': call_list.push_back({ bf_op::move, inst.length_or_distance }); break;
            case '<': call_list.push_back({ bf_op::move, -inst.length_or_distance }); break;
            case '.': call_list.push_back({ bf_op::print, reinterpret_cast<std::int64_t>(&putchar) }); break;
            case ',': call_list.push_back({ bf_op::input, reinterpret_cast<std::int64_t>(&getchar) }); break;
            case '[': {
                call_list.push_back({ bf_op::loop_start, 0 });
                loop_stack.push(current_idx);
                break;
            }
            case ']': {
                if (loop_stack.empty()) throw std::runtime_error("Syntax Error: Unmatched ']'");
                std::int32_t idx = static_cast<std::int32_t>(loop_stack.top());
                call_list.push_back({ bf_op::loop_end, idx+1 });
                call_list[idx].arg = current_idx+1;
                loop_stack.pop();
                break;
            }
        }
    }
    return call_list;
}
#else
std::uint64_t write_bf(JitFunction& jfn, std::vector<BFInstruction>& program) {
    uint8_t* content = jfn.content;
    std::vector<std::size_t> loop_stack;

    add_prologue(content);
    add_move_args(content);

    for (auto& inst : program) {
        switch (inst.opchar) {
            case '+':
            case '-': {
                int64_t amount = (inst.opchar == '+') ? inst.length_or_distance : -static_cast<int64_t>(inst.length_or_distance);
                add_add(content, amount);
                break;
            }

            case '>': {
                add_move(content, inst.length_or_distance);
                break;
            }

            case '<': {
                add_move_back(content, inst.length_or_distance);
                break;
            }

            case '.': {
                add_print(content);
                break;
            }

            case ',': {
                add_input(content);
                break;
            }

            case '[': {
                loop_stack.push_back(content - jfn.content);
                // 임시 값
                add_loop_start(content, 0);
                break;
            }

            case ']': {
                if (loop_stack.empty()) {
                    throw std::runtime_error("Mismatched bracket");
                }

                #ifdef DEBUG_JIT
                for (std::size_t s : loop_stack) {
                    std::printf("%zu ", s);
                }
                std::printf("\n");
                #endif

                std::size_t open_idx = loop_stack.back();
                loop_stack.pop_back();

                std::size_t close_start_idx = content - jfn.content;

                std::size_t d = close_start_idx - open_idx; // distance
                std::int32_t fw_d = d; // forward
                std::int32_t bw_d = -d; // back

                std::uint8_t *patch_ptr = jfn.content + open_idx + templates::loop_start_patch.offset;
                memcpy(patch_ptr, &fw_d, 4);

                add_loop_end(content, bw_d);
                break;
            }
        }
    }

    add_epilogue(content);

    return content - jfn.content;
}
#endif

void dummy() {} // Some empty function

int main(int argc, char *argv[]) {
    if (argc < 2) {
        std::cout << "Too few arguments" << std::endl;
        return 1;
    }

    std::string path_str(argv[1]);
    std::filesystem::path src_path(path_str);
    std::ifstream file(src_path, std::ios::binary);

    if (!file.good()) {
        std::cout << "File not found" << std::endl;
        return 1;
    }

    std::vector<BFInstruction> program{};
    parse(file, program);

    #ifdef DEBUG_JIT
    std::cout << "=== struct offsets ===" << std::endl;
    std::cout << "memory: " << offsetof(BrainfuckState, memory) << std::endl;
    std::cout << "cursor: " << offsetof(BrainfuckState, cursor) << std::endl;
    std::cout << "==================================================" << std::endl;
    #endif

    BrainfuckState state;
    #if defined(THREADED) && !defined(DEBUG_JIT_FUNC)
    std::vector<FunctionCall> calls = to_call_list(program);
    state.run(calls);
    std::fflush(stdout);
    #else
    JitFunction jfn(64 * 1024 * 1024 * 5); // 1 MiB

    #ifdef DEBUG_JIT
    std::uint64_t len =
    #endif
    write_bf(jfn, program);

    jfn.end();

    #ifdef DEBUG_JIT
    std::ofstream f("dump.bin");
    if (!f.good()) throw std::runtime_error("Cannot open dump file");

    for (std::uint64_t i = 0; i < len; i++) {
        std::printf("0x%02hhX ", jfn[i]);
        if (i % 20 == 0) {
            std::printf("\n");
        }
        f << jfn[i];
    }
    f.close();
    std::printf("\n");

    std::printf("state=%p\n", &state);
    std::printf("rbx expected=%p\n", &state);
    #endif

    jfn.call(&state, reinterpret_cast<std::int64_t>(&putchar), reinterpret_cast<std::int64_t>(&getchar));
    #endif

    return 0;
}