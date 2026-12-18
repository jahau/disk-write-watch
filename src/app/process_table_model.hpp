#pragma once

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>
#include <QString>

#include <optional>
#include <unordered_map>
#include <vector>

#include "alerts.hpp"
#include "tracker.hpp"

namespace dwwui {

// Table of tracked processes. Rows are stable per process instance (PID + start time), so the
// selection survives refreshes; rows are removed only when the tracker forgets a process.
class ProcessTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Pid, Status, Rate, SessionWrites, LogicalWrites, StorageWrites, LogicalReads, Alerts, ColumnCount };
    static constexpr int SortRole = Qt::UserRole + 1;
    static constexpr int VisibilityRole = Qt::UserRole + 2;  // "running", "exited", "inaccessible"

    explicit ProcessTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    void refresh(const dww::ProcessTracker& tracker, const dww::AlertEngine& alerts, dww::WriteMetric metric,
                 bool storage_available);
    std::optional<dww::ProcessKey> keyAt(int row) const;
    int rowOf(const dww::ProcessKey& key) const;

private:
    struct Row {
        dww::ProcessKey key;
        QString name;
        dww::SampleStatus status = dww::SampleStatus::Ok;
        bool running = true;
        double rate = 0;
        std::uint64_t session = 0;
        std::uint64_t logical_write = 0;
        std::uint64_t storage_write = 0;
        std::uint64_t logical_read = 0;
        bool has_selected = false;
        bool has_logical = false;
        bool has_storage = false;
        bool has_logical_read = false;
        bool volume_alert = false;
        bool rate_alert = false;
        std::uint32_t resets = 0;
    };
    void rebuildIndex();

    std::vector<Row> rows_;
    std::unordered_map<dww::ProcessKey, int, dww::ProcessKeyHash> index_;
    bool storage_available_ = false;
    dww::WriteMetric metric_ = dww::WriteMetric::Logical;
};

// Filters by name or PID and hides exited or inaccessible processes on request; sorts numerically.
class ProcessFilterModel : public QSortFilterProxyModel {
    Q_OBJECT
public:
    explicit ProcessFilterModel(QObject* parent = nullptr);
    void setText(const QString& text);
    void setShowExited(bool show);
    void setShowInaccessible(bool show);

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const override;

private:
    QString text_;
    bool show_exited_ = true;
    bool show_inaccessible_ = false;
};

}  // namespace dwwui
