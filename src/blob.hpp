#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace blob {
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

    inline void add_move_args(std::uint8_t *&arr) {
        addBlobTemplate(arr, templates::move_args);
    }

    inline void add_add(std::uint8_t *&arr, int8_t val) {
        addBlobTemplate(arr, templates::add, val);
    }

    inline void add_move(std::uint8_t *&arr, uint32_t val) {
        addBlobTemplate(arr, templates::move, val);
    }

    inline void add_move_back(std::uint8_t *&arr, uint32_t val) {
        addBlobTemplate(arr, templates::move_back, val);
    }

    inline void add_print(std::uint8_t *&arr) {
        addBlobTemplate(arr, templates::print);
    }

    inline void add_input(std::uint8_t *&arr) {
        addBlobTemplate(arr, templates::input);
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
}  // namespace blob
