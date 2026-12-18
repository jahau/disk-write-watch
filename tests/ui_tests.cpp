// UI tests: the real main window driven by scripted collectors on Qt's offscreen platform.
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTableView>
#include <QTemporaryDir>

#include <memory>

#include "chart_widget.hpp"
#include "harness.hpp"
#include "main_window.hpp"
#include "process_table_model.hpp"

using namespace dww;
using dwwui::MainWindow;

namespace {

constexpr std::uint64_t MiB = 1024ull * 1024;

ProcessSample proc(std::uint64_t pid, const std::string& name, std::uint64_t written,
                   std::optional<std::uint64_t> storage = std::nullopt, SampleStatus status = SampleStatus::Ok) {
    ProcessSample s;
    s.key = {pid, pid * 10};
    s.name = name;
    s.status = status;
    if (status == SampleStatus::Ok) {
        s.counters.logical_write_bytes = written;
        s.counters.storage_write_bytes = storage;
        s.counters.logical_read_bytes = 0;
    }
    return s;
}

Snapshot snap(double t, std::vector<ProcessSample> ps) {
    Snapshot s;
    s.steady_seconds = t;
    s.wall_ms = 1'700'000'000'000 + static_cast<std::int64_t>(t * 1000);
    s.processes = std::move(ps);
    return s;
}

CollectorInfo windows_like() {
    CollectorInfo i;
    i.name = "Scripted Windows-like";
    i.has_logical_writes = true;
    i.logical_write_label = "WriteTransferCount";
    i.access_denied_hint = "Only administrators can read these.";
    return i;
}

std::unique_ptr<MainWindow> window_with(std::unique_ptr<ScriptedCollector> c, dwwui::Settings s = {}) {
    auto w = std::make_unique<MainWindow>(std::move(c), s);
    w->resize(1000, 700);
    w->show();
    return w;
}

}  // namespace

TEST(window_lists_processes_and_sorts_by_writes) {
    auto c = std::make_unique<ScriptedCollector>(scripted_linux_like_info());
    c->push(snap(0, {proc(1, "idle", 0, 0), proc(2, "postgres", 0, 0), proc(3, "rsync", 0, 0)}));
    c->push(snap(1, {proc(1, "idle", 0, 0), proc(2, "postgres", 5 * MiB, 4 * MiB), proc(3, "rsync", 50 * MiB, 48 * MiB)}));
    auto w = window_with(std::move(c));
    w->sampleNow();
    w->sampleNow();
    CHECK(w->metric() == WriteMetric::Storage);  // default where available
    CHECK_EQ(w->filterModel()->rowCount(), 3);
    const QString top = w->filterModel()->index(0, dwwui::ProcessTableModel::Name).data().toString();
    CHECK(top == QStringLiteral("rsync"));
    const QString session = w->filterModel()->index(0, dwwui::ProcessTableModel::SessionWrites).data().toString();
    CHECK(session == QStringLiteral("48.0 MiB"));
    CHECK(w->statusText().contains(QStringLiteral("sample 2")));

    w->setFilterText(QStringLiteral("POST"));
    CHECK_EQ(w->filterModel()->rowCount(), 1);
    w->setFilterText(QStringLiteral("3"));  // PID
    CHECK_EQ(w->filterModel()->rowCount(), 1);
    w->setFilterText(QString());
    CHECK_EQ(w->filterModel()->rowCount(), 3);

    w->setMetric(WriteMetric::Logical);
    CHECK(w->filterModel()->index(0, dwwui::ProcessTableModel::SessionWrites).data().toString() ==
          QStringLiteral("50.0 MiB"));
}

TEST(window_charts_selected_process_and_totals) {
    auto c = std::make_unique<ScriptedCollector>(scripted_linux_like_info());
    std::uint64_t v = 0;
    for (int i = 0; i < 10; ++i) {
        c->push(snap(i, {proc(7, "writer", v, v), proc(8, "other", 0, 0)}));
        v += 2 * MiB;
    }
    auto w = window_with(std::move(c));
    for (int i = 0; i < 10; ++i) w->sampleNow();
    CHECK_EQ(w->rateChart()->pointCount(), 10u);
    CHECK(w->selectProcess(7));
    CHECK_EQ(w->rateChart()->pointCount(), 10u);
    CHECK(w->rateChart()->latestValue() > 1.9 * MiB);
    CHECK(w->cumulativeChart()->latestValue() > 17.9 * MiB);
    CHECK(w->rateChart()->accessibleDescription().contains(QStringLiteral("Latest")));
    CHECK(w->selectProcess(8));
    CHECK(w->cumulativeChart()->latestValue() == 0.0);
}

TEST(window_shows_alerts_and_highlights_rows) {
    dwwui::Settings s;
    s.alerts.volume_bytes = 10 * MiB;
    s.alerts.volume_window_seconds = 0;
    s.alerts.rate_enabled = false;
    auto c = std::make_unique<ScriptedCollector>(scripted_linux_like_info());
    c->push(snap(0, {proc(1, "big", 0, 0)}));
    c->push(snap(1, {proc(1, "big", 20 * MiB, 20 * MiB)}));
    auto w = window_with(std::move(c), s);
    w->sampleNow();
    CHECK_EQ(w->alertRows(), 0);
    w->sampleNow();
    CHECK_EQ(w->alertRows(), 1);
    const QModelIndex idx = w->filterModel()->index(0, dwwui::ProcessTableModel::Alerts);
    CHECK(idx.data().toString() == QStringLiteral("volume"));
    CHECK(idx.data(Qt::BackgroundRole).isValid());
}

TEST(window_explains_inaccessible_processes) {
    auto c = std::make_unique<ScriptedCollector>(windows_like());
    c->push(snap(0, {proc(4, "System", 0, std::nullopt, SampleStatus::AccessDenied), proc(9, "me.exe", 0)}));
    auto w = window_with(std::move(c));
    w->sampleNow();
    CHECK(w->metric() == WriteMetric::Logical);
    CHECK(w->bannerText().contains(QStringLiteral("1 of 2 processes cannot be read")));
    CHECK(w->bannerText().contains(QStringLiteral("Only administrators")));
    CHECK_EQ(w->filterModel()->rowCount(), 1);  // inaccessible hidden by default
    w->setShowInaccessible(true);
    CHECK_EQ(w->filterModel()->rowCount(), 2);
    bool found = false;
    for (int r = 0; r < 2; ++r) {
        if (w->filterModel()->index(r, dwwui::ProcessTableModel::Status).data().toString() ==
            QStringLiteral("Access denied")) {
            found = true;
        }
    }
    CHECK(found);
    CHECK(w->filterModel()->index(0, dwwui::ProcessTableModel::StorageWrites).data().toString() ==
          QStringLiteral("n/a"));
}

TEST(window_explains_unsupported_platform) {
    auto w = std::make_unique<MainWindow>(std::make_unique<UnsupportedCollector>("macOS"), dwwui::Settings{});
    w->show();
    w->sampleNow();
    CHECK(w->bannerText().contains(QStringLiteral("not implemented for macOS")));
    CHECK(w->statusText().contains(QStringLiteral("Unsupported")));
    CHECK_EQ(w->filterModel()->rowCount(), 0);
}

TEST(window_exports_csv_and_clears_session) {
    auto c = std::make_unique<ScriptedCollector>(scripted_linux_like_info());
    c->push(snap(0, {proc(1, "a", 0, 0)}));
    c->push(snap(1, {proc(1, "a", 3 * MiB, 1 * MiB)}));
    auto w = window_with(std::move(c));
    w->sampleNow();
    w->sampleNow();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("history.csv"));
    QString error;
    CHECK(w->exportCsv(dwwui::CsvExport::History, path, &error));
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray data = f.readAll();
    CHECK(data.startsWith("sample,time_utc,"));
    CHECK(data.contains(",1,10,a,3145728,1048576,"));
    CHECK(!w->exportCsv(dwwui::CsvExport::Summary, dir.filePath(QStringLiteral("missing/dir/x.csv")), &error));

    w->clearSession();
    CHECK_EQ(w->tracker().sample_count(), 0u);
    CHECK_EQ(w->filterModel()->rowCount(), 0);
}

TEST(window_keeps_selection_when_rows_change) {
    auto c = std::make_unique<ScriptedCollector>(scripted_linux_like_info());
    c->push(snap(0, {proc(1, "a", 0, 0), proc(2, "b", 0, 0)}));
    c->push(snap(1, {proc(1, "a", 1 * MiB, 1 * MiB), proc(2, "b", 0, 0), proc(3, "c", 9 * MiB, 9 * MiB)}));
    auto w = window_with(std::move(c));
    w->sampleNow();
    CHECK(w->selectProcess(1));
    w->sampleNow();  // a new row sorts above the selected one
    const QModelIndexList rows = w->table()->selectionModel()->selectedRows();
    REQUIRE(rows.size() == 1);
    CHECK(rows.first().data().toString() == QStringLiteral("a"));
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    return harness::run_all(argc > 1 ? argv[1] : "");
}
