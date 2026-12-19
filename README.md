# disk-write-watch

[![CI](https://github.com/jahau/disk-write-watch/actions/workflows/ci.yml/badge.svg)](https://github.com/jahau/disk-write-watch/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/jahau/disk-write-watch)](https://github.com/jahau/disk-write-watch/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Disk Write Watch is a lightweight desktop application (C++20 and Qt 6 Widgets) for Linux and
Windows that shows which processes are writing, how fast and how much, and alerts when a process
writes unexpectedly much. It reads the per-process I/O counters the operating system already keeps,
needs no administrator rights, and never changes or stops a process.

![Disk Write Watch while the demo workload writes 400 MiB](docs/screenshots/main-window.png)

- **Per-process counters** sampled at a configurable interval (0.25–60 s), shown as rate and
  session total, in a sortable and filterable table.
- **Charts** of write rate and cumulative writes for the selected process or for all processes.
- **Alerts** for write volume (for example 1 GiB within 10 minutes) and sustained rate (for
  example 20 MiB/s for 30 seconds). They are listed, highlighted and flash the window; nothing else.
- **Bounded session history** (last 3600 samples by default) and **CSV export** of the process
  summary, the write history and the alerts.
- **Honest about permissions and platforms.** Processes the user may not read are marked *Access
  denied* with an explanation; unsupported platforms and kernels without I/O accounting get a clear
  message instead of empty tables.

## What it measures, and what it does not

| Platform | Default write metric | Also available |
|---|---|---|
| Linux | **Storage-layer writes**: `write_bytes` from `/proc/<pid>/io`, bytes the kernel attributes to the process when it dirties page-cache pages of disk-backed files | **Logical writes**: `wchar`, bytes passed to `write()` and similar calls, including pipes, sockets and terminals |
| Windows | **Logical writes**: `WriteTransferCount` from `GetProcessIoCounters`, bytes passed to write operations of every kind, including network and device I/O | – (Windows has no documented per-process counter of bytes that reached a disk) |

**These are not physical writes to your SSD, and Disk Write Watch does not measure SSD wear.**
File-system journaling and metadata, write amplification inside the drive, compression, caching
and writes done later on a process's behalf all happen below these counters. For drive wear, read
the drive's own SMART / NVMe health data. Processes that start and exit between two samples are not
seen. Details, including how baselines, PID reuse and counter resets are handled:
[docs/what-is-measured.md](docs/what-is-measured.md).

## Installation

### Prebuilt binaries

Each [release](https://github.com/jahau/disk-write-watch/releases) has prebuilt binaries for
x86-64 and a `SHA256SUMS` file:

| Platform | Archive | Needs |
|---|---|---|
| Windows 10/11 x86-64 | `disk-write-watch-0.1.0-windows-x64.zip` | [Microsoft Visual C++ 2015–2022 Redistributable (x64)](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist), which most systems already have |
| Linux x86-64 | `disk-write-watch-0.1.0-linux-x64.tar.gz` | glibc 2.34 or later (for example Ubuntu 22.04, Debian 12, Fedora 35, RHEL 9 or newer), an X11 session or XWayland, and the usual X11/XCB libraries (see below) |

Each archive contains a folder `disk-write-watch-0.1.0/` with the application
(`disk-write-watch`, `disk-write-watch.exe` on Windows), the demo workload (`dww-workload`), the
Qt 6.8.3 libraries and plugins it needs (dynamically linked), `LICENSE`, this README,
`THIRD-PARTY-NOTICES.txt` and `LICENSES/` (the LGPL-3.0 and GPL-3.0 texts that Qt is distributed
under). Keep the files together and start the application from the folder. Verify the download
first:

```console
sha256sum --check --ignore-missing SHA256SUMS      # Linux, in the download directory
```

On Windows (PowerShell), compare `(Get-FileHash disk-write-watch-0.1.0-windows-x64.zip).Hash` with
the line for that file in `SHA256SUMS` (case does not matter). The binaries are **not code-signed**:
Windows SmartScreen may warn on the first start ("More info", then "Run anyway").

On Linux the Qt XCB plugin needs `libxcb-cursor0`, which some desktops do not install by default.
On Debian and Ubuntu:

```console
sudo apt install libxcb-cursor0 libxkbcommon-x11-0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 \
  libxcb-randr0 libxcb-render-util0 libxcb-shape0 libegl1
tar -xzf disk-write-watch-0.1.0-linux-x64.tar.gz
./disk-write-watch-0.1.0/disk-write-watch
```

Or build from source as below.

### Linux (Debian, Ubuntu)

```console
sudo apt install build-essential cmake qt6-base-dev libgl-dev
git clone https://github.com/jahau/disk-write-watch.git
cd disk-write-watch
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure     # optional
./build/disk-write-watch
```

Fedora: `sudo dnf install gcc-c++ cmake qt6-qtbase-devel`. Any Qt 6.2 or later works (CI uses
Ubuntu's Qt 6.4).

### Windows

Requires Visual Studio 2019 16.11 or later (Desktop C++ workload), CMake 3.22+ and Qt 6 for MSVC
(only the `qtbase` part is needed; the Qt online installer or
[aqtinstall](https://github.com/miurahr/aqtinstall) work):

```console
git clone https://github.com/jahau/disk-write-watch.git
cd disk-write-watch
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure    # optional
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe build\Release\disk-write-watch.exe
build\Release\disk-write-watch.exe
```

`windeployqt` copies the Qt DLLs next to the executable; alternatively put Qt's `bin` directory on
`PATH`. macOS builds the core but has no adapter: the app shows an "unsupported platform" message.

## Permissions

Run it as your normal user. It never asks for more rights.

- **Linux:** `/proc/<pid>/io` is readable for your own processes. Other users' processes and system
  services appear as *Access denied* (reading them needs root or `CAP_SYS_PTRACE`). With
  `hidepid=` on `/proc` they are not listed at all.
- **Windows:** your own processes are readable; protected processes, System and many services
  appear as *Access denied* (reading them needs administrator rights).

The banner above the table says how many processes could not be read and why. *Show inaccessible*
lists them.

## Using the app

1. Sampling starts immediately at the interval in the toolbar. **Pause** stops it.
2. The table is sorted by bytes written in this session. Type in the filter box to find a process
   by name or PID. *Show exited* keeps processes that ended during the session.
3. Select a process to chart it; with nothing selected the charts show all readable processes.
4. **Alert rules** sets the volume and rate thresholds and the history length. Alerts appear in
   **Alerts**, highlight the row, and flash the window.
5. **Write metric** switches between storage-layer and logical writes (Linux).
6. **Export CSV** saves the process summary, the write history or the alerts
   ([format](docs/csv-format.md)). **Clear session** starts over.
7. The status bar shows the monitor's own CPU share, memory and time per sample.

| | |
|---|---|
| ![Alerts for the demo workload](docs/screenshots/alerts.png) | ![Alert rules](docs/screenshots/alert-rules.png) |
| ![About the numbers, with inaccessible processes shown](docs/screenshots/about-the-numbers.png) | |

The alerts screenshot also shows the Linux reaped-child effect described under *Known
limitations*: `dww-screenshots` started the workload, so it gets the workload's 400 MiB once it
reaps the child.

The screenshots are real: CI builds the app on an Ubuntu runner, starts the demo workload, samples
the runner every 0.5 s with the procfs adapter and saves the window with `QWidget::grab` on Qt's
offscreen platform (`tools/screenshots.cpp`). The process names are the runner's.

## Demo workload

`dww-workload` writes a controlled amount of pseudo-random data to a new temporary file at an even
pace, flushes it to the device, deletes the file and exits:

```console
./build/dww-workload --mib 512 --seconds 20          # 512 MiB over 20 s in the temporary directory
./build/dww-workload --mib 256 --seconds 0 --dir .   # as fast as possible, in the current directory
```

Start Disk Write Watch, run the workload, and it appears at the top of the table; with the default
rules a 1 GiB run triggers the volume alert, and 20 MiB/s sustained for 30 s the rate alert. On
Linux, use a disk-backed directory: writes to tmpfs (often `/tmp` on Fedora and Arch) count as
logical writes only. The `acceptance_demo_workload` test does exactly this automatically.

## Overhead

Measured with `dww-overhead` (live sampling of the whole system plus a synthetic long session) and
the acceptance test:

| Machine | Processes | Time per sample (collect + track + alerts) | Share of one core at 1 s | Resident memory |
|---|---|---|---|---|
| GitHub Actions `ubuntu-latest` (GCC, Release) | 162 (156 not readable by the runner user) | 1.8 ms (CPU) | ≈0.2 % | ≈4 MiB without UI |
| GitHub Actions `windows-latest` (MSVC 2022, Release) | 146 (all readable) | 0.9 ms (wall) | < 0.1 % | ≈4.5 MiB without UI |
| Windows 11 laptop (MSVC 2019, Release) | ≈490 (≈170 inaccessible) | ≈7 ms (CPU), median 10 ms wall | ≈0.7 % | ≈5–6 MiB without UI |

The full app with its window used about 38 MiB and 2 % CPU at a 0.5 s interval on the Ubuntu runner
(status bar in the screenshot). The first sample on Windows costs more (≈60 ms on the laptop) because
every process is opened once; later samples reuse query handles and read one counter per process. A
synthetic session of 1800 samples, with 300 processes all writing in every interval, stays bounded
(about 12 MiB, history capped at 600 samples) and costs 30–150 µs per sample for tracking and alerts.
Windows CPU times are counted in 15.6 ms ticks, so short runs there report wall time. Reproduce
with `build/dww-overhead`.

## Known limitations

- Processes that start and exit between two samples are not seen, and inaccessible processes are not
  included in totals.
- **Linux adds a reaped child's I/O to its parent.** When the parent calls `wait()`, the parent's
  counter jumps by everything the child wrote. Shells and build tools then show those bytes again
  (see [docs/what-is-measured.md](docs/what-is-measured.md)).
- Windows counts logical I/O of every kind, including network. Writes the cache manager performs
  later are not attributed to the process.
- Sampling runs on the UI thread, which takes a few ms per sample.
- The release binaries are unsigned, built for x86-64 only, and the Linux build has no native
  Wayland support (it runs through XWayland). There are no distribution packages.

## Architecture

```text
src/core       ProcessTracker (deltas, identity, resets, history), AlertEngine, CSV, formatting
               no Qt, no OS calls
src/platform   IoCollector adapters: ProcfsCollector (Linux), WindowsCollector, UnsupportedCollector;
               own CPU/memory (self_usage)
src/app        Qt Widgets UI: MainWindow, ProcessTableModel, ChartWidget (QPainter)
tools          dww-workload, dww-overhead, dww-screenshots
tests          core, fake /proc and real adapters, UI with ScriptedCollector, acceptance
```

## Security and privacy

Reads only process names, IDs, start times and I/O counters: never command lines, environment,
memory, open files or file contents. No network access, no telemetry, nothing stored except your
settings and the CSV files you export. See [SECURITY.md](SECURITY.md).

## Licence

MIT, see [LICENSE](LICENSE). The application uses Qt Core, GUI and Widgets under LGPL-3.0 and
deliberately avoids Qt Charts and Qt Graphs (GPL-3.0 or commercial only). The release archives
include `THIRD-PARTY-NOTICES.txt` with Qt's notices, where to get Qt's source and the licences of
the third-party code in Qt. Obligations for binary distribution and how the releases meet them:
[docs/license-review.md](docs/license-review.md). Contributions:
[CONTRIBUTING.md](CONTRIBUTING.md).
