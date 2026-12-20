#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace blob {
#if !defined(__x86_64__) && !defined(_M_X64)
    static_assert(false, "fastbf JIT currently supports x86-64 architectures only.");
#endif

#if defined(_WIN32) || defined(_WIN64)
    constexpr bool is_windows_abi = true;
#else
    constexpr bool is_windows_abi = false;
#endif

    constexpr std::size_t tape_size = 65536;
    constexpr bool tape_is_u16 = (tape_size == 65536);

    template <typename T>
    concept Patchable = std::is_trivially_copyable_v<T>;

    template<Patchable T>
    struct Patch {
        using value_type = T;
        std::size_t offset;
    };

    template <std::size_t N, typename... Ps>
    struct PatchableCode {
        static constexpr std::size_t code_size = N;
        const std::uint8_t (&code)[N];
        const std::tuple<Patch<Ps>...> patches = {};
    };

    namespace blobs {
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif
        constexpr std::uint8_t add[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/add.bin"
        };

        constexpr std::uint8_t move[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/move.bin"
        };

        constexpr std::uint8_t move_back[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/move_back.bin"
        };

        constexpr std::uint8_t print[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/print.bin"
        };

        constexpr std::uint8_t input[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/input.bin"
        };

        constexpr std::uint8_t loop_start[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/loop_start.bin"
        };

        constexpr std::uint8_t loop_end[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/loop_end.bin"
        };

        constexpr std::uint8_t move_args[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/movargs.bin"
        };

        constexpr std::uint8_t printchr[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/printchr.bin"
        };

        constexpr std::uint8_t prologue[] = { // NOLINT(modernize-avoid-c-arrays)
            0x53,                               // push rbx
            0x41, 0x54,                     // push r12
            0x41, 0x55,                     // push r13
            0x41, 0x56,                     // push r14
            0x48, 0x83, 0xEC, 0x28,// sub rsp, 0x28
            0x45, 0x31, 0xF6         // xor r14d, r14d (mov r14, 0)
        };

        constexpr std::uint8_t epilogue[] = { // NOLINT(modernize-avoid-c-arrays)
            0x48, 0x83, 0xC4, 0x28, // add rsp, 0x28
            0x41, 0x5E,                     // pop r14
            0x41, 0x5D,                     // pop r13
            0x41, 0x5C,                     // pop r12
            0x5B,                              // pop rbx
            0xC3                               // ret
        };

        constexpr std::uint8_t set_cell[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/set_cell.bin"
        };

        constexpr std::uint8_t move_cell[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/move_cell.bin"
        };

        constexpr std::uint8_t move_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/move_imm8.bin"
        };

        constexpr std::uint8_t move_back_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            #embed "../blobs/move_back_imm8.bin"
        };
#ifdef __clang__
#pragma clang diagnostic pop
#endif

        constexpr std::uint8_t inc_cur[] = { 0x42, 0xFE, 0x04, 0x33 }; // NOLINT(modernize-avoid-c-arrays) inc byte [rbx+r14]
        constexpr std::uint8_t dec_cur[] = { 0x42, 0xFE, 0x0C, 0x33 }; // NOLINT(modernize-avoid-c-arrays) dec byte [rbx+r14]
        constexpr std::uint8_t inc_off[] = { 0xFE, 0x04, 0x13 };       // NOLINT(modernize-avoid-c-arrays) inc byte [rbx+rdx]
        constexpr std::uint8_t dec_off[] = { 0xFE, 0x0C, 0x13 };       // NOLINT(modernize-avoid-c-arrays) dec byte [rbx+rdx]
        constexpr std::uint8_t add_off[] = { 0x80, 0x04, 0x13, 0x00 }; // NOLINT(modernize-avoid-c-arrays) add byte [rbx+rdx], imm8
        constexpr std::uint8_t set_off[] = { 0xC6, 0x04, 0x13, 0x00 }; // NOLINT(modernize-avoid-c-arrays) mov byte [rbx+rdx], imm8

        // AVX2 32-byte scan right/left ([>]/[<]) for 65536-byte tape (runtime CPUID gated)
        constexpr std::uint8_t scan_right_avx2[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x44, 0xC5, 0xFD, 0xEF, 0xC0, 0x41, 0x81, 0xFE, 0xE0, 0xFF,
            0x00, 0x00, 0x77, 0x23, 0xC4, 0xA1, 0x7E, 0x6F, 0x0C, 0x33, 0xC5, 0xF5, 0x74, 0xC8, 0xC5, 0xFD,
            0xD7, 0xC1, 0x85, 0xC0, 0x75, 0x06, 0x41, 0x83, 0xC6, 0x20, 0xEB, 0xDF, 0x0F, 0xBC, 0xC0, 0x41,
            0x01, 0xC6, 0xC5, 0xF8, 0x77, 0xEB, 0x14, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0A, 0x41, 0x83,
            0xC6, 0x01, 0x45, 0x0F, 0xB7, 0xF6, 0xEB, 0xC3, 0xC5, 0xF8, 0x77,
        };
        constexpr std::uint8_t scan_left_avx2[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x48, 0xC5, 0xFD, 0xEF, 0xC0, 0x41, 0x83, 0xFE, 0x1F, 0x72,
            0x2A, 0xC4, 0xA1, 0x7E, 0x6F, 0x4C, 0x33, 0xE1, 0xC5, 0xF5, 0x74, 0xC8, 0xC5, 0xFD, 0xD7, 0xC1,
            0x85, 0xC0, 0x75, 0x0A, 0x41, 0x83, 0xEE, 0x20, 0x45, 0x0F, 0xB7, 0xF6, 0xEB, 0xDD, 0x0F, 0xBD,
            0xC0, 0x45, 0x8D, 0x74, 0x06, 0xE1, 0xC5, 0xF8, 0x77, 0xEB, 0x14, 0x42, 0x80, 0x3C, 0x33, 0x00,
            0x74, 0x0A, 0x41, 0x83, 0xEE, 0x01, 0x45, 0x0F, 0xB7, 0xF6, 0xEB, 0xBF, 0xC5, 0xF8, 0x77,
        };

        // 4x unrolled strided scan right/left (step in 2..31, 65536-byte tape)
        constexpr std::uint8_t scan_right_strided4x[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x4F, 0x41, 0x81, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x77, 0x37,
            0x42, 0x80, 0x7C, 0x33, 0x00, 0x00, 0x74, 0x1D, 0x42, 0x80, 0x7C, 0x33, 0x00, 0x00, 0x74, 0x1B,
            0x42, 0x80, 0x7C, 0x33, 0x00, 0x00, 0x74, 0x19, 0x41, 0x83, 0xC6, 0x00, 0x42, 0x80, 0x3C, 0x33,
            0x00, 0x75, 0xD4, 0xEB, 0x21, 0x41, 0x83, 0xC6, 0x00, 0xEB, 0x1B, 0x41, 0x83, 0xC6, 0x00, 0xEB,
            0x15, 0x41, 0x83, 0xC6, 0x00, 0xEB, 0x0F, 0x41, 0x83, 0xC6, 0x00, 0x45, 0x0F, 0xB7, 0xF6, 0x42,
            0x80, 0x3C, 0x33, 0x00, 0x75, 0xB1,
        };
        constexpr std::uint8_t scan_left_strided4x[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x50, 0x41, 0x83, 0xFE, 0x00, 0x72, 0x3B, 0x42, 0x80, 0x7C,
            0x33, 0x00, 0x00, 0x74, 0x21, 0x42, 0x80, 0x7C, 0x33, 0x00, 0x00, 0x74, 0x1F, 0x42, 0x80, 0x7C,
            0x33, 0x00, 0x00, 0x74, 0x1D, 0x41, 0x83, 0xEE, 0x00, 0x45, 0x0F, 0xB7, 0xF6, 0x42, 0x80, 0x3C,
            0x33, 0x00, 0x75, 0xD3, 0xEB, 0x21, 0x41, 0x83, 0xEE, 0x00, 0xEB, 0x1B, 0x41, 0x83, 0xEE, 0x00,
            0xEB, 0x15, 0x41, 0x83, 0xEE, 0x00, 0xEB, 0x0F, 0x41, 0x83, 0xEE, 0x00, 0x45, 0x0F, 0xB7, 0xF6,
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x75, 0xB0,
        };

        // SSE2 16-byte scan right/left ([>]/[<]) for 65536-byte tape
        constexpr std::uint8_t scan_right_sse2[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x3E, 0x66, 0x0F, 0xEF, 0xC0, 0x41, 0x81, 0xFE, 0xF0, 0xFF,
            0x00, 0x00, 0x77, 0x20, 0xF3, 0x42, 0x0F, 0x6F, 0x0C, 0x33, 0x66, 0x0F, 0x74, 0xC8, 0x66, 0x0F,
            0xD7, 0xC1, 0x85, 0xC0, 0x75, 0x06, 0x41, 0x83, 0xC6, 0x10, 0xEB, 0xDF, 0x0F, 0xBC, 0xC0, 0x41,
            0x01, 0xC6, 0xEB, 0x11, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0A, 0x41, 0x83, 0xC6, 0x01, 0x45,
            0x0F, 0xB7, 0xF6, 0xEB, 0xC6,
        };
        constexpr std::uint8_t scan_left_sse2[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x42, 0x66, 0x0F, 0xEF, 0xC0, 0x41, 0x83, 0xFE, 0x0F, 0x72,
            0x27, 0xF3, 0x42, 0x0F, 0x6F, 0x4C, 0x33, 0xF1, 0x66, 0x0F, 0x74, 0xC8, 0x66, 0x0F, 0xD7, 0xC1,
            0x85, 0xC0, 0x75, 0x0A, 0x41, 0x83, 0xEE, 0x10, 0x45, 0x0F, 0xB7, 0xF6, 0xEB, 0xDD, 0x0F, 0xBD,
            0xC0, 0x45, 0x8D, 0x74, 0x06, 0xF1, 0xEB, 0x11, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0A, 0x41,
            0x83, 0xEE, 0x01, 0x45, 0x0F, 0xB7, 0xF6, 0xEB, 0xC2,
        };

        // Scalar scan right/left (imm8 step at offset 0x0A)
        constexpr std::uint8_t scan_right_u16_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0F, 0x41, 0x83, 0xC6, 0x00,
            0x45, 0x0F, 0xB7, 0xF6, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x75, 0xF1,
        };
        constexpr std::uint8_t scan_left_u16_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0F, 0x41, 0x83, 0xEE, 0x00,
            0x45, 0x0F, 0xB7, 0xF6, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x75, 0xF1,
        };
        constexpr std::uint8_t scan_right_30k_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x1D, 0x41, 0x83, 0xC6, 0x00,
            0x41, 0x8D, 0x96, 0xD0, 0x8A, 0xFF, 0xFF, 0x41, 0x81, 0xFE, 0x30, 0x75, 0x00, 0x00,
            0x44, 0x0F, 0x43, 0xF2, 0x42, 0x80, 0x3C, 0x33, 0x00, 0x75, 0xE3,
        };
        constexpr std::uint8_t scan_left_30k_imm8[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x16, 0x41, 0x83, 0xEE, 0x00,
            0x41, 0x8D, 0x96, 0x30, 0x75, 0x00, 0x00, 0x44, 0x0F, 0x42, 0xF2,
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x75, 0xEA,
        };

        // Infinite loop trap (handler imm64 at offset 0x0C)
        constexpr std::uint8_t trap_inf_win64[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x17, 0x4C, 0x89, 0xF1,
            0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0x83, 0xEC, 0x20, 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x20,
        };
        constexpr std::uint8_t trap_inf_sysv[] = { // NOLINT(modernize-avoid-c-arrays)
            0x42, 0x80, 0x3C, 0x33, 0x00, 0x74, 0x0F, 0x4C, 0x89, 0xF7,
            0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,
            0xFF, 0xD0,
        };

        // Print constant string (data imm64 at 0x02, len imm64 at 0x0C, handler imm64 at 0x16)
        constexpr std::uint8_t print_str_win64[] = { // NOLINT(modernize-avoid-c-arrays)
            0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0xBA, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0x83, 0xEC, 0x20, 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x20,
        };
        constexpr std::uint8_t print_str_sysv[] = { // NOLINT(modernize-avoid-c-arrays)
            0x48, 0xBF, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0xBE, 0, 0, 0, 0, 0, 0, 0, 0,
            0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,
            0xFF, 0xD0,
        };
    }; // namespace blobs

    namespace templates {
        constexpr PatchableCode<sizeof(blobs::move_args)> move_args = {
            .code = blobs::move_args,
            .patches = {},
        };

        constexpr Patch<std::int8_t> add_patch = { .offset = 0x04 };
        constexpr PatchableCode<sizeof(blobs::add), std::int8_t> add = {
            .code = blobs::add,
            .patches = { add_patch },
        };

        constexpr Patch<std::uint32_t> move_patch = { .offset = 0x03 };
        constexpr PatchableCode<sizeof(blobs::move), std::uint32_t> move = {
            .code = blobs::move,
            .patches = { move_patch },
        };

        constexpr Patch<std::uint32_t> move_back_patch = { .offset = 0x03 };
        constexpr PatchableCode<sizeof(blobs::move_back), std::uint32_t> move_back = {
            .code = blobs::move_back,
            .patches = { move_back_patch },
        };

        constexpr PatchableCode<sizeof(blobs::print)> print = {
            .code = blobs::print,
            .patches = {},
        };

        constexpr PatchableCode<sizeof(blobs::input)> input = {
            .code = blobs::input,
            .patches = {},
        };

        constexpr Patch<std::int32_t> loop_start_patch = { .offset = 0x07 };
        constexpr PatchableCode<sizeof(blobs::loop_start), std::int32_t> loop_start = {
            .code = blobs::loop_start,
            .patches = { loop_start_patch },
        };

        constexpr Patch<std::int32_t> loop_end_patch = { .offset = 0x07 };
        constexpr PatchableCode<sizeof(blobs::loop_end), std::int32_t> loop_end = {
            .code = blobs::loop_end,
            .patches = { loop_end_patch },
        };


        constexpr Patch<std::int32_t> printchr_patch = { .offset = 0x01 };
        constexpr PatchableCode<sizeof(blobs::printchr), std::int32_t> printchr = {
            .code = blobs::printchr,
            .patches = { printchr_patch }
        };

        constexpr PatchableCode<sizeof(blobs::prologue)> prologue = {
            .code = blobs::prologue,
            .patches = {}
        };

        constexpr PatchableCode<sizeof(blobs::epilogue)> epilogue = {
            .code = blobs::epilogue,
            .patches = {}
        };

        constexpr Patch<std::uint8_t> set_cell_patch = { .offset = 0x04 };
        constexpr PatchableCode<sizeof(blobs::set_cell), std::uint8_t> set_cell = {
            .code = blobs::set_cell,
            .patches  = { set_cell_patch }
        };

        constexpr Patch<std::uint32_t> move_cell_patch = { .offset = 0x0C };
        constexpr PatchableCode<sizeof(blobs::move_cell), std::uint32_t> move_cell = {
            .code = blobs::move_cell,
            .patches  = { move_cell_patch }
        };

        constexpr Patch<std::uint8_t> move_imm8_patch = { .offset = 0x03 };
        constexpr PatchableCode<sizeof(blobs::move_imm8), std::uint8_t> move_imm8 = {
            .code = blobs::move_imm8,
            .patches = { move_imm8_patch },
        };

        constexpr Patch<std::uint8_t> move_back_imm8_patch = { .offset = 0x03 };
        constexpr PatchableCode<sizeof(blobs::move_back_imm8), std::uint8_t> move_back_imm8 = {
            .code = blobs::move_back_imm8,
            .patches = { move_back_imm8_patch },
        };

        constexpr PatchableCode<sizeof(blobs::inc_cur)> inc_cur = { .code = blobs::inc_cur, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::dec_cur)> dec_cur = { .code = blobs::dec_cur, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::inc_off)> inc_off = { .code = blobs::inc_off, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::dec_off)> dec_off = { .code = blobs::dec_off, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::add_off), std::uint8_t> add_off = {
            .code = blobs::add_off, .patches = { Patch<std::uint8_t>{ .offset = 0x03 } }
        };
        constexpr PatchableCode<sizeof(blobs::set_off), std::uint8_t> set_off = {
            .code = blobs::set_off, .patches = { Patch<std::uint8_t>{ .offset = 0x03 } }
        };

        constexpr PatchableCode<sizeof(blobs::scan_right_avx2)> scan_right_avx2 = { .code = blobs::scan_right_avx2, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::scan_left_avx2)> scan_left_avx2 = { .code = blobs::scan_left_avx2, .patches = {} };

        constexpr PatchableCode<
            sizeof(blobs::scan_right_strided4x),
            std::uint32_t, std::uint8_t, std::uint8_t, std::uint8_t, std::uint8_t,
            std::uint8_t, std::uint8_t, std::uint8_t, std::uint8_t> scan_right_strided4x = {
            .code = blobs::scan_right_strided4x,
            .patches = {
                Patch<std::uint32_t>{ .offset = 0x0A },
                Patch<std::uint8_t>{ .offset = 0x14 },
                Patch<std::uint8_t>{ .offset = 0x1C },
                Patch<std::uint8_t>{ .offset = 0x24 },
                Patch<std::uint8_t>{ .offset = 0x2B },
                Patch<std::uint8_t>{ .offset = 0x38 },
                Patch<std::uint8_t>{ .offset = 0x3E },
                Patch<std::uint8_t>{ .offset = 0x44 },
                Patch<std::uint8_t>{ .offset = 0x4A },
            },
        };
        constexpr PatchableCode<
            sizeof(blobs::scan_left_strided4x),
            std::uint8_t, std::int8_t, std::int8_t, std::int8_t, std::uint8_t,
            std::uint8_t, std::uint8_t, std::uint8_t, std::uint8_t> scan_left_strided4x = {
            .code = blobs::scan_left_strided4x,
            .patches = {
                Patch<std::uint8_t>{ .offset = 0x0A },
                Patch<std::int8_t>{ .offset = 0x11 },
                Patch<std::int8_t>{ .offset = 0x19 },
                Patch<std::int8_t>{ .offset = 0x21 },
                Patch<std::uint8_t>{ .offset = 0x28 },
                Patch<std::uint8_t>{ .offset = 0x39 },
                Patch<std::uint8_t>{ .offset = 0x3F },
                Patch<std::uint8_t>{ .offset = 0x45 },
                Patch<std::uint8_t>{ .offset = 0x4B },
            },
        };

        constexpr PatchableCode<sizeof(blobs::scan_right_sse2)> scan_right_sse2 = { .code = blobs::scan_right_sse2, .patches = {} };
        constexpr PatchableCode<sizeof(blobs::scan_left_sse2)> scan_left_sse2 = { .code = blobs::scan_left_sse2, .patches = {} };

        constexpr PatchableCode<sizeof(blobs::scan_right_u16_imm8), std::uint8_t> scan_right_u16_imm8 = {
            .code = blobs::scan_right_u16_imm8, .patches = { Patch<std::uint8_t>{ .offset = 0x0A } }
        };
        constexpr PatchableCode<sizeof(blobs::scan_left_u16_imm8), std::uint8_t> scan_left_u16_imm8 = {
            .code = blobs::scan_left_u16_imm8, .patches = { Patch<std::uint8_t>{ .offset = 0x0A } }
        };
        constexpr PatchableCode<sizeof(blobs::scan_right_30k_imm8), std::uint8_t> scan_right_30k_imm8 = {
            .code = blobs::scan_right_30k_imm8, .patches = { Patch<std::uint8_t>{ .offset = 0x0A } }
        };
        constexpr PatchableCode<sizeof(blobs::scan_left_30k_imm8), std::uint8_t> scan_left_30k_imm8 = {
            .code = blobs::scan_left_30k_imm8, .patches = { Patch<std::uint8_t>{ .offset = 0x0A } }
        };

        constexpr PatchableCode<sizeof(blobs::trap_inf_win64), std::uint64_t> trap_inf_win64 = {
            .code = blobs::trap_inf_win64, .patches = { Patch<std::uint64_t>{ .offset = 0x0C } }
        };
        constexpr PatchableCode<sizeof(blobs::trap_inf_sysv), std::uint64_t> trap_inf_sysv = {
            .code = blobs::trap_inf_sysv, .patches = { Patch<std::uint64_t>{ .offset = 0x0C } }
        };

        constexpr PatchableCode<sizeof(blobs::print_str_win64), std::uint64_t, std::uint64_t, std::uint64_t> print_str_win64 = {
            .code = blobs::print_str_win64,
            .patches = {
                Patch<std::uint64_t>{ .offset = 0x02 },
                Patch<std::uint64_t>{ .offset = 0x0C },
                Patch<std::uint64_t>{ .offset = 0x16 },
            }
        };
        constexpr PatchableCode<sizeof(blobs::print_str_sysv), std::uint64_t, std::uint64_t, std::uint64_t> print_str_sysv = {
            .code = blobs::print_str_sysv,
            .patches = {
                Patch<std::uint64_t>{ .offset = 0x02 },
                Patch<std::uint64_t>{ .offset = 0x0C },
                Patch<std::uint64_t>{ .offset = 0x16 },
            }
        };
    }; // namespace templates

    template<std::size_t N, typename... Ps>
    requires (Patchable<Ps> && ...)
    void _patch_blob(std::array<std::uint8_t, N>& tmp, const PatchableCode<N, Ps...>& tmpl, const std::type_identity_t<Ps>&... values) {
        auto values_tuple = std::forward_as_tuple(values...);

        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            ([&] {
                auto const& patch = std::get<Is>(tmpl.patches);
                auto const& value = std::get<Is>(values_tuple);

                if (patch.offset + sizeof(value) > N) {
                    throw std::out_of_range("patch out of range");
                }

                std::memcpy(tmp.data() + patch.offset,
                            &value,
                            sizeof(value));
            }(), ...);
        }(std::make_index_sequence<sizeof...(Ps)>{});
    }

    template<std::size_t N, typename... Ps>
    inline void addBlobTemplate(std::vector<std::uint8_t>& arr, const PatchableCode<N, Ps...>& tmpl, std::type_identity_t<Ps>... values) {
        std::array<std::uint8_t, N> tmp{};
        std::memcpy(tmp.data(), tmpl.code, N);

        if constexpr (sizeof...(Ps) > 0) {
            _patch_blob(tmp, tmpl, values...);
        }

        arr.insert(arr.end(), tmp.begin(), tmp.end());
    }

    template<std::size_t N, typename... Ps>
    inline void addBlobTemplate(std::uint8_t*& arr, const PatchableCode<N, Ps...>& tmpl, std::type_identity_t<Ps>... values) {
        std::array<std::uint8_t, N> tmp{};
        std::memcpy(tmp.data(), tmpl.code, N);

        if constexpr (sizeof...(Ps) > 0) {
            _patch_blob(tmp, tmpl, values...);
        }

        std::memcpy(arr, tmp.data(), N);
        arr += tmp.size();
    }

    inline void emit_bytes(std::uint8_t *&arr, std::initializer_list<std::uint8_t> bytes) {
        for (std::uint8_t b : bytes) {
            *arr++ = b;
        }
    }

    inline void add_move_args(std::uint8_t *&arr) {
        if constexpr (is_windows_abi) {
            addBlobTemplate(arr, templates::move_args);
        } else {
            // System V AMD64: rdi -> rbx, rsi -> r12, rdx -> r13
            emit_bytes(arr, { 0x48, 0x89, 0xFB, 0x49, 0x89, 0xF4, 0x49, 0x89, 0xD5 });
        }
    }

    inline void add_add(std::uint8_t *&arr, int8_t val) {
        addBlobTemplate(arr, templates::add, val);
    }

    inline std::uint32_t normalize_offset(std::int32_t rel_offset) {
        std::int32_t mod = rel_offset % static_cast<std::int32_t>(tape_size);
        if (mod < 0) mod += static_cast<std::int32_t>(tape_size);
        return static_cast<std::uint32_t>(mod);
    }

    inline void add_move(std::uint8_t *&arr, uint32_t val) {
        val %= tape_size;
        if (val == 0) return;
        if constexpr (tape_is_u16) {
            if (val <= 127) {
                // add r14d, imm8
                emit_bytes(arr, { 0x41, 0x83, 0xC6, static_cast<std::uint8_t>(val) });
            } else {
                // add r14d, imm32
                emit_bytes(arr, { 0x41, 0x81, 0xC6 });
                std::memcpy(arr, &val, sizeof(val));
                arr += sizeof(val);
            }
            // movzx r14d, r14w
            emit_bytes(arr, { 0x45, 0x0F, 0xB7, 0xF6 });
        } else {
            if (val <= 127) {
                addBlobTemplate(arr, templates::move_imm8, static_cast<std::uint8_t>(val));
            } else {
                addBlobTemplate(arr, templates::move, val);
            }
        }
    }

    inline void add_move_back(std::uint8_t *&arr, uint32_t val) {
        val %= tape_size;
        if (val == 0) return;
        if constexpr (tape_is_u16) {
            if (val <= 127) {
                // sub r14d, imm8
                emit_bytes(arr, { 0x41, 0x83, 0xEE, static_cast<std::uint8_t>(val) });
            } else {
                // sub r14d, imm32
                emit_bytes(arr, { 0x41, 0x81, 0xEE });
                std::memcpy(arr, &val, sizeof(val));
                arr += sizeof(val);
            }
            // movzx r14d, r14w
            emit_bytes(arr, { 0x45, 0x0F, 0xB7, 0xF6 });
        } else {
            if (val <= 127) {
                addBlobTemplate(arr, templates::move_back_imm8, static_cast<std::uint8_t>(val));
            } else {
                addBlobTemplate(arr, templates::move_back, val);
            }
        }
    }

    inline void add_print(std::uint8_t *&arr) {
        if constexpr (is_windows_abi) {
            addBlobTemplate(arr, templates::print);
        } else {
            // System V AMD64: movzx edi, byte [rbx+r14]; call r12
            emit_bytes(arr, { 0x42, 0x0F, 0xB6, 0x3C, 0x33, 0x41, 0xFF, 0xD4 });
        }
    }

    inline void add_input(std::uint8_t *&arr) {
        if constexpr (is_windows_abi) {
            addBlobTemplate(arr, templates::input);
        } else {
            // System V AMD64: call r13; mov byte [rbx+r14], al
            emit_bytes(arr, { 0x41, 0xFF, 0xD5, 0x42, 0x88, 0x04, 0x33 });
        }
    }

    inline void add_loop_start(std::uint8_t *&arr, int32_t distance) {
        addBlobTemplate(arr, templates::loop_start, distance);
    }

    inline void add_loop_end(std::uint8_t *&arr, int32_t distance) {
        addBlobTemplate(arr, templates::loop_end, distance);
    }

    inline void add_prologue(std::uint8_t *&arr) {
        addBlobTemplate(arr, templates::prologue);
    }

    inline void add_epilogue(std::uint8_t *&arr) {
        addBlobTemplate(arr, templates::epilogue);
    }

    inline void add_set_cell(std::uint8_t *&arr, std::uint8_t val) {
        addBlobTemplate(arr, templates::set_cell, val);
    }

    inline void add_move_cell(std::uint8_t *&arr, std::uint32_t offset) {
        addBlobTemplate(arr, templates::move_cell, offset);
    }

    inline bool cpu_supports_avx2() {
#if defined(__GNUC__) || defined(__clang__)
        static const bool supported = __builtin_cpu_supports("avx2");
        return supported;
#else
        return false;
#endif
    }

    inline void emit_scan_right_imm8(std::uint8_t *&arr, std::uint8_t step, bool use_avx2 = false) {
        if constexpr (tape_is_u16) {
            if (step == 1) {
                if (use_avx2) {
                    addBlobTemplate(arr, templates::scan_right_avx2);
                } else {
                    addBlobTemplate(arr, templates::scan_right_sse2);
                }
            } else if (step <= 31) {
                addBlobTemplate(
                    arr, templates::scan_right_strided4x,
                    static_cast<std::uint32_t>(tape_size - 1U - (4U * step)),
                    step,
                    static_cast<std::uint8_t>(2U * step),
                    static_cast<std::uint8_t>(3U * step),
                    static_cast<std::uint8_t>(4U * step),
                    step,
                    static_cast<std::uint8_t>(2U * step),
                    static_cast<std::uint8_t>(3U * step),
                    step
                );
            } else {
                addBlobTemplate(arr, templates::scan_right_u16_imm8, step);
            }
        } else {
            addBlobTemplate(arr, templates::scan_right_30k_imm8, step);
        }
    }

    inline void emit_scan_left_imm8(std::uint8_t *&arr, std::uint8_t step, bool use_avx2 = false) {
        if constexpr (tape_is_u16) {
            if (step == 1) {
                if (use_avx2) {
                    addBlobTemplate(arr, templates::scan_left_avx2);
                } else {
                    addBlobTemplate(arr, templates::scan_left_sse2);
                }
            } else if (step <= 31) {
                addBlobTemplate(
                    arr, templates::scan_left_strided4x,
                    static_cast<std::uint8_t>(3U * step),
                    static_cast<std::int8_t>(-static_cast<std::int32_t>(step)),
                    static_cast<std::int8_t>(-2 * static_cast<std::int32_t>(step)),
                    static_cast<std::int8_t>(-3 * static_cast<std::int32_t>(step)),
                    static_cast<std::uint8_t>(4U * step),
                    step,
                    static_cast<std::uint8_t>(2U * step),
                    static_cast<std::uint8_t>(3U * step),
                    step
                );
            } else {
                addBlobTemplate(arr, templates::scan_left_u16_imm8, step);
            }
        } else {
            addBlobTemplate(arr, templates::scan_left_30k_imm8, step);
        }
    }

    inline void emit_wrap_offset(std::uint8_t *&arr, std::uint32_t pos_offset) {
        // lea edx, [r14 + pos_offset]
        if (pos_offset <= 127) {
            emit_bytes(arr, { 0x41, 0x8D, 0x56, static_cast<std::uint8_t>(pos_offset) });
        } else {
            emit_bytes(arr, { 0x41, 0x8D, 0x96 });
            std::memcpy(arr, &pos_offset, sizeof(pos_offset));
            arr += sizeof(pos_offset);
        }
        if constexpr (tape_is_u16) {
            // movzx edx, dx
            emit_bytes(arr, { 0x0F, 0xB7, 0xD2 });
        } else {
            // lea eax, [rdx - 30000]
            emit_bytes(arr, { 0x8D, 0x82, 0xD0, 0x8A, 0xFF, 0xFF });
            // cmp edx, 30000
            emit_bytes(arr, { 0x81, 0xFA, 0x30, 0x75, 0x00, 0x00 });
            // cmovae edx, eax
            emit_bytes(arr, { 0x0F, 0x43, 0xD0 });
        }
    }

    inline void emit_add_current(std::uint8_t *&arr, std::int8_t val) {
        if (val == 0) return;
        if (val == 1) {
            addBlobTemplate(arr, templates::inc_cur);
        } else if (val == -1) {
            addBlobTemplate(arr, templates::dec_cur);
        } else {
            add_add(arr, val);
        }
    }

    inline void emit_add_at_offset(std::uint8_t *&arr, std::int32_t rel_offset, std::int8_t val, std::uint32_t& cached_edx_offset, bool& has_cached_edx) {
        if (val == 0) return;
        std::uint32_t pos_offset = normalize_offset(rel_offset);
        if (pos_offset == 0) {
            emit_add_current(arr, val);
            return;
        }
        if (!has_cached_edx || cached_edx_offset != pos_offset) {
            emit_wrap_offset(arr, pos_offset);
            cached_edx_offset = pos_offset;
            has_cached_edx = true;
        }
        if (val == 1) {
            addBlobTemplate(arr, templates::inc_off);
        } else if (val == -1) {
            addBlobTemplate(arr, templates::dec_off);
        } else {
            addBlobTemplate(arr, templates::add_off, static_cast<std::uint8_t>(val));
        }
    }

    inline void emit_set_at_offset(std::uint8_t *&arr, std::int32_t rel_offset, std::uint8_t val, std::uint32_t& cached_edx_offset, bool& has_cached_edx) {
        std::uint32_t pos_offset = normalize_offset(rel_offset);
        if (pos_offset == 0) {
            add_set_cell(arr, val);
            return;
        }
        if (!has_cached_edx || cached_edx_offset != pos_offset) {
            emit_wrap_offset(arr, pos_offset);
            cached_edx_offset = pos_offset;
            has_cached_edx = true;
        }
        addBlobTemplate(arr, templates::set_off, val);
    }

    inline void emit_linear_loop(std::uint8_t *&arr, const std::vector<std::pair<std::int32_t, std::int8_t>>& deltas) {
        // mov cl, byte [rbx+r14]
        emit_bytes(arr, { 0x42, 0x8A, 0x0C, 0x33 });
        // mov byte [rbx+r14], 0
        emit_bytes(arr, { 0x42, 0xC6, 0x04, 0x33, 0x00 });

        for (const auto& [rel_offset, factor] : deltas) {
            if (rel_offset == 0 || factor == 0) continue;

            std::uint32_t pos_offset = normalize_offset(rel_offset);
            if (pos_offset == 0) continue;

            emit_wrap_offset(arr, pos_offset);

            if (factor == 1) {
                // add byte [rbx+rdx], cl
                emit_bytes(arr, { 0x00, 0x0C, 0x13 });
            } else if (factor == -1) {
                // sub byte [rbx+rdx], cl
                emit_bytes(arr, { 0x28, 0x0C, 0x13 });
            } else {
                // movzx eax, cl
                emit_bytes(arr, { 0x0F, 0xB6, 0xC1 });
                // imul eax, eax, imm8
                emit_bytes(arr, { 0x6B, 0xC0, static_cast<std::uint8_t>(factor) });
                // add byte [rbx+rdx], al
                emit_bytes(arr, { 0x00, 0x04, 0x13 });
            }
        }
    }

    inline void emit_infinite_loop_trap(std::uint8_t *&arr, std::uint64_t handler_addr) {
        if constexpr (is_windows_abi) {
            addBlobTemplate(arr, templates::trap_inf_win64, handler_addr);
        } else {
            addBlobTemplate(arr, templates::trap_inf_sysv, handler_addr);
        }
    }

    inline void emit_print_string(std::uint8_t *&arr, std::uint64_t handler_addr, std::uint64_t data_addr, std::uint64_t len) {
        if constexpr (is_windows_abi) {
            addBlobTemplate(arr, templates::print_str_win64, data_addr, len, handler_addr);
        } else {
            addBlobTemplate(arr, templates::print_str_sysv, data_addr, len, handler_addr);
        }
    }

    // Register-caching helpers for caller-saved r8b..r11b (r = 0..3)
    inline void emit_load_reg(std::uint8_t*& arr, std::uint8_t reg, std::uint32_t pos_offset) {
        if (pos_offset == 0) {
            emit_bytes(arr, { 0x46, 0x8A, static_cast<std::uint8_t>(0x04 + (8U * reg)), 0x33 });
        } else {
            emit_wrap_offset(arr, pos_offset);
            emit_bytes(arr, { 0x44, 0x8A, static_cast<std::uint8_t>(0x04 + (8U * reg)), 0x13 });
        }
    }

    inline void emit_store_reg(std::uint8_t*& arr, std::uint8_t reg, std::uint32_t pos_offset) {
        if (pos_offset == 0) {
            emit_bytes(arr, { 0x46, 0x88, static_cast<std::uint8_t>(0x04 + (8U * reg)), 0x33 });
        } else {
            emit_wrap_offset(arr, pos_offset);
            emit_bytes(arr, { 0x44, 0x88, static_cast<std::uint8_t>(0x04 + (8U * reg)), 0x13 });
        }
    }

    inline void emit_test_reg(std::uint8_t*& arr, std::uint8_t reg) {
        emit_bytes(arr, { 0x45, 0x84, static_cast<std::uint8_t>(0xC0 + (9U * reg)) });
    }

    inline void emit_add_reg(std::uint8_t*& arr, std::uint8_t reg, std::int8_t val) {
        if (val == 0) return;
        if (val == 1) {
            emit_bytes(arr, { 0x41, 0xFE, static_cast<std::uint8_t>(0xC0 + reg) });
        } else if (val == -1) {
            emit_bytes(arr, { 0x41, 0xFE, static_cast<std::uint8_t>(0xC8 + reg) });
        } else {
            emit_bytes(arr, { 0x41, 0x80, static_cast<std::uint8_t>(0xC0 + reg), static_cast<std::uint8_t>(val) });
        }
    }

    inline void emit_set_reg(std::uint8_t*& arr, std::uint8_t reg, std::uint8_t val) {
        if (val == 0) {
            // xor r(8+reg)d, r(8+reg)d
            emit_bytes(arr, { 0x45, 0x31, static_cast<std::uint8_t>(0xC0 + (9U * reg)) });
        } else {
            emit_bytes(arr, { static_cast<std::uint8_t>(0x41), static_cast<std::uint8_t>(0xB0 + reg), val });
        }
    }

    inline void emit_mov_cl_from_reg(std::uint8_t*& arr, std::uint8_t reg) {
        // mov cl, r(8+reg)b
        emit_bytes(arr, { 0x44, 0x88, static_cast<std::uint8_t>(0xC1 + (8U * reg)) });
    }

    inline void emit_add_reg_scaled_cl(std::uint8_t*& arr, std::uint8_t reg, std::int8_t factor) {
        if (factor == 0) return;
        if (factor == 1) {
            emit_bytes(arr, { 0x41, 0x00, static_cast<std::uint8_t>(0xC8 + reg) });
        } else if (factor == -1) {
            emit_bytes(arr, { 0x41, 0x28, static_cast<std::uint8_t>(0xC8 + reg) });
        } else {
            emit_bytes(arr, { 0x0F, 0xB6, 0xC1, 0x6B, 0xC0, static_cast<std::uint8_t>(factor) });
            emit_bytes(arr, { 0x41, 0x00, static_cast<std::uint8_t>(0xC0 + reg) });
        }
    }

    inline void emit_add_mem_scaled_cl(std::uint8_t*& arr, std::uint32_t pos_offset, std::int8_t factor) {
        if (factor == 0) return;
        if (pos_offset == 0) {
            if (factor == 1) {
                emit_bytes(arr, { 0x42, 0x00, 0x0C, 0x33 });
            } else if (factor == -1) {
                emit_bytes(arr, { 0x42, 0x28, 0x0C, 0x33 });
            } else {
                emit_bytes(arr, { 0x0F, 0xB6, 0xC1, 0x6B, 0xC0, static_cast<std::uint8_t>(factor), 0x42, 0x00, 0x04, 0x33 });
            }
        } else {
            emit_wrap_offset(arr, pos_offset);
            if (factor == 1) {
                emit_bytes(arr, { 0x00, 0x0C, 0x13 });
            } else if (factor == -1) {
                emit_bytes(arr, { 0x28, 0x0C, 0x13 });
            } else {
                emit_bytes(arr, { 0x0F, 0xB6, 0xC1, 0x6B, 0xC0, static_cast<std::uint8_t>(factor), 0x00, 0x04, 0x13 });
            }
        }
    }

    inline void emit_test_mem_at_offset(std::uint8_t*& arr, std::uint32_t pos_offset) {
        if (pos_offset == 0) {
            emit_bytes(arr, { 0x42, 0x80, 0x3C, 0x33, 0x00 });
        } else {
            emit_wrap_offset(arr, pos_offset);
            emit_bytes(arr, { 0x80, 0x3C, 0x13, 0x00 });
        }
    }

    inline void emit_jcc_rel32_placeholder(std::uint8_t*& arr, bool jump_if_zero, std::uint8_t*& patch_out) {
        emit_bytes(arr, { 0x0F, static_cast<std::uint8_t>(jump_if_zero ? 0x84 : 0x85) });
        patch_out = arr;
        emit_bytes(arr, { 0, 0, 0, 0 });
    }
}  // namespace blob
