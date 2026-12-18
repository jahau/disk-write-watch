# CSV export

All files are UTF-8, comma-separated, with CRLF line endings and a header row (RFC 4180). Text
fields are quoted when they contain a comma, quote or line break. A text field that starts with
`=`, `+`, `-`, `@`, tab or carriage return gets a leading `'`, so an exported process name cannot
run as a spreadsheet formula. Times are UTC in ISO 8601 with milliseconds. Empty cells mean "not
available on this platform" or "not readable", never zero.

Exports contain process names, PIDs, start identifiers and counters; nothing else is collected.

## Process summary (`Export CSV → Process summary…`)

One row per tracked process (running, exited or inaccessible), sorted by logical writes.

| Column | Meaning |
|---|---|
| `pid`, `start_id` | Process identity. `start_id` is the start time in clock ticks after boot (Linux) or the creation FILETIME (Windows); 0 if unknown. |
| `name` | Process name (never the command line). |
| `status` | `ok`, `access_denied` or `unavailable`. |
| `state` | `running` or `exited`. |
| `first_seen_utc`, `last_seen_utc` | First and last sample that included the process. |
| `session_logical_write_bytes`, `session_storage_write_bytes`, `session_cancelled_write_bytes` | Bytes since monitoring (or the process) started. Storage and cancelled: Linux only. |
| `session_logical_read_bytes`, `session_storage_read_bytes`, `session_write_operations` | Read counterparts and write calls. |
| `last_logical_write_rate_bps`, `last_storage_write_rate_bps` | Rate in the last interval, bytes per second. |
| `counter_resets` | How many times a counter went backwards. |

## Write history (`Export CSV → Write history…`)

One row per process and interval **with write activity** in the history still kept in memory;
idle intervals are left out.

`sample, time_utc, interval_seconds, pid, start_id, name, logical_write_bytes, storage_write_bytes,
logical_write_rate_bps, storage_write_rate_bps`

## Alerts (`Export CSV → Alerts…`)

`time_utc, sample, pid, start_id, name, alert, metric, bytes, rate_bps, seconds, message`

`alert` is `write volume` or `sustained write rate`; `metric` is `storage` or `logical`. `bytes` is
set for volume alerts, `rate_bps` (the lowest interval rate during the run) for rate alerts;
`seconds` is the window or the run length.
