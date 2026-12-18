# Security and privacy

Disk Write Watch looks at other people's processes, so it is built to read as little as possible
and to change nothing.

## Design boundaries

- **Read-only.** The adapters only read counters. Nothing ever signals, suspends, terminates,
  re-prioritises or otherwise changes a process; alerts only notify. The acceptance test checks that
  the monitor itself writes nothing while it samples.
- **Minimal data.** Per process it reads the name, PID, start time and I/O counters. It never reads
  command lines (which often contain secrets), environment variables, open file lists, memory or
  file contents.
  - Linux: only `/proc/<pid>/stat` and `/proc/<pid>/io`.
  - Windows: `EnumProcesses`, `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)`, `GetProcessTimes`,
    `QueryFullProcessImageNameW` (reduced to the file name), `GetProcessIoCounters`, and a Toolhelp
    process snapshot for the names of processes that cannot be opened. Handles are query-only and
    are closed when the process disappears.
- **No elevated rights.** It runs as a normal user and never asks for root, `CAP_SYS_PTRACE` or
  administrator rights. Processes the user may not inspect are shown as *Access denied*. Running
  it elevated is possible but not needed; it then reads more processes, still read-only.
- **Local only.** No network access, no telemetry, no update checks. Collected data stays in
  memory and is written only when you export a CSV file to a location you choose. Settings
  (interval, metric, alert thresholds, history length) are stored with `QSettings` in your user
  profile; no process data is stored.
- **Untrusted names.** Process names are controlled by whoever starts the process. They are
  sanitised (control characters, bidirectional overrides and invalid UTF-8 are replaced, length is
  capped), shown as plain text (never interpreted as HTML), and exported with CSV formula
  neutralisation (`=`, `+`, `-`, `@` prefixes get a leading `'`).
- **Bounded resources.** History, alert log and exited-process lists have fixed caps, so memory use
  does not grow with session length. The number of tracked processes is capped as well.
- **Demo workload.** `dww-workload` creates one new file (`dww-workload-<pid>.tmp`, exclusive
  create, never overwrites) in the temporary directory or the directory you name, writes
  pseudo-random data, and deletes it.

## What it cannot protect against

- Counters are what the kernel reports; a process with the same user and enough rights could
  influence what it looks like (for example by renaming itself).
- Exported CSV files contain process names of your system. Treat them like any other system
  inventory before sharing.

## Reporting a vulnerability

Please report security issues privately through
[GitHub Security Advisories](https://github.com/jahau/disk-write-watch/security/advisories/new)
rather than in a public issue.
