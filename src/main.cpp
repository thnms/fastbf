#include <cstddef>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>

#include <iostream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <fstream>
#include <filesystem>
#include <array>
#include <cxxopts.hpp>
#include "jit_func.hpp"
#include "blob.hpp"

constexpr std::size_t jit_function_size = static_cast<const std::size_t>(64 * 1024 * 1024 * 5); // 5 MiB
constexpr std::size_t memory_size = 30000;

struct BrainfuckState {
    std::array<std::uint8_t, memory_size> memory{};
};

struct BFInstruction {
    char opchar;
    /*
    Custom opchars:
    r: reset (현재 cell을 0으로 만듦)
    */
    std::uint32_t length_or_distance = 0;
};

bool isBFChar(char chr) {
    return (chr == '>' || chr == '<' || chr == '+' || chr == '-' ||
        chr == '[' || chr == ']' || chr == '.' || chr == ',' ||
        chr == '?');
}

void parse(std::istream& file, std::vector<BFInstruction> &program) {
    // TODO: thnms - Remove patterns like >< and -+

    char charBuffer;
    char tmp;
    while (file.get(charBuffer)) {
        if (!isBFChar(charBuffer)) { continue; }

        BFInstruction inst;
        inst.opchar = charBuffer;
        inst.length_or_distance = 1;
        
        switch (charBuffer) {
            case '.':
            case ',':
            case '?': {
                program.push_back(inst);
                break;
            }

            case '[': {
                std::streampos pos = file.tellg();
                if (file.get(tmp) && tmp == '-' && file.get(tmp) && tmp == '+' && file.get(tmp) && tmp == ']') {
                    inst.opchar = 'r';
                } else {
                    file.clear();
                    file.seekg(pos);
                }
                program.push_back(inst);
                break;
            }
            case ']': {
                program.push_back(inst);
                break;
            }

            case '>':
            case '<':
            case '+':
            case '-': {
                inst.length_or_distance = 1;
                bool found = false;
                while (file.get(tmp)) {
                if (!isBFChar(tmp)) { continue; }
                if (tmp != charBuffer) {
                    file.seekg(-1, std::ios::cur);
                    found = true;
                    break;
                }
                inst.length_or_distance++;
                }
                if (!found) { file.seekg(-1, std::ios::cur); }

                program.push_back(inst);
                break;
            }
            default: {
                continue;
            }
        }
    }
}

std::uint64_t write_bf(JitFunction& jfn, std::vector<BFInstruction>& program, bool no_pro_epillogue = false, bool no_output = false) {
    uint8_t* content = jfn.content;
    std::vector<std::size_t> loop_stack;

    if (!no_pro_epillogue) {
        blob::add_prologue(content);
        blob::add_move_args(content);
    }

    for (auto& inst : program) {
        switch (inst.opchar) { // NOLINT(bugprone-switch-missing-default-case)
            case '+':
            case '-': {
                std::int8_t amount;
                if (inst.opchar == '+') {
                    amount = static_cast<std::int8_t>(inst.length_or_distance);
                } else {
                    amount = static_cast<std::int8_t>(-inst.length_or_distance);
                }
                blob::add_add(content, amount);
                break;
            }

            case '>': {
                blob::add_move(content, inst.length_or_distance);
                break;
            }

            case '<': {
                blob::add_move_back(content, inst.length_or_distance);
                break;
            }

            case '.': {
                if (!no_output) {
                    blob::add_print(content);
                }
                break;
            }

            case ',': {
                blob::add_input(content);
                break;
            }

            case '[': {
                loop_stack.push_back(content - jfn.content);
                // 임시 값
                blob::add_loop_start(content, 0);
                break;
            }

            case ']': {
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

            case 'r': {
                blob::add_reset_cell(content);
                break;
            }
        }
    }

    if (!no_pro_epillogue) { blob::add_epilogue(content); }

    return content - jfn.content;
}

enum class OSType : std::uint8_t {
    Unknown,
    WindowsNT,
    Unix // including Unix like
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

constexpr std::uint8_t aot_prologue[] = { // NOLINT(modernize-avoid-c-arrays)
    #embed "../aot_asm/aot_prologue.asm"
};

constexpr std::uint8_t aot_epilogue[] = { // NOLINT(modernize-avoid-c-arrays)
    #embed "../aot_asm/aot_epilogue.asm"
};

int main(int argc, char *argv[]) {
    cxxopts::Options options("fastbf", "Simple JIT Interpreter for Brainfuck");
    options.add_options()
        ("f,file", "Brainfuck program file to run", cxxopts::value<std::string>())
        ("q,no-output", "No output (ignores '.' (print), but does not ignore ',' (input))")
        ("c,compile", "Compiles program and saves executable at specified path.",
            cxxopts::value<std::string>()
                ->implicit_value(current_os == OSType::Unix ? "a" : "a.exe")
        )
        ("k,keep-tmp", "Keep temporary files");
    options.parse_positional({ "file" });

    auto parsed_args = options.parse(argc, argv);

    std::optional<std::string> compile_output_name = parsed_args["compile"].as_optional<std::string>();

    std::filesystem::path src_path(parsed_args["file"].as<std::string>());
    std::ifstream file(src_path, std::ios::binary);

    if (!file.good()) {
        std::cout << "File not found" << "\n";
        return 1;
    }
    JitFunction jfn(jit_function_size); // 5 MiB
    std::size_t len;
    {
        std::vector<BFInstruction> program{};
        try {
            parse(file, program);
            len = write_bf(jfn, program, compile_output_name.has_value(), parsed_args["no-output"].as<bool>());
        } catch (std::runtime_error &e) {
            std::cout << "파싱 에러: " << e.what() << std::endl;
            return 1;
        }
    }
    jfn.end();

    if (compile_output_name.has_value()) {
        std::ofstream out(".temp.s"); // TODO: thnms - do something when file exists

        out << aot_prologue;
        std::uint8_t *content_end = jfn.content + len;
        for (std::uint8_t *ptr = jfn.content; ptr < content_end; ptr++) {
            out << static_cast<int>(*ptr);
            if (ptr != content_end-1) { out << ", "; }
        }
        out << '\n' << aot_epilogue;
        out.close();

        // TODO: thnms - Error handling for std::system (if std::system return value is not 0)
        // TODO: thnms - Remove std::system (Uses system shell so it can break on some platforms)
        std::system(("nasm -f " + std::string(current_os == OSType::WindowsNT ? "win64" : "elf64") + " .temp.s -o .temp.o").c_str());
        if constexpr (current_os == OSType::WindowsNT) {
            std::system(("clang .temp.o -target x86_64-w64-windows-gnu -o " + *compile_output_name + " -lucrt").c_str());
        } else {
            std::system(("clang .temp.o -target x86_64-unknown-linux-gnu -o " + *compile_output_name + " -lc").c_str());
        }
        if (!parsed_args["keep-tmp"].as<bool>()) {
            std::filesystem::remove(".temp.s");
            std::filesystem::remove(".temp.o");
        }
    } else {
        BrainfuckState state;
        std::int64_t putchar_addr;
        putchar_addr = reinterpret_cast<std::int64_t>(&putchar);
        jfn.call(&state, putchar_addr, reinterpret_cast<std::int64_t>(&getchar)); // NOLINT
    }

    return 0;
}
