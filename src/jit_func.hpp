#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#endif

class NotEnoughMemoryError : public std::runtime_error {
    public:
    explicit NotEnoughMemoryError(const std::string& msg) : std::runtime_error(msg) {}
};
class InvalidValueError : public std::runtime_error {
    public:
    explicit InvalidValueError(const std::string& msg) : std::runtime_error(msg) {}
};
class AccessDeniedError : public std::runtime_error {
    public:
    explicit AccessDeniedError(const std::string& msg) : std::runtime_error(msg) {}
};
class NotExecutableError : public std::runtime_error {
    public:
    explicit NotExecutableError(const std::string& msg) : std::runtime_error(msg) {}
};
class NoContentError : public std::runtime_error {
    public:
    explicit NoContentError(const std::string& msg) : std::runtime_error(msg) {}
};

class JitFunction {
    public:
    unsigned char *content = nullptr;

    explicit JitFunction(std::size_t size = 4096) { // NOLINT(readability-magic-numbers)
        this->size = size;
        reallocate();
    }

    ~JitFunction() { // NOLINT(bugprone-exception-escape)
        if (!is_freed()) {
            free();
        }
    }

    JitFunction(JitFunction&& other) noexcept : content(other.content), size(other.size), page_executable(other.page_executable) {
        other.content = nullptr;
        other.size = 0;
        other.page_executable = false;
    }

    auto operator=(JitFunction&& other) noexcept -> JitFunction& { // NOLINT(bugprone-exception-escape)
        if (this != &other) {
            if (!is_freed()) {
                free();
            }
            content = other.content;
            size = other.size;
            page_executable = other.page_executable;
            
            other.content = nullptr;
            other.size = 0;
            other.page_executable = false;
        }
        return *this;
    }

    JitFunction(const JitFunction&) = delete;
    JitFunction& operator=(const JitFunction&) = delete;

    /*
     * Reallocate memory. Clears content. Makes JIT function writable.
     */
    void reallocate() {
        if (content != nullptr) {
            free();
        }
        content = allocate_memory();
        page_executable = false;
    }

    [[nodiscard]] auto get_size() const -> std::size_t {
        return size;
    }

    [[nodiscard]] auto is_executable() const -> bool {
        return page_executable;
    }

    void begin() {
        if (content == nullptr) {
            throw NoContentError("Can't make freed JIT function writable.");
        }
        if (page_executable) {
            return;
        }
        make_writable();
    }

    [[nodiscard]] auto is_freed() const -> bool { return content == nullptr; }

    void free() {
        if (content == nullptr) {
            throw NoContentError("Can't free freed JIT function again.");
        }
        #ifdef _WIN32
        VirtualFree(content, 0, MEM_RELEASE);
        #else
        munmap(content, size);
        #endif
        content = nullptr;
        page_executable = false;
    }

    template<typename R = void, typename... Args>
    R call(Args... args) {
        if (content == nullptr) { throw NoContentError("Can't call freed JIT function."); }
        if (!page_executable) { throw NotExecutableError("This JIT function is not executable."); }

        using FuncPtr = R(*)(Args...);
        return reinterpret_cast<FuncPtr>(content)(args...);
    }

    std::uint8_t &operator[](std::size_t index) const {
        if (content == nullptr) { throw NoContentError("Can't get content of freed JIT function."); }
        return content[index];
    }

    void end() {
        if (content == nullptr) { throw NoContentError("Can't make freed JIT function executable."); }
        make_executable();
    }

    private:
    std::size_t size;
    bool page_executable = false;

    [[nodiscard]] std::uint8_t *allocate_memory() const {
        void* buffer = nullptr;
        #ifdef _WIN32
        buffer = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (buffer == NULL) {
            switch (GetLastError()) {
            case ERROR_NOT_ENOUGH_MEMORY:
                throw NotEnoughMemoryError("Not enough memory to allocate JIT function.");
            case ERROR_INVALID_PARAMETER:
            case ERROR_INVALID_ADDRESS:
                throw InvalidValueError("Invalid value when allocating JIT function.");
            case ERROR_ACCESS_DENIED:
                throw AccessDeniedError("Access denied when allocating JIT function.");
            default:
                throw std::runtime_error("Unknown error when allocating JIT function.");
            }
        }
        #else
        buffer = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        if (buffer == MAP_FAILED) {
            switch (errno) {
            case ENOMEM:
                throw NotEnoughMemoryError("Not enough memory to allocate JIT function.");
            case EINVAL:
                throw InvalidValueError("Invalid value when allocating JIT function.");
            case EACCES:
                throw AccessDeniedError("Access denied when allocating JIT function.");
            default:
                throw std::runtime_error("Unknown error when allocating JIT function.");
            }
        }
        #endif
        return static_cast<unsigned char*>(buffer);
    }

    static constexpr std::uint8_t PROTECT_NONE    = 0;
    static constexpr std::uint8_t PROTECT_READ    = 1 << 0;
    static constexpr std::uint8_t PROTECT_WRITE   = 1 << 1;
    static constexpr std::uint8_t PROTECT_EXECUTE = 1 << 2;

    void set_protection(std::uint8_t newProtect) {
        if ((newProtect & PROTECT_WRITE) && (newProtect & PROTECT_EXECUTE)) {
            throw InvalidValueError("Security violation: Cannot set memory to be both writable and executable.");
        }

        #ifdef _WIN32
        std::uint32_t newNtProtecct = PAGE_NOACCESS;

        bool r = newProtect & PROTECT_READ;
        bool w = newProtect & PROTECT_WRITE;
        bool x = newProtect & PROTECT_EXECUTE;

        if (x) {
            if (w) { newNtProtecct = PAGE_EXECUTE_READWRITE; }
            else if (r) { newNtProtecct = PAGE_EXECUTE_READ; }
            else { newNtProtecct = PAGE_EXECUTE; }
        } else {
            if (w) { newNtProtecct = PAGE_READWRITE; }
            else if (r) { newNtProtecct = PAGE_READONLY; }
            else { newNtProtecct = PAGE_NOACCESS; }
        }

        DWORD oldProtect;
        if (VirtualProtect(content, size, newNtProtecct, &oldProtect) == 0) {
            throw std::runtime_error("Unknown error when setting protection of JIT function");
        }
        #else
        int p = 0;
        if (newProtect & PROTECT_READ) { p |= PROT_READ; }
        if (newProtect & PROTECT_WRITE) { p |= PROT_WRITE; }
        if (newProtect & PROTECT_EXECUTE) { p |= PROT_EXEC; }

        uintptr_t addr = reinterpret_cast<uintptr_t>(content);
        size_t pagesize = sysconf(_SC_PAGESIZE);
        uintptr_t aligned_addr = addr & ~(pagesize - 1);
        size_t aligned_size = size + (addr - aligned_addr);

        if (mprotect(reinterpret_cast<void*>(aligned_addr), aligned_size, p) < 0) {
            throw std::runtime_error("Unknown error when setting protection of JIT function");
        }
        #endif

        page_executable = newProtect & PROTECT_EXECUTE;
    }

    void flush_content() const {
        #ifdef _WIN32
        FlushInstructionCache(GetCurrentProcess(), content, size);
        #elif defined(__GNUC__) || defined(__clang__)
        __builtin___clear_cache(reinterpret_cast<char*>(content), reinterpret_cast<char*>(content) + size);
        #else
        #error "Instruction cache flushing is not supported on this platform/compiler."
        #endif
    }

    void make_executable() {
        set_protection(PROTECT_READ | PROTECT_EXECUTE);
        flush_content();
    }

    void make_writable() {
        set_protection(PROTECT_WRITE | PROTECT_READ);
    }
};
