#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cxxopts.hpp>

#include "blob.hpp"
#include "codegen_nasm.hpp"
#include "ir.hpp"
#include "jit_func.hpp"
#include "optimizer.hpp"
#include "parser.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

constexpr std::size_t jit_function_size = static_cast<std::size_t>(64 * 1024 * 1024 * 5); // 5 MiB

void on_infinite_loop(std::uint64_t cell_index) {
    std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m "
              << "\x1b[33m무한 루프가 감지되어 실행을 중단했습니다.\x1b[0m "
              << "(\x1b[36m셀 위치: " << cell_index << "\x1b[0m)\n";
    std::exit(1);
}

void print_const_string(const char* data, std::uint64_t len) {
    (void)std::fwrite(data, 1, len, stdout);
}

struct LoopSpan {
    std::size_t open_idx;
    std::size_t close_idx;
};

bool try_emit_cached_loop(
    std::uint8_t*& content,
    const std::vector<Instruction>& program,
    LoopSpan span,
    const std::vector<LinearLoop>& linear_loops
) {
    std::size_t open_idx = span.open_idx;
    std::size_t close_idx = span.close_idx;
    // Verify loop is pure-compute and every nested loop has net pointer delta 0.
    std::int32_t ptr = 0;
    std::vector<std::int32_t> loop_entry_ptr;
    std::map<std::int32_t, std::size_t> freq;
    std::map<std::int32_t, bool> dirty;

    auto bump_ptr = [&](std::int64_t delta) {
        std::int64_t mod = (static_cast<std::int64_t>(ptr) + delta) % static_cast<std::int64_t>(memory_size);
        if (mod < 0) mod += static_cast<std::int64_t>(memory_size);
        ptr = static_cast<std::int32_t>(mod);
    };

    auto touch = [&](std::int32_t off, bool is_write, std::size_t weight) {
        auto norm = static_cast<std::int32_t>(blob::normalize_offset(off));
        freq[norm] += weight;
        if (is_write) {
            dirty[norm] = true;
        }
    };

    loop_entry_ptr.push_back(0);
    touch(0, false, 1);

    for (std::size_t i = open_idx + 1; i < close_idx; ++i) {
        const auto& inst = program[i];
        std::size_t weight = 1U + (loop_entry_ptr.size() * 4U);
        switch (inst.op) {
            case OpCode::Move: {
                bump_ptr(inst.arg);
                break;
            }
            case OpCode::MoveBack: {
                bump_ptr(-static_cast<std::int64_t>(inst.arg));
                break;
            }
            case OpCode::Add:
            case OpCode::Set: {
                touch(ptr, true, weight);
                break;
            }
            case OpCode::LoopStart: {
                loop_entry_ptr.push_back(ptr);
                touch(ptr, false, weight);
                break;
            }
            case OpCode::LoopEnd: {
                if (loop_entry_ptr.empty() || ptr != loop_entry_ptr.back()) {
                    return false;
                }
                touch(ptr, false, weight);
                loop_entry_ptr.pop_back();
                break;
            }
            case OpCode::MoveCell: {
                touch(ptr, true, weight);
                touch(ptr + static_cast<std::int32_t>(inst.arg), true, weight);
                break;
            }
            case OpCode::LinearLoop: {
                touch(ptr, true, weight);
                for (const auto& [rel_off, factor] : linear_loops[inst.arg]) {
                    if (factor != 0) {
                        touch(ptr + rel_off, true, weight);
                    }
                }
                break;
            }
            case OpCode::Print:
            case OpCode::Input:
            case OpCode::ScanRight:
            case OpCode::ScanLeft:
            case OpCode::TrapInfLoop:
            case OpCode::PrintString: {
                return false;
            }
        }
    }

    if (loop_entry_ptr.size() != 1 || ptr != loop_entry_ptr.back() || freq.empty()) {
        return false;
    }

    // Select top up to 4 hottest offsets for r8b..r11b
    std::vector<std::pair<std::int32_t, std::size_t>> ranked(freq.begin(), freq.end());
    std::ranges::sort(ranked, [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    std::map<std::int32_t, std::uint8_t> reg_map;
    std::vector<std::pair<std::int32_t, std::uint8_t>> cached_list;
    std::size_t num_regs = std::min<std::size_t>(4, ranked.size());
    for (std::size_t r = 0; r < num_regs; ++r) {
        auto reg_id = static_cast<std::uint8_t>(r);
        reg_map[ranked[r].first] = reg_id;
        cached_list.emplace_back(ranked[r].first, reg_id);
    }

    // Outer loop entry check (skip loading/storing if loop doesn't execute)
    blob::emit_test_mem_at_offset(content, 0);
    std::uint8_t* outer_exit_patch = nullptr;
    blob::emit_jcc_rel32_placeholder(content, true, outer_exit_patch);

    // Load cached cells into r8b..r11b
    for (const auto& [off, reg_id] : cached_list) {
        blob::emit_load_reg(content, reg_id, static_cast<std::uint32_t>(off));
    }

    std::uint8_t* outer_body_start = content;
    ptr = 0;
    std::vector<std::pair<std::uint8_t*, std::uint8_t*>> inner_loops;

    for (std::size_t i = open_idx + 1; i < close_idx; ++i) {
        const auto& inst = program[i];
        auto cur_off = static_cast<std::int32_t>(blob::normalize_offset(ptr));
        switch (inst.op) {
            case OpCode::Move: {
                bump_ptr(inst.arg);
                break;
            }
            case OpCode::MoveBack: {
                bump_ptr(-static_cast<std::int64_t>(inst.arg));
                break;
            }
            case OpCode::Add: {
                auto val = static_cast<std::int8_t>(inst.arg);
                if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                    blob::emit_add_reg(content, it->second, val);
                } else {
                    std::uint32_t dummy_edx = 0;
                    bool has_edx = false;
                    blob::emit_add_at_offset(content, cur_off, val, dummy_edx, has_edx);
                }
                break;
            }
            case OpCode::Set: {
                auto val = static_cast<std::uint8_t>(inst.arg);
                if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                    blob::emit_set_reg(content, it->second, val);
                } else {
                    std::uint32_t dummy_edx = 0;
                    bool has_edx = false;
                    blob::emit_set_at_offset(content, cur_off, val, dummy_edx, has_edx);
                }
                break;
            }
            case OpCode::LoopStart: {
                if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                    blob::emit_test_reg(content, it->second);
                } else {
                    blob::emit_test_mem_at_offset(content, static_cast<std::uint32_t>(cur_off));
                }
                std::uint8_t* exit_patch = nullptr;
                blob::emit_jcc_rel32_placeholder(content, true, exit_patch);
                inner_loops.emplace_back(content, exit_patch);
                break;
            }
            case OpCode::LoopEnd: {
                auto [body_start, exit_patch] = inner_loops.back();
                inner_loops.pop_back();
                if (auto it = reg_map.find(cur_off); it != reg_map.end()) {
                    blob::emit_test_reg(content, it->second);
                } else {
                    blob::emit_test_mem_at_offset(content, static_cast<std::uint32_t>(cur_off));
                }
                std::uint8_t* back_patch = nullptr;
                blob::emit_jcc_rel32_placeholder(content, false, back_patch);
                auto back_rel = static_cast<std::int32_t>(body_start - content);
                std::memcpy(back_patch, &back_rel, 4);
                auto exit_rel = static_cast<std::int32_t>(content - (exit_patch + 4));
                std::memcpy(exit_patch, &exit_rel, 4);
                break;
            }
            case OpCode::MoveCell: {
                auto dst_off = static_cast<std::int32_t>(blob::normalize_offset(cur_off + static_cast<std::int32_t>(inst.arg)));
                if (auto src_it = reg_map.find(cur_off); src_it != reg_map.end()) {
                    blob::emit_mov_cl_from_reg(content, src_it->second);
                    blob::emit_set_reg(content, src_it->second, 0);
                } else {
                    if (cur_off == 0) {
                        blob::emit_bytes(content, { 0x42, 0x8A, 0x0C, 0x33, 0x42, 0xC6, 0x04, 0x33, 0x00 });
                    } else {
                        blob::emit_wrap_offset(content, static_cast<std::uint32_t>(cur_off));
                        blob::emit_bytes(content, { 0x8A, 0x0C, 0x13, 0xC6, 0x04, 0x13, 0x00 });
                    }
                }
                if (dst_off != cur_off) {
                    if (auto dst_it = reg_map.find(dst_off); dst_it != reg_map.end()) {
                        blob::emit_add_reg_scaled_cl(content, dst_it->second, 1);
                    } else {
                        blob::emit_add_mem_scaled_cl(content, static_cast<std::uint32_t>(dst_off), 1);
                    }
                }
                break;
            }
            case OpCode::LinearLoop: {
                if (auto src_it = reg_map.find(cur_off); src_it != reg_map.end()) {
                    blob::emit_mov_cl_from_reg(content, src_it->second);
                    blob::emit_set_reg(content, src_it->second, 0);
                } else {
                    // mov cl, [rbx+r14/rdx]; mov [rbx+r14/rdx], 0
                    if (cur_off == 0) {
                        blob::emit_bytes(content, { 0x42, 0x8A, 0x0C, 0x33, 0x42, 0xC6, 0x04, 0x33, 0x00 });
                    } else {
                        blob::emit_wrap_offset(content, static_cast<std::uint32_t>(cur_off));
                        blob::emit_bytes(content, { 0x8A, 0x0C, 0x13, 0xC6, 0x04, 0x13, 0x00 });
                    }
                }
                for (const auto& [rel_off, factor] : linear_loops[inst.arg]) {
                    if (rel_off == 0 || factor == 0) continue;
                    auto dst_off = static_cast<std::int32_t>(blob::normalize_offset(cur_off + rel_off));
                    if (dst_off == cur_off) continue;
                    if (auto dst_it = reg_map.find(dst_off); dst_it != reg_map.end()) {
                        blob::emit_add_reg_scaled_cl(content, dst_it->second, factor);
                    } else {
                        blob::emit_add_mem_scaled_cl(content, static_cast<std::uint32_t>(dst_off), factor);
                    }
                }
                break;
            }
            default: {
                return false;
            }
        }
    }

    // Outer loop back-edge check
    if (auto it = reg_map.find(0); it != reg_map.end()) {
        blob::emit_test_reg(content, it->second);
    } else {
        blob::emit_test_mem_at_offset(content, 0);
    }
    std::uint8_t* outer_back_patch = nullptr;
    blob::emit_jcc_rel32_placeholder(content, false, outer_back_patch);
    auto outer_back_rel = static_cast<std::int32_t>(outer_body_start - content);
    std::memcpy(outer_back_patch, &outer_back_rel, 4);

    // Store dirty cached cells back to memory
    for (const auto& [off, reg_id] : cached_list) {
        if (dirty[off]) {
            blob::emit_store_reg(content, reg_id, static_cast<std::uint32_t>(off));
        }
    }

    auto outer_exit_rel = static_cast<std::int32_t>(content - (outer_exit_patch + 4));
    std::memcpy(outer_exit_patch, &outer_exit_rel, 4);

    return true;
}

std::uint64_t write_bf(
    JitFunction& jfn,
    std::vector<Instruction>& program,
    const std::vector<LinearLoop>& linear_loops,
    const std::vector<std::string>& const_strings,
    bool no_output = false
) {
    std::uint8_t* content = jfn.content;
    std::vector<std::size_t> loop_stack;
    bool use_avx2 = blob::cpu_supports_avx2();

    // Precompute matching brackets for hot-loop register caching
    std::vector<std::size_t> match_bracket(program.size(), 0);
    {
        std::vector<std::size_t> bstack;
        for (std::size_t i = 0; i < program.size(); ++i) {
            if (program[i].op == OpCode::LoopStart) {
                bstack.push_back(i);
            } else if (program[i].op == OpCode::LoopEnd && !bstack.empty()) {
                std::size_t open = bstack.back();
                bstack.pop_back();
                match_bracket[open] = i;
                match_bracket[i] = open;
            }
        }
    }

    blob::add_prologue(content);
    blob::add_move_args(content);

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

    for (std::size_t idx = 0; idx < program.size(); ++idx) {
        const auto& inst = program[idx];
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
                std::size_t close_idx = match_bracket[idx];
                if (close_idx > idx && try_emit_cached_loop(content, program, { .open_idx = idx, .close_idx = close_idx }, linear_loops)) {
                    idx = close_idx;
                    break;
                }
                loop_stack.push_back(content - jfn.content);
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
                    throw std::runtime_error("대괄호 사이의 거리가 너무 멉니다.");
                }

                auto distance = static_cast<std::int32_t>(raw_distance);
                std::int32_t fw_d = distance;
                std::int32_t bw_d = -distance;

                std::uint8_t* patch_ptr = jfn.content + open_idx + blob::templates::loop_start_patch.offset;
                std::memcpy(patch_ptr, &fw_d, 4);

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
                blob::emit_scan_right_imm8(content, static_cast<std::uint8_t>(inst.arg), use_avx2);
                break;
            }
            case OpCode::ScanLeft: {
                flush_pending();
                blob::emit_scan_left_imm8(content, static_cast<std::uint8_t>(inst.arg), use_avx2);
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
                    blob::emit_print_string(
                        content,
                        reinterpret_cast<std::uint64_t>(&print_const_string),
                        reinterpret_cast<std::uint64_t>(str.data()),
                        static_cast<std::uint64_t>(str.size())
                    );
                }
                break;
            }
        }
    }

    flush_pending();
    blob::add_epilogue(content);

    return content - jfn.content;
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    cxxopts::Options options("fastbf", "Simple JIT Interpreter for Brainfuck");
    options.add_options()
        ("h,help", "Show help")
        ("f,file", "Brainfuck program file to run", cxxopts::value<std::string>())
        ("q,no-output", "No output (ignores '.' (print), but does not ignore ',' (input))")
        ("c,compile", "Compile program to an executable (AOT mode)")
        ("o,output", "Output path for -c (default: a.exe on Windows, a on Linux)", cxxopts::value<std::string>())
        ("emit-asm", "Write generated NASM assembly to the specified file without assembling/linking", cxxopts::value<std::string>())
        ("k,keep-tmp", "Keep temporary files (.temp.s, .temp.o)")
        ("trap-inf", "Detect guaranteed infinite loops and abort with a message at runtime")
        ("avx2", "Use AVX2 32-byte scan loops in AOT (-c / --emit-asm) output (requires AVX2 CPU)");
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

    bool do_compile = parsed_args["compile"].as<bool>();
    std::string compile_output_name = parsed_args["output"].as_optional<std::string>().value_or(
        current_os == OSType::WindowsNT ? "a.exe" : "a"
    );
    std::optional<std::string> emit_asm_path = parsed_args["emit-asm"].as_optional<std::string>();
    bool keep_tmp = parsed_args["keep-tmp"].as<bool>();
    bool no_output = parsed_args["no-output"].as<bool>();
    bool trap_inf = parsed_args["trap-inf"].as<bool>();
    bool aot_avx2 = parsed_args["avx2"].as<bool>();

    std::filesystem::path src_path(parsed_args["file"].as<std::string>());
    std::ifstream file(src_path, std::ios::binary);
    if (!file.good()) {
        std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m 파일을 찾을 수 없습니다: " << src_path.string() << '\n';
        return 1;
    }

    std::vector<Instruction> program{};
    std::vector<LinearLoop> linear_loops{};
    std::vector<std::string> const_strings{};
    try {
        parse(file, program, linear_loops, trap_inf);
        optimize(program, linear_loops);
        partial_eval(program, linear_loops, no_output);
        batch_const_outputs(program, const_strings, no_output);
    } catch (const std::runtime_error& e) {
        std::cerr << "\x1b[1;31m[fastbf] 파싱 에러:\x1b[0m " << e.what() << '\n';
        return 1;
    }

    if (emit_asm_path.has_value()) {
        std::ofstream out(*emit_asm_path);
        if (!out.good()) {
            std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m 출력 파일(" << *emit_asm_path << ")을 생성할 수 없습니다.\n";
            return 1;
        }
        try {
            emit_nasm(out, program, linear_loops, const_strings, no_output, aot_avx2);
        } catch (const std::runtime_error& e) {
            std::cerr << "\x1b[1;31m[fastbf] 코드 생성 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }
        return 0;
    }

    if (do_compile) {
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
            emit_nasm(out, program, linear_loops, const_strings, no_output, aot_avx2);
        } catch (const std::runtime_error& e) {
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

        std::string quoted_out = "\"" + compile_output_name + "\"";
        std::string clang_cmd = (current_os == OSType::WindowsNT)
            ? ("clang .temp.o -target x86_64-w64-windows-gnu -o " + quoted_out + " -lucrt")
            : ("clang .temp.o -target x86_64-unknown-linux-gnu -no-pie -o " + quoted_out + " -lc");
        if (std::system(clang_cmd.c_str()) != 0) {
            std::cerr << "\x1b[1;31m[fastbf] 오류:\x1b[0m clang 링크에 실패했습니다.\n";
            cleanup_tmp();
            return 1;
        }

        cleanup_tmp();
    } else {
        JitFunction jfn(jit_function_size);
        try {
            (void)write_bf(jfn, program, linear_loops, const_strings, no_output);
        } catch (const std::runtime_error& e) {
            std::cerr << "\x1b[1;31m[fastbf] 코드 생성 에러:\x1b[0m " << e.what() << '\n';
            return 1;
        }
        jfn.end();

        BrainfuckState state;
        auto putchar_addr = reinterpret_cast<std::int64_t>(&putchar); // NOLINT
        jfn.call(&state, putchar_addr, reinterpret_cast<std::int64_t>(&getchar)); // NOLINT
    }

    return 0;
}
