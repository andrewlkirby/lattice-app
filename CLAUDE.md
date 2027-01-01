# Lattice

A Session-view DAW (C++20, JUCE). Plans and status: `docs/README.md`. Rules for all code:
`docs/09-performance-charter.md`. Quality and performance come before schedule; no hard-coded
hardware sizes; everything works with no controller connected.

## Build and test
```
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release -j 8          # the fast tests (slow, bench, stress, hardware, timing left out)
build/windows-release/tests/Release/lattice_tests.exe "[hosting]"   # some of them, by tag
scripts/linux-test.ps1                       # Linux in Docker; --asan, --tsan, --rtsan, --tidy, --nightly
```
CI builds with warnings as errors. So does Docker with `LATTICE_WARNINGS_AS_ERRORS=ON` in the
environment: use it before pushing, as GCC and Clang warn about things MSVC doesn't.

Catch2's test-name filters take `*` only at the ends: use tags.

## Traps
- **A Release build that crashes in odd places after linking** (different files each time, Debug
  fine): MSVC's link-time code generation has gone wrong in an old build folder. Build in a fresh
  folder before looking for a bug in the code.
- **A restored file isn't rebuilt:** copying a file back keeps its old timestamp. Touch it.

## Conventions
- The audio thread never allocates, locks or waits: functions it runs are marked
  `LATTICE_NONBLOCKING`, and the tests count violations (`core/RealtimeCheck.h`).
- OS-specific code is in `src/platform/`, except where a plugin API differs by OS (`src/hosting/`).
- A change to what a set holds: raise `LiveSet::currentFormatVersion` if old sets need converting,
  and add a file to `tests/data/sets/` (`tests/core/SavedSetsTests.cpp` says how).
- Work is on milestone branches (`m6-...`), merged to `main` with `--no-ff` when done.
- Benchmarks whose figures go in the docs need a quiet machine: ask first.
