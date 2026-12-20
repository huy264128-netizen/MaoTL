# Repository Guidelines

## Project Structure & Module Organization

MaoTL is a C++26 template library with public APIs in the `maotl` namespace.

- `include/MaoTL/` contains public headers and template implementations, grouped by module (e.g., `seq_container/`, `algorithm/`, `serde/`, and `network/`).
- `src/` contains compiled implementations, including the dynamic reflection registry and C interface.
- `tests/` contains module-specific test suites and a shared executable entry point.
- `benchmarks/` contains standalone benchmarks, TSV measurements, and performance reports.
- `docs/` contains module guides, API contracts, and benchmark reproduction instructions.

## Build, Test, and Development Commands

Use CMake 3.25 or newer with C++26 support, and a compiler and standard library supporting static reflection and `template for`. GCC 16.2.1 is the documented development compiler.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/MaoTL_test
```

These commands configure a Debug build, compile the library and tests, and run all test suites. CMake fetches standalone Asio 1.38.2. For offline configuration, provide `-DFETCHCONTENT_SOURCE_DIR_ASIO=/path/to/asio`.

Consumers can link against `MaoTL::MaoTL`. Keep generated build files out of commits.

## Coding Style & Naming Conventions

- Follow `.clang-format` (LLVM style, two-space indentation, indented namespace bodies). Format modified C++ files with `clang-format`.
- Use `snake_case` for public types, functions, and variables, and descriptive PascalCase template parameters such as `LeafFanout`. Follow existing member naming conventions within each module.
- Use `#pragma once` in headers and preserve documented invariants, complexity guarantees, and lifetime contracts. Keep implementations concise and readable.

## Testing Guidelines

Tests use `assert` and `static_assert`. Run the complete Debug suite after changes. Successful runs end with `All tests passed!`. Add focused `test_*` functions to the relevant module suite for regressions and boundary cases. Register new suites in `tests/test_suites.hpp`, `tests/main.cpp`, and `CMakeLists.txt`.

For performance-sensitive changes, reproduce relevant standalone benchmarks using the instructions in `docs/performance.md` and record the compiler, hardware, and workload.

## Commit & Pull Request Guidelines

Prefer the concise imperative commit style used in recent history, such as `feat(network): add block-stream transport`, `refactor: rename flex_sequence to list`, and `docs(list): document API usage`. Keep commits focused. Describe the motivation, affected APIs, test results, and relevant benchmark comparisons in pull requests. Link related issues when applicable and update module documentation when public behavior changes.
