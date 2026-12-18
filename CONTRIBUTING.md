# Contributing

Thanks for helping. Issues and pull requests are welcome.

## Ground rules

- **Read-only, always.** No code path may signal, suspend, terminate or modify a process, and the
  adapters must not read command lines, environment blocks, memory, open files or file contents.
  New data sources need a note in [SECURITY.md](SECURITY.md) and
  [docs/what-is-measured.md](docs/what-is-measured.md).
- **Say what a number is.** Never present a counter as physical disk writes or SSD wear. New
  metrics must be documented with the exact OS field they come from.
- **Keep the layers apart.** `src/core` (tracker, alerts, history, CSV, formatting) has no Qt and no
  operating-system calls. `src/platform` holds the adapters behind `IoCollector`. `src/app` only
  presents. Test logic against `ScriptedCollector` or fake `/proc` trees, not the live system.
- **Stay bounded and cheap.** New per-process state must have a cap; keep the cost of one sample
  low (check with `dww-overhead`).
- **No GPL-only Qt modules** (Qt Charts, Qt Graphs and others): see
  [docs/license-review.md](docs/license-review.md).

## Development

Requires CMake 3.22+, a C++20 compiler (GCC 11+, Clang 14+, MSVC 2019 16.11+) and, for the app,
Qt 6.2+ (Core, GUI, Widgets). The core, adapters and their tests build without Qt
(`-DDWW_BUILD_APP=OFF`).

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release        # add -DCMAKE_PREFIX_PATH=<qt>/<version>/<arch> if needed
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
QT_QPA_PLATFORM=offscreen build/dww-screenshots build/dww-workload docs/screenshots   # regenerate screenshots
```

The `acceptance_demo_workload` test starts `dww-workload`, monitors the real system and checks that
the writes are attributed to it and the alerts fire. It writes 64 MiB to the build directory, which
must be on a disk (not tmpfs) for the Linux storage-layer check. Only regenerate screenshots on a
machine whose process names may be published (CI does this; see the `screenshots` job).

## Commits and pull requests

Small, focused commits with a conventional prefix (`feat:`, `fix:`, `docs:`, `test:`, `build:`,
`ci:`). Update `CHANGELOG.md` under `[Unreleased]`. CI (Linux and Windows builds, sanitizers,
screenshots) must pass.

By contributing you agree that your contribution is licensed under the [MIT licence](LICENSE).
