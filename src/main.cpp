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

    for (const auto& inst : program) {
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
    cxxopts::Options options("fastbf", "Simple JIT Interpreter for Brainfuck");
    options.add_options()
        ("h,help", "Show help")
        ("f,file", "Brainfuck program file to run", cxxopts::value<std::string>())
        ("q,no-output", "No output (ignores '.' (print), but does not ignore ',' (input))")
        ("c,compile", "Compiles program and saves executable at specified path.", cxxopts::value<std::string>())
        ("k,keep-tmp", "Keep temporary files")
        ("trap-inf", "Detect guaranteed infinite loops and abort with a message at runtime");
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
    bool no_output = parsed_args["no-output"].as<bool>();
    bool trap_inf = parsed_args["trap-inf"].as<bool>();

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

        try {
            emit_nasm(out, program, linear_loops, const_strings, no_output);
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
