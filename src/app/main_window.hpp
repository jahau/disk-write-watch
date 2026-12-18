#pragma once

#include <QMainWindow>
#include <QString>

#include <memory>
#include <optional>

#include "alerts.hpp"
#include "collector.hpp"
#include "tracker.hpp"

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTabWidget;
class QTableView;
class QTextBrowser;
class QTimer;
class QTreeWidget;

namespace dwwui {

class ChartWidget;
class ProcessFilterModel;
class ProcessTableModel;

struct Settings {
    int interval_ms = 1000;
    std::optional<dww::WriteMetric> metric;  // default: storage-layer where available, else logical
    std::size_t history_samples = 3600;
    dww::AlertConfig alerts;
};

enum class CsvExport { Summary, History, Alerts };

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::unique_ptr<dww::IoCollector> collector, Settings settings, QWidget* parent = nullptr);
    ~MainWindow() override;

    Settings settings() const;
    void setSamplingActive(bool active);
    bool samplingActive() const;

    // Takes one sample immediately (also used by tests and the screenshot tool).
    void sampleNow();

    bool exportCsv(CsvExport kind, const QString& path, QString* error = nullptr);
    void clearSession();

    // Accessors for tests and the screenshot tool.
    const dww::ProcessTracker& tracker() const { return tracker_; }
    const dww::AlertEngine& alertEngine() const { return alerts_; }
    ProcessTableModel* processModel() const { return model_; }
    ProcessFilterModel* filterModel() const { return proxy_; }
    QTableView* table() const { return table_; }
    ChartWidget* rateChart() const { return rate_chart_; }
    ChartWidget* cumulativeChart() const { return cumulative_chart_; }
    QString bannerText() const;
    QString statusText() const;
    int alertRows() const;
    void setFilterText(const QString& text);
    void setShowInaccessible(bool show);
    bool selectProcess(std::uint64_t pid);
    void showTab(int index);
    dww::WriteMetric metric() const { return metric_; }
    void setMetric(dww::WriteMetric metric);

private:
    void buildUi();
    void buildToolbar();
    QWidget* buildAlertRulesTab();
    QWidget* buildAboutTab();
    void applyAlertRules();
    void applyInterval();
    void refreshViews();
    void updateCharts();
    void updateBanner(const dww::UpdateResult& result);
    void updateStatus(const dww::UpdateResult& result, double sample_ms);
    void appendAlerts(const std::vector<dww::AlertEvent>& fired);
    std::optional<dww::ProcessKey> selectedKey() const;
    void exportWithDialog(CsvExport kind);

    std::unique_ptr<dww::IoCollector> collector_;
    dww::CollectorInfo info_;
    dww::ProcessTracker tracker_;
    dww::AlertEngine alerts_;
    dww::WriteMetric metric_ = dww::WriteMetric::Logical;
    int interval_ms_ = 1000;

    QTimer* timer_ = nullptr;
    ProcessTableModel* model_ = nullptr;
    ProcessFilterModel* proxy_ = nullptr;
    QTableView* table_ = nullptr;
    QLabel* banner_ = nullptr;
    QLabel* chart_caption_ = nullptr;
    ChartWidget* rate_chart_ = nullptr;
    ChartWidget* cumulative_chart_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTreeWidget* alert_list_ = nullptr;
    QLineEdit* filter_edit_ = nullptr;
    QCheckBox* show_exited_ = nullptr;
    QCheckBox* show_inaccessible_ = nullptr;
    QComboBox* metric_combo_ = nullptr;
    QDoubleSpinBox* interval_spin_ = nullptr;
    QAction* pause_action_ = nullptr;
    QLabel* status_label_ = nullptr;
    QLabel* overhead_label_ = nullptr;

    QCheckBox* volume_enabled_ = nullptr;
    QDoubleSpinBox* volume_mib_ = nullptr;
    QDoubleSpinBox* volume_minutes_ = nullptr;
    QCheckBox* rate_enabled_ = nullptr;
    QDoubleSpinBox* rate_mib_ = nullptr;
    QDoubleSpinBox* rate_seconds_ = nullptr;
    QSpinBox* history_spin_ = nullptr;

    // Own overhead, measured from the monitor's own counters.
    double last_cpu_seconds_ = -1;
    double last_cpu_wall_ = 0;
    double cpu_percent_ = 0;
    double sample_ms_avg_ = 0;
    dww::UpdateResult last_result_;
};

}  // namespace dwwui
