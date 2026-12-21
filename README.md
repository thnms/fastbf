# fastbf

Fast x86-64 Brainfuck JIT & AOT compiler written in C++23. Supports **Windows x64** and **Linux x86-64 (System V AMD64)**.

## Features

- **Optimizing frontend** (shared by JIT and AOT):
  - RLE folding & opposite cancellation (`+-`, `><`)
  - Constant clear/set folding (`[-]`, `[+]`, `[+]+++` → `Set`)
  - Generalized linear loop folding for any odd `self_delta` mod 256 (`[->+<]`, `[-<+>]`, `[->++>+++<<]`, `[--->+<]`, ...)
  - Block-level `known_value` constant propagation (preserved across `,` input)
  - Residualizing compile-time partial evaluation (`partial_eval`)
  - Constant output batching (`PrintString` → single `fwrite`)
- **Fast x86-64 backends**:
  - **JIT**: direct machine code emission with `r8b`–`r11b` hot-loop register caching, branchless `uint16` wraparound on a 65536-byte tape, 4× unrolled strided scans (`step` 2..31), and runtime CPUID-gated AVX2 32-byte / SSE2 16-byte scan loops (`[>]`/`[<]`)
  - **AOT (`-c` / `--emit-asm`)**: clean, readable NASM x86-64 assembly with labels, `.rodata` constant strings, register caching, 4× unrolled strided scans, SSE2 default (or `--avx2` opt-in), and native `--trap-inf`
- **Infinite loop detection (`--trap-inf`)**: statically detects guaranteed infinite linear loops (`self_delta == 0`) and aborts with a message at runtime when entered

## Build

Requires `clang`, `nasm`, and `xmake`.

```bash
# 1. Assemble template blobs
mkdir -p blobs
for f in asm/*.asm; do
  nasm -f bin "$f" -o "blobs/$(basename "$f" .asm).bin"
done

# 2. Build fastbf
xmake f -m release --toolchain=clang -y
xmake build fastbf
```

## Usage

```bash
# JIT execute
fastbf program.b

# AOT compile (default output: a.exe on Windows, a on Linux)
fastbf -c program.b
fastbf -c -o out.exe program.b

# AOT compile with AVX2 32-byte scan loops (requires AVX2 CPU)
fastbf -c --avx2 -o out.exe program.b

# Emit NASM assembly only (without assembling/linking)
fastbf --emit-asm out.s program.b

# Detect guaranteed infinite loops at runtime
fastbf --trap-inf program.b
```

| Option | Description |
|---|---|
| `-h, --help` | Show help |
| `-f, --file <path>` | Brainfuck source file (positional) |
| `-c, --compile` | Compile to executable (AOT mode) |
| `-o, --output <path>` | Output executable path for `-c` (default: `a.exe` / `a`) |
| `--emit-asm <path>` | Write generated NASM assembly to `<path>` |
| `--avx2` | Use AVX2 32-byte scan loops in AOT (`-c` / `--emit-asm`) output |
| `--trap-inf` | Abort with a message when entering a statically guaranteed infinite loop |
| `-q, --no-output` | Ignore `.` output (still executes `,` input) |
| `-k, --keep-tmp` | Keep `.temp.s` and `.temp.o` in `-c` mode |

## Benchmarks (`matslina/bfoptimization`)

Measured on Windows x64 (median, after optimizations):

| Program | JIT | AOT (SSE2) |
|---|---:|---:|
| `hanoi.b` | ~0.042s | ~0.032s |
| `long.b` | ~0.129s | ~0.114s |
| `factor.b` | ~0.318s | ~0.296s |
| `awib-0.4.b` | ~0.343s | ~0.312s |
| `dbfi.b` | ~0.499s | ~0.675s *(AVX2: ~0.783s on cold run)* |
| `mandelbrot.b` | ~0.726s | ~0.865s |
