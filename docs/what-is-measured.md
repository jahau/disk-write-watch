# What Disk Write Watch measures

Disk Write Watch reads cumulative per-process I/O counters that the operating system already keeps,
and turns them into per-interval deltas, rates and session totals. It does not install drivers,
trace system calls or ask the drive anything.

## Linux: `/proc/<pid>/io`

Documented in [proc_pid_io(5)](https://man7.org/linux/man-pages/man5/proc_pid_io.5.html) and the
kernel's [proc documentation](https://docs.kernel.org/filesystems/proc.html).

| Field | Shown as | Meaning |
|---|---|---|
| `write_bytes` | Storage-layer writes (default metric) | Bytes the kernel attributes to the process at the block layer, counted when it dirties page-cache pages of a disk-backed file. |
| `wchar` | Logical writes | Bytes passed to `write()`, `pwrite()`, `sendfile()` and similar calls, whatever the target: files, pipes, sockets, terminals. |
| `cancelled_write_bytes` | (CSV only) | Dirty page-cache data that was never written because the file was truncated or deleted first. |
| `rchar`, `read_bytes`, `syscw` | Logical reads, CSV | Read counterparts and the number of write calls. |

`write_bytes` is closer to "what reaches a device" than `wchar`, but it is still not a measurement
of physical writes: writes to tmpfs never count, data written and then deleted before writeback is
counted in `write_bytes` and again in `cancelled_write_bytes`, and the file system adds journal and
metadata writes that are not attributed to the process. Writes done by kernel threads on behalf of a
process (for example some network file systems) may be attributed elsewhere.

**Children are added to their parent when reaped.** When a parent collects an exited child with
`wait()`, Linux adds the child's I/O counters to the parent's `/proc/<pid>/io`. The parent's
counter then jumps by everything the child wrote, so the same bytes show up twice in the session:
once for the child while it ran, and once for the parent when it reaped the child. Shells, build
tools and service managers therefore look like heavy writers right after their children exit, and
totals across processes can double-count. The screenshots show this: `dww-screenshots` reaps
the demo workload and gets its 400 MiB, plus a volume alert. Telling these jumps apart from real
writes would take more than procfs provides (for example taskstats or eBPF); this is a known
limitation.

The process name is the kernel's `comm` field from `/proc/<pid>/stat` (at most 15 bytes); the start
time (field 22) makes the identity. `cmdline`, `environ`, `fd`, `maps` and `mem` are never read.

**Permissions.** `/proc/<pid>/io` is readable only when the reader may ptrace the process in
"read" mode: in practice your own processes. Root and processes with `CAP_SYS_PTRACE` can read
all. Disk Write Watch runs as a normal user and lists other processes as *Access denied*. With
`hidepid=` on `/proc`, other users' processes are not listed at all. A kernel without
`CONFIG_TASK_IO_ACCOUNTING` has no `io` file; the app says so.

## Windows: `GetProcessIoCounters`

Documented in [GetProcessIoCounters](https://learn.microsoft.com/windows/win32/api/winbase/nf-winbase-getprocessiocounters)
and [IO_COUNTERS](https://learn.microsoft.com/windows/win32/api/winnt/ns-winnt-io_counters).

| Field | Shown as | Meaning |
|---|---|---|
| `WriteTransferCount` | Logical writes (the only write metric on Windows) | Bytes transferred by the process's write operations of every kind: files, network, devices. Writes that only reach the file cache count; writes made later by the cache manager or by other services on the process's behalf do not. |
| `ReadTransferCount`, `WriteOperationCount` | Logical reads, CSV | Read counterpart and the number of write operations. |

Windows has no documented per-process counter of bytes that reached a disk, so the storage-layer
metric is not offered there. Processes are listed with `EnumProcesses`, opened once with
`PROCESS_QUERY_LIMITED_INFORMATION`, and identified by PID plus creation time
(`GetProcessTimes`). The name is the executable file name from `QueryFullProcessImageNameW`, or
from a Toolhelp snapshot for processes that cannot be opened. Command lines are never read.

**Permissions.** Without administrator rights, Windows refuses to open protected processes and
many processes of other accounts (System, services). They are listed as *Access denied* and retried
every ten samples. Disk Write Watch never asks for elevation.

## What it never claims

- **Not SSD wear.** None of these counters measures data physically written to flash. Write
  amplification inside the drive, file-system journaling and metadata, compression, deduplication,
  RAID and caching all happen below them. For drive wear use the drive's own SMART / NVMe health
  log (for example `smartctl -a`, "Percentage Used" and "Data Units Written").
- **Not complete.** Processes that start and exit between two samples are never seen. Inaccessible
  processes are not counted in totals.

## How the numbers are computed

- **Baseline.** Processes already running at the first sample start at 0: their earlier I/O is not
  counted. Processes that start later are counted from their start (their whole counter value is
  added in the interval in which they appear).
- **Identity.** A process is the pair (PID, start time). A reused PID is a new row; it never
  inherits another process's counters.
- **Resets.** If a counter of the same process instance goes backwards, that interval counts 0, the
  new value becomes the baseline and the reset is shown in the table and in the CSV summary.
- **Becoming readable.** A process that was inaccessible and becomes readable starts from a
  baseline, so a permission change cannot create a spike.
- **Exited processes** keep their totals for the session; at most 256 exited processes are kept
  (oldest dropped first).
- **Bounded history.** The timeline and each process's history keep the last *N* samples (3600 by
  default, configurable from 60 to 86400). Per process, only intervals with writes are stored.
- **Alerts.** *Volume*: bytes written by one process within the last *W* minutes (intervals that
  ended within the window; 0 = whole session) reach the threshold. *Sustained rate*: every interval
  for at least *D* seconds was at or above the rate. Each alert fires once per episode and re-arms
  when the condition clears. Alerts never act on a process.
