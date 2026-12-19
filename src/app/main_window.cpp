#include "main_window.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <sstream>

#include "chart_widget.hpp"
#include "csv.hpp"
#include "format.hpp"
#include "process_table_model.hpp"
#include "self_usage.hpp"

namespace dwwui {

namespace {

constexpr double MiB = 1024.0 * 1024.0;

QString qs(const std::string& s) { return QString::fromStdString(s); }

double steady_now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

MainWindow::MainWindow(std::unique_ptr<dww::IoCollector> collector, Settings settings, QWidget* parent)
    : QMainWindow(parent), collector_(std::move(collector)) {
    info_ = collector_->info();
    interval_ms_ = qBound(250, settings.interval_ms, 60000);
    dww::TrackerConfig tc;
    tc.history_samples = qBound<std::size_t>(60, settings.history_samples, 86400);
    tracker_ = dww::ProcessTracker(tc);

    if (settings.metric == dww::WriteMetric::Storage && info_.has_storage_writes) {
        metric_ = dww::WriteMetric::Storage;
    } else if (settings.metric == dww::WriteMetric::Logical && info_.has_logical_writes) {
        metric_ = dww::WriteMetric::Logical;
    } else {
        metric_ = info_.has_storage_writes ? dww::WriteMetric::Storage : dww::WriteMetric::Logical;
    }
    settings.alerts.metric = metric_;
    alerts_ = dww::AlertEngine(settings.alerts);

    setWindowTitle(tr("Disk Write Watch"));
    buildUi();

    timer_ = new QTimer(this);
    timer_->setInterval(interval_ms_);
    connect(timer_, &QTimer::timeout, this, &MainWindow::sampleNow);

    dww::UpdateResult none;
    updateBanner(none);
    updateStatus(none, 0);
    updateCharts();
}

MainWindow::~MainWindow() = default;

void MainWindow::buildUi() {
    buildToolbar();

    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(8, 8, 8, 4);

    banner_ = new QLabel(central);
    banner_->setWordWrap(true);
    banner_->setTextFormat(Qt::PlainText);  // shows error text and process data: never rich text
    banner_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    banner_->setAccessibleName(tr("Notice"));
    banner_->hide();
    layout->addWidget(banner_);

    auto* filter_row = new QHBoxLayout();
    filter_edit_ = new QLineEdit(central);
    filter_edit_->setPlaceholderText(tr("Filter by process name or PID"));
    filter_edit_->setClearButtonEnabled(true);
    filter_edit_->setAccessibleName(tr("Filter processes"));
    show_exited_ = new QCheckBox(tr("Show exited"), central);
    show_exited_->setChecked(true);
    show_inaccessible_ = new QCheckBox(tr("Show inaccessible"), central);
    show_inaccessible_->setToolTip(tr("Processes whose counters this user may not read"));
    filter_row->addWidget(filter_edit_, 1);
    filter_row->addWidget(show_exited_);
    filter_row->addWidget(show_inaccessible_);
    layout->addLayout(filter_row);

    model_ = new ProcessTableModel(this);
    proxy_ = new ProcessFilterModel(this);
    proxy_->setSourceModel(model_);
    connect(filter_edit_, &QLineEdit::textChanged, proxy_, &ProcessFilterModel::setText);
    connect(show_exited_, &QCheckBox::toggled, proxy_, &ProcessFilterModel::setShowExited);
    connect(show_inaccessible_, &QCheckBox::toggled, proxy_, &ProcessFilterModel::setShowInaccessible);

    auto* splitter = new QSplitter(Qt::Vertical, central);
    table_ = new QTableView(splitter);
    table_->setModel(proxy_);
    table_->setAccessibleName(tr("Processes"));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->setSortingEnabled(true);
    table_->sortByColumn(ProcessTableModel::SessionWrites, Qt::DescendingOrder);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 8);
    table_->setWordWrap(false);
    QHeaderView* header = table_->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(ProcessTableModel::Name, QHeaderView::Stretch);
    header->setMinimumSectionSize(40);
    // Wide enough for the header (plus the sort arrow) and for typical values.
    const QFontMetrics fm = table_->fontMetrics();
    const QFontMetrics header_fm(header->font());
    auto fit = [&](int column, const QString& sample) {
        const QString title = model_->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
        table_->setColumnWidth(column, std::max(fm.horizontalAdvance(sample) + 20, header_fm.horizontalAdvance(title) + 32));
    };
    fit(ProcessTableModel::Pid, QStringLiteral("9999999"));
    fit(ProcessTableModel::Status, QStringLiteral("Running (counter reset)"));
    for (int c = ProcessTableModel::Rate; c < ProcessTableModel::Alerts; ++c) fit(c, QStringLiteral("999.9 MiB/s"));
    fit(ProcessTableModel::Alerts, QStringLiteral("volume, rate"));
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { updateCharts(); });

    tabs_ = new QTabWidget(splitter);

    auto* charts = new QWidget(tabs_);
    auto* charts_layout = new QVBoxLayout(charts);
    chart_caption_ = new QLabel(charts);
    chart_caption_->setWordWrap(true);
    chart_caption_->setTextFormat(Qt::PlainText);  // contains a process name
    rate_chart_ = new ChartWidget(tr("Write rate"), charts);
    rate_chart_->setValueFormatter([](double v) { return qs(dww::format_rate(v)); });
    cumulative_chart_ = new ChartWidget(tr("Written (cumulative)"), charts);
    charts_layout->addWidget(chart_caption_);
    charts_layout->addWidget(rate_chart_, 1);
    charts_layout->addWidget(cumulative_chart_, 1);
    tabs_->addTab(charts, tr("Charts"));

    alert_list_ = new QTreeWidget(tabs_);
    alert_list_->setAccessibleName(tr("Alerts"));
    alert_list_->setRootIsDecorated(false);
    alert_list_->setAlternatingRowColors(true);
    alert_list_->setHeaderLabels({tr("Time"), tr("Process"), tr("PID"), tr("Alert"), tr("Details")});
    alert_list_->header()->setStretchLastSection(true);
    alert_list_->setColumnWidth(0, 90);
    alert_list_->setColumnWidth(1, 160);
    alert_list_->setColumnWidth(2, 70);
    alert_list_->setColumnWidth(3, 150);
    tabs_->addTab(alert_list_, tr("Alerts"));
    tabs_->addTab(buildAlertRulesTab(), tr("Alert rules"));
    tabs_->addTab(buildAboutTab(), tr("About the numbers"));

    splitter->addWidget(table_);
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter, 1);
    setCentralWidget(central);

    status_label_ = new QLabel(this);
    overhead_label_ = new QLabel(this);
    overhead_label_->setToolTip(tr("Resources used by Disk Write Watch itself, read from its own process counters"));
    statusBar()->addWidget(status_label_, 1);
    statusBar()->addPermanentWidget(overhead_label_);
}

void MainWindow::buildToolbar() {
    QToolBar* tb = addToolBar(tr("Main"));
    tb->setObjectName(QStringLiteral("main-toolbar"));
    tb->setMovable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextOnly);

    pause_action_ = tb->addAction(tr("Pause"));
    pause_action_->setCheckable(true);
    pause_action_->setToolTip(tr("Pause or resume sampling"));
    connect(pause_action_, &QAction::toggled, this, [this](bool paused) { setSamplingActive(!paused); });
    tb->addSeparator();

    auto* interval_label = new QLabel(tr(" Sample every "), tb);
    interval_spin_ = new QDoubleSpinBox(tb);
    interval_spin_->setRange(0.25, 60.0);
    interval_spin_->setSingleStep(0.25);
    interval_spin_->setDecimals(2);
    interval_spin_->setSuffix(tr(" s"));
    interval_spin_->setValue(interval_ms_ / 1000.0);
    interval_spin_->setAccessibleName(tr("Sampling interval in seconds"));
    interval_label->setBuddy(interval_spin_);
    tb->addWidget(interval_label);
    tb->addWidget(interval_spin_);
    connect(interval_spin_, &QDoubleSpinBox::valueChanged, this, [this] { applyInterval(); });
    tb->addSeparator();

    auto* metric_label = new QLabel(tr(" Write metric "), tb);
    metric_combo_ = new QComboBox(tb);
    metric_combo_->setAccessibleName(tr("Write metric"));
    if (info_.has_storage_writes) {
        metric_combo_->addItem(tr("Storage-layer writes (%1)").arg(qs(info_.storage_write_label)),
                               static_cast<int>(dww::WriteMetric::Storage));
    }
    if (info_.has_logical_writes) {
        metric_combo_->addItem(tr("Logical writes (%1)").arg(qs(info_.logical_write_label)),
                               static_cast<int>(dww::WriteMetric::Logical));
    }
    metric_combo_->setCurrentIndex(qMax(0, metric_combo_->findData(static_cast<int>(metric_))));
    metric_combo_->setToolTip(tr("Which per-process counter the table, charts and alerts use. "
                                 "See \"About the numbers\"."));
    metric_combo_->setEnabled(metric_combo_->count() > 1);
    metric_label->setBuddy(metric_combo_);
    tb->addWidget(metric_label);
    tb->addWidget(metric_combo_);
    connect(metric_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
        setMetric(static_cast<dww::WriteMetric>(metric_combo_->currentData().toInt()));
    });
    tb->addSeparator();

    auto* export_button = new QToolButton(tb);
    export_button->setText(tr("Export CSV"));
    export_button->setPopupMode(QToolButton::InstantPopup);
    auto* export_menu = new QMenu(export_button);
    connect(export_menu->addAction(tr("Process summary…")), &QAction::triggered, this,
            [this] { exportWithDialog(CsvExport::Summary); });
    connect(export_menu->addAction(tr("Write history…")), &QAction::triggered, this,
            [this] { exportWithDialog(CsvExport::History); });
    connect(export_menu->addAction(tr("Alerts…")), &QAction::triggered, this,
            [this] { exportWithDialog(CsvExport::Alerts); });
    export_button->setMenu(export_menu);
    tb->addWidget(export_button);

    QAction* clear = tb->addAction(tr("Clear session"));
    clear->setToolTip(tr("Forget all totals, history and alerts and start a new session"));
    connect(clear, &QAction::triggered, this, &MainWindow::clearSession);
}

QWidget* MainWindow::buildAlertRulesTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    const dww::AlertConfig& c = alerts_.config();

    auto* volume = new QGroupBox(tr("Write volume"), page);
    auto* vform = new QFormLayout(volume);
    volume_enabled_ = new QCheckBox(tr("Alert when a process writes at least"), volume);
    volume_enabled_->setChecked(c.volume_enabled);
    volume_mib_ = new QDoubleSpinBox(volume);
    volume_mib_->setRange(1, 10 * 1024 * 1024);
    volume_mib_->setDecimals(0);
    volume_mib_->setSuffix(tr(" MiB"));
    volume_mib_->setValue(static_cast<double>(c.volume_bytes) / MiB);
    volume_mib_->setAccessibleName(tr("Volume threshold in MiB"));
    volume_minutes_ = new QDoubleSpinBox(volume);
    volume_minutes_->setRange(0, 24 * 60);
    volume_minutes_->setDecimals(1);
    volume_minutes_->setSuffix(tr(" min"));
    volume_minutes_->setSpecialValueText(tr("whole session"));
    volume_minutes_->setValue(c.volume_window_seconds / 60.0);
    volume_minutes_->setAccessibleName(tr("Volume window in minutes, 0 for the whole session"));
    vform->addRow(volume_enabled_, volume_mib_);
    vform->addRow(tr("within"), volume_minutes_);

    auto* rate = new QGroupBox(tr("Sustained write rate"), page);
    auto* rform = new QFormLayout(rate);
    rate_enabled_ = new QCheckBox(tr("Alert when a process writes at least"), rate);
    rate_enabled_->setChecked(c.rate_enabled);
    rate_mib_ = new QDoubleSpinBox(rate);
    rate_mib_->setRange(0.1, 100000);
    rate_mib_->setDecimals(1);
    rate_mib_->setSuffix(tr(" MiB/s"));
    rate_mib_->setValue(c.rate_bytes_per_second / MiB);
    rate_mib_->setAccessibleName(tr("Rate threshold in MiB per second"));
    rate_seconds_ = new QDoubleSpinBox(rate);
    rate_seconds_->setRange(0, 24 * 3600);
    rate_seconds_->setDecimals(0);
    rate_seconds_->setSuffix(tr(" s"));
    rate_seconds_->setValue(c.rate_duration_seconds);
    rate_seconds_->setAccessibleName(tr("Minimum duration in seconds"));
    rform->addRow(rate_enabled_, rate_mib_);
    rform->addRow(tr("for at least"), rate_seconds_);

    auto* history = new QGroupBox(tr("Session history"), page);
    auto* hform = new QFormLayout(history);
    history_spin_ = new QSpinBox(history);
    history_spin_->setRange(60, 86400);
    history_spin_->setSuffix(tr(" samples"));
    history_spin_->setValue(static_cast<int>(tracker_.config().history_samples));
    history_spin_->setAccessibleName(tr("Number of samples kept in the history"));
    hform->addRow(tr("Keep the last"), history_spin_);

    auto* note = new QLabel(tr("Alerts only notify: they are listed, highlighted in the table and flash the window. "
                               "Disk Write Watch never stops, suspends or changes a process. Each alert fires once "
                               "per episode and re-arms when the condition has cleared. The history is bounded: "
                               "older samples are dropped, so memory use does not grow with session length."),
                            page);
    note->setWordWrap(true);

    auto* row = new QHBoxLayout();
    row->addWidget(volume);
    row->addWidget(rate);
    row->addWidget(history);
    layout->addLayout(row);
    layout->addWidget(note);
    layout->addStretch(1);

    for (QDoubleSpinBox* s : {volume_mib_, volume_minutes_, rate_mib_, rate_seconds_}) {
        connect(s, &QDoubleSpinBox::valueChanged, this, [this] { applyAlertRules(); });
    }
    for (QCheckBox* b : {volume_enabled_, rate_enabled_}) {
        connect(b, &QCheckBox::toggled, this, [this] { applyAlertRules(); });
    }
    connect(history_spin_, &QSpinBox::valueChanged, this, [this](int v) {
        tracker_.set_history_samples(static_cast<std::size_t>(v));
        updateCharts();
    });
    return page;
}

QWidget* MainWindow::buildAboutTab() {
    auto* browser = new QTextBrowser(this);
    browser->setOpenExternalLinks(false);
    browser->setAccessibleName(tr("About the numbers"));
    QString html;
    html += QStringLiteral("<p><b>%1</b>: %2</p>").arg(tr("Data source").toHtmlEscaped(), qs(info_.name).toHtmlEscaped());
    if (!info_.message.empty()) html += QStringLiteral("<p>%1</p>").arg(qs(info_.message).toHtmlEscaped());
    html += QStringLiteral("<p>%1</p>")
                .arg(tr("Disk Write Watch shows per-process I/O counters reported by the operating system. "
                        "It does not measure physical writes to an SSD or its wear: file system journaling, "
                        "metadata, write amplification inside the drive, compression and caching all happen "
                        "below these counters. For drive wear, use the drive's own SMART/NVMe health data.")
                         .toHtmlEscaped());
    html += QStringLiteral("<p>%1</p>")
                .arg(tr("Writes are counted from the moment monitoring starts. Processes that start later are "
                        "counted from their start. A counter that goes backwards is treated as a reset and that "
                        "interval counts as zero. A process is identified by its PID and start time, so a "
                        "reused PID is a new row. Processes that start and exit between two samples are not "
                        "seen.")
                         .toHtmlEscaped());
    if (!info_.access_denied_hint.empty()) {
        html += QStringLiteral("<p>%1</p>").arg(qs(info_.access_denied_hint).toHtmlEscaped());
    }
    html += QStringLiteral("<p>%1</p>")
                .arg(tr("Privacy: only process names, IDs, start times and I/O counters are read. Command lines, "
                        "environment, open files and file contents are never read. Nothing is sent over the "
                        "network; data stays in memory until you export it.")
                         .toHtmlEscaped());
    html += QStringLiteral("<p>%1</p>")
                .arg(tr("Disk Write Watch %1 (MIT licence). Uses Qt %2 under the GNU Lesser General Public "
                        "License version 3.")
                         .arg(QStringLiteral(DWW_VERSION), QString::fromLatin1(qVersion()))
                         .toHtmlEscaped());
    browser->setHtml(html);
    return browser;
}

Settings MainWindow::settings() const {
    Settings s;
    s.interval_ms = interval_ms_;
    s.metric = metric_;
    s.history_samples = tracker_.config().history_samples;
    s.alerts = alerts_.config();
    return s;
}

void MainWindow::setSamplingActive(bool active) {
    if (active) {
        if (!timer_->isActive()) {
            timer_->start();
            if (tracker_.sample_count() == 0) QTimer::singleShot(0, this, &MainWindow::sampleNow);
        }
    } else {
        timer_->stop();
    }
    if (pause_action_->isChecked() == active) {
        const QSignalBlocker block(pause_action_);
        pause_action_->setChecked(!active);
    }
    updateStatus(last_result_, sample_ms_avg_);
}

bool MainWindow::samplingActive() const { return timer_->isActive(); }

void MainWindow::applyInterval() {
    interval_ms_ = static_cast<int>(interval_spin_->value() * 1000.0);
    timer_->setInterval(interval_ms_);
}

void MainWindow::applyAlertRules() {
    dww::AlertConfig c = alerts_.config();
    c.metric = metric_;
    c.volume_enabled = volume_enabled_->isChecked();
    c.volume_bytes = static_cast<std::uint64_t>(volume_mib_->value() * MiB);
    c.volume_window_seconds = volume_minutes_->value() * 60.0;
    c.rate_enabled = rate_enabled_->isChecked();
    c.rate_bytes_per_second = rate_mib_->value() * MiB;
    c.rate_duration_seconds = rate_seconds_->value();
    alerts_.set_config(c);
    refreshViews();
}

void MainWindow::setMetric(dww::WriteMetric metric) {
    if (metric == dww::WriteMetric::Storage && !info_.has_storage_writes) return;
    metric_ = metric;
    const int idx = metric_combo_->findData(static_cast<int>(metric));
    if (idx >= 0 && idx != metric_combo_->currentIndex()) {
        const QSignalBlocker block(metric_combo_);
        metric_combo_->setCurrentIndex(idx);
    }
    applyAlertRules();
}

void MainWindow::sampleNow() {
    QElapsedTimer t;
    t.start();
    const dww::Snapshot snap = collector_->collect();
    const dww::UpdateResult result = tracker_.update(snap);
    const std::vector<dww::AlertEvent> fired = alerts_.evaluate(tracker_);
    const double ms = static_cast<double>(t.nsecsElapsed()) / 1e6;
    sample_ms_avg_ = sample_ms_avg_ <= 0 ? ms : sample_ms_avg_ * 0.8 + ms * 0.2;
    last_result_ = result;

    appendAlerts(fired);
    refreshViews();
    updateBanner(result);
    updateStatus(result, sample_ms_avg_);
}

void MainWindow::refreshViews() {
    model_->refresh(tracker_, alerts_, metric_, info_.has_storage_writes);
    updateCharts();
}

std::optional<dww::ProcessKey> MainWindow::selectedKey() const {
    const QModelIndexList rows = table_->selectionModel()->selectedRows();
    if (rows.isEmpty()) return std::nullopt;
    return model_->keyAt(proxy_->mapToSource(rows.first()).row());
}

void MainWindow::updateCharts() {
    const auto& tl = tracker_.timeline();
    const QString metric_name = metric_ == dww::WriteMetric::Storage
                                    ? tr("storage-layer writes (%1)").arg(qs(info_.storage_write_label))
                                    : tr("logical writes (%1)").arg(qs(info_.logical_write_label));
    if (tl.empty()) {
        rate_chart_->setSeries({}, 60);
        cumulative_chart_->setSeries({}, 60);
        rate_chart_->setThreshold(std::nullopt);
        chart_caption_->setText(tr("Waiting for the first samples. Charts show %1.").arg(metric_name));
        return;
    }
    const double latest = tl.back().steady_seconds;
    const double span = std::max(10.0, latest - tl.front().steady_seconds);
    std::vector<QPointF> rate_points, cumulative_points;
    rate_points.reserve(tl.size());
    cumulative_points.reserve(tl.size());

    const auto key = selectedKey();
    const dww::TrackedProcess* p = key ? tracker_.find(*key) : nullptr;
    if (p != nullptr) {
        const auto& h = p->history;
        std::size_t hi = 0;
        while (hi < h.size() && h[hi].sample < tl.front().index) ++hi;
        std::uint64_t retained = 0;
        for (std::size_t i = hi; i < h.size(); ++i) {
            retained += metric_ == dww::WriteMetric::Storage ? h[i].storage_write : h[i].logical_write;
        }
        const std::uint64_t total = p->session_write(metric_);
        double cumulative = static_cast<double>(total >= retained ? total - retained : 0);
        for (std::size_t i = 0; i < tl.size(); ++i) {
            const dww::SampleInfo& s = tl[i];
            if (s.index < p->first_sample || s.index > p->last_sample) continue;
            std::uint64_t delta = 0;
            if (hi < h.size() && h[hi].sample == s.index) {
                delta = metric_ == dww::WriteMetric::Storage ? h[hi].storage_write : h[hi].logical_write;
                ++hi;
            }
            cumulative += static_cast<double>(delta);
            const double x = s.steady_seconds - latest;
            rate_points.emplace_back(x, s.interval_seconds > 0 ? static_cast<double>(delta) / s.interval_seconds : 0.0);
            cumulative_points.emplace_back(x, cumulative);
        }
        QString state;
        if (p->status != dww::SampleStatus::Ok) {
            state = tr(" — counters not readable");
        } else if (p->state == dww::ProcessState::Exited) {
            state = tr(" — exited");
        }
        chart_caption_->setText(tr("%1 (PID %2)%3. Charts show %4 since monitoring started.")
                                    .arg(qs(p->name))
                                    .arg(p->key.pid)
                                    .arg(state, metric_name));
        if (alerts_.config().rate_enabled) {
            rate_chart_->setThreshold(alerts_.config().rate_bytes_per_second,
                                      tr("rate alert threshold %1").arg(qs(dww::format_rate(alerts_.config().rate_bytes_per_second))));
        } else {
            rate_chart_->setThreshold(std::nullopt);
        }
    } else {
        std::uint64_t retained = 0;
        for (std::size_t i = 0; i < tl.size(); ++i) {
            retained += metric_ == dww::WriteMetric::Storage ? tl[i].storage_write : tl[i].logical_write;
        }
        const std::uint64_t total = tracker_.session_write(metric_);
        double cumulative = static_cast<double>(total >= retained ? total - retained : 0);
        for (std::size_t i = 0; i < tl.size(); ++i) {
            const dww::SampleInfo& s = tl[i];
            const std::uint64_t delta = metric_ == dww::WriteMetric::Storage ? s.storage_write : s.logical_write;
            cumulative += static_cast<double>(delta);
            const double x = s.steady_seconds - latest;
            rate_points.emplace_back(x, s.interval_seconds > 0 ? static_cast<double>(delta) / s.interval_seconds : 0.0);
            cumulative_points.emplace_back(x, cumulative);
        }
        chart_caption_->setText(
            tr("All readable processes together. Select a process in the table to chart it. Charts show %1.")
                .arg(metric_name));
        rate_chart_->setThreshold(std::nullopt);
    }
    rate_chart_->setSeries(std::move(rate_points), span);
    cumulative_chart_->setSeries(std::move(cumulative_points), span);
}

void MainWindow::updateBanner(const dww::UpdateResult& r) {
    QString text;
    bool warning = true;
    if (!info_.supported) {
        text = qs(info_.message);
    } else if (!r.error.empty()) {
        text = tr("Could not read the process list: %1").arg(qs(r.error));
    } else if (r.sample > 0 && r.readable == 0 && r.unavailable > 0) {
        text = tr("This system exposes no per-process I/O counters. On Linux this needs a kernel built with "
                  "task I/O accounting (CONFIG_TASK_IO_ACCOUNTING).");
    } else if (r.access_denied > 0) {
        warning = false;
        text = tr("%1 of %2 processes cannot be read by this user. %3")
                   .arg(r.access_denied)
                   .arg(r.readable + r.access_denied + r.unavailable)
                   .arg(qs(info_.access_denied_hint));
    }
    banner_->setText(text);
    banner_->setVisible(!text.isEmpty());
    banner_->setStyleSheet(warning ? QStringLiteral("QLabel { background: rgba(245, 158, 11, 0.20); border: 1px solid "
                                                    "rgba(217, 119, 6, 0.8); border-radius: 4px; padding: 6px; }")
                                   : QStringLiteral("QLabel { background: rgba(59, 130, 246, 0.12); border: 1px solid "
                                                    "rgba(59, 130, 246, 0.5); border-radius: 4px; padding: 6px; }"));
}

void MainWindow::updateStatus(const dww::UpdateResult& r, double sample_ms) {
    QString text;
    if (!info_.supported) {
        text = tr("Unsupported platform: nothing is sampled.");
    } else if (tracker_.sample_count() == 0) {
        text = samplingActive() ? tr("Starting…") : tr("Paused. No samples yet.");
    } else {
        text = tr("%1 · sample %2 every %3 · %4 processes (%5 readable) · session total %6")
                   .arg(samplingActive() ? tr("Sampling") : tr("Paused"))
                   .arg(tracker_.sample_count())
                   .arg(qs(dww::format_duration(interval_ms_ / 1000.0)))
                   .arg(r.readable + r.access_denied + r.unavailable)
                   .arg(r.readable)
                   .arg(qs(dww::format_bytes(tracker_.session_write(metric_))));
        if (r.resets > 0) text += tr(" · %1 counter reset(s) in the last sample").arg(r.resets);
    }
    status_label_->setText(text);

    const auto usage = dww::read_self_usage();
    if (usage) {
        const double now = steady_now();
        if (last_cpu_seconds_ < 0) {
            last_cpu_seconds_ = usage->cpu_seconds;
            last_cpu_wall_ = now;
        } else if (now - last_cpu_wall_ >= 2.0) {
            cpu_percent_ = 100.0 * (usage->cpu_seconds - last_cpu_seconds_) / (now - last_cpu_wall_);
            last_cpu_seconds_ = usage->cpu_seconds;
            last_cpu_wall_ = now;
        }
        overhead_label_->setText(tr("Monitor: CPU %1% · memory %2 · sampling %3 ms")
                                     .arg(cpu_percent_, 0, 'f', 1)
                                     .arg(qs(dww::format_bytes(usage->resident_bytes)))
                                     .arg(sample_ms, 0, 'f', 1));
    }
}

void MainWindow::appendAlerts(const std::vector<dww::AlertEvent>& fired) {
    for (const dww::AlertEvent& e : fired) {
        auto* item = new QTreeWidgetItem();
        item->setText(0, QDateTime::fromMSecsSinceEpoch(e.wall_ms).toString(QStringLiteral("HH:mm:ss")));
        item->setToolTip(0, qs(dww::format_utc(e.wall_ms)));
        item->setText(1, qs(e.name));
        item->setText(2, QString::number(e.key.pid));
        item->setText(3, e.kind == dww::AlertKind::Volume ? tr("Write volume") : tr("Sustained write rate"));
        item->setText(4, qs(e.message));
        item->setToolTip(4, qs(e.message));
        alert_list_->insertTopLevelItem(0, item);
    }
    while (alert_list_->topLevelItemCount() > static_cast<int>(alerts_.config().log_capacity)) {
        delete alert_list_->takeTopLevelItem(alert_list_->topLevelItemCount() - 1);
    }
    const int count = alert_list_->topLevelItemCount();
    tabs_->setTabText(1, count > 0 ? tr("Alerts (%1)").arg(count) : tr("Alerts"));
    if (!fired.empty()) {
        statusBar()->showMessage(qs(fired.back().message), 10000);
        QApplication::alert(this);
    }
}

void MainWindow::clearSession() {
    tracker_.reset();
    alerts_.reset();
    alert_list_->clear();
    tabs_->setTabText(1, tr("Alerts"));
    last_result_ = dww::UpdateResult();
    refreshViews();
    updateStatus(last_result_, sample_ms_avg_);
}

bool MainWindow::exportCsv(CsvExport kind, const QString& path, QString* error) {
    std::ostringstream out;
    switch (kind) {
        case CsvExport::Summary: dww::write_summary_csv(out, tracker_); break;
        case CsvExport::History: dww::write_history_csv(out, tracker_); break;
        case CsvExport::Alerts: dww::write_alerts_csv(out, alerts_); break;
    }
    const std::string bytes = out.str();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(bytes.data(), static_cast<qint64>(bytes.size())) != static_cast<qint64>(bytes.size()) ||
        !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

void MainWindow::exportWithDialog(CsvExport kind) {
    const char* what = kind == CsvExport::Summary ? "summary" : kind == CsvExport::History ? "history" : "alerts";
    const QString name = QStringLiteral("disk-write-watch-%1-%2.csv")
                             .arg(QLatin1String(what), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export CSV"), QDir::home().filePath(name),
                                                      tr("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    if (!exportCsv(kind, path, &error)) {
        QMessageBox::warning(this, tr("Export failed"), tr("Could not write %1: %2").arg(path, error));
    } else {
        statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(path)), 5000);
    }
}

QString MainWindow::bannerText() const { return banner_->isVisibleTo(this) ? banner_->text() : QString(); }

QString MainWindow::statusText() const { return status_label_->text(); }

int MainWindow::alertRows() const { return alert_list_->topLevelItemCount(); }

void MainWindow::setFilterText(const QString& text) { filter_edit_->setText(text); }

void MainWindow::setShowInaccessible(bool show) { show_inaccessible_->setChecked(show); }

bool MainWindow::selectProcess(std::uint64_t pid) {
    for (int row = 0; row < proxy_->rowCount(); ++row) {
        const auto key = model_->keyAt(proxy_->mapToSource(proxy_->index(row, 0)).row());
        if (key && key->pid == pid) {
            table_->selectRow(row);
            table_->scrollTo(proxy_->index(row, 0));
            updateCharts();
            return true;
        }
    }
    return false;
}

void MainWindow::showTab(int index) { tabs_->setCurrentIndex(index); }

}  // namespace dwwui
