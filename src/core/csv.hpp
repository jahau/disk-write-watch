#pragma once

#include <ostream>
#include <string>
#include <string_view>

#include "alerts.hpp"
#include "tracker.hpp"

namespace dww {

// RFC 4180 field: quoted when it contains a comma, quote or line break. Text fields that start
// with a character a spreadsheet would treat as a formula (= + - @ tab CR) get a leading
// apostrophe, so an exported process name cannot run a formula when the file is opened.
std::string csv_text(std::string_view value);

// One row per tracked process with session totals. Columns: see docs/csv-format.md.
void write_summary_csv(std::ostream& out, const ProcessTracker& tracker);

// One row per process and sampling interval with write activity (idle intervals are omitted),
// for the history that is still kept in memory.
void write_history_csv(std::ostream& out, const ProcessTracker& tracker);

// One row per alert in the in-memory alert log.
void write_alerts_csv(std::ostream& out, const AlertEngine& alerts);

}  // namespace dww
