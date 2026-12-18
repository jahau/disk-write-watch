# Changelog

All notable changes are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- Core library without UI or OS dependencies: per-process deltas and rates from cumulative
  counters, identity by PID and start time (PID reuse), counter-reset handling, exited-process
  tracking, bounded session history, volume and sustained-rate alerts with re-arming, CSV export
  (summary, history, alerts) with formula neutralisation.
- Linux adapter reading `/proc/<pid>/stat` and `/proc/<pid>/io` (storage-layer `write_bytes` and
  logical `wchar`), with clear access-denied and no-accounting handling.
- Windows adapter using `EnumProcesses`, query-only handles, `GetProcessTimes` and
  `GetProcessIoCounters` (logical `WriteTransferCount`).
- Qt 6 Widgets desktop app: sortable, filterable process table; write-rate and cumulative charts
  painted with `QPainter`; alert list and alert rules; configurable sampling interval, write metric
  and history length; permission and unsupported-platform notices; own CPU and memory overhead in
  the status bar.
- `dww-workload` demo workload, `dww-overhead` benchmark, `dww-screenshots` capture tool.
- Tests: core unit tests, fake `/proc` trees, real-adapter checks, UI tests with scripted
  collectors, and an acceptance test that detects the demo workload on the real system. CI on
  Ubuntu and Windows, plus ASan/UBSan.
