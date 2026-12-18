#include "process_table_model.hpp"

#include <QColor>

#include <unordered_set>

#include "format.hpp"

namespace dwwui {

namespace {

QString bytes(std::uint64_t v) { return QString::fromStdString(dww::format_bytes(v)); }
QString rate(double v) { return QString::fromStdString(dww::format_rate(v)); }

}  // namespace

ProcessTableModel::ProcessTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int ProcessTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int ProcessTableModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant ProcessTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal) return {};
    if (role == Qt::DisplayRole) {
        switch (section) {
            case Name: return tr("Process");
            case Pid: return tr("PID");
            case Status: return tr("Status");
            case Rate: return tr("Write rate");
            case SessionWrites: return tr("Written (session)");
            case LogicalWrites: return tr("Logical writes");
            case StorageWrites: return tr("Storage-layer writes");
            case LogicalReads: return tr("Logical reads");
            case Alerts: return tr("Alerts");
            default: return {};
        }
    }
    if (role == Qt::ToolTipRole) {
        switch (section) {
            case Rate: return tr("Bytes per second during the last sampling interval, using the selected write metric.");
            case SessionWrites:
                return tr("Bytes written since monitoring started (or since the process started, if later), "
                          "using the selected write metric.");
            case LogicalWrites:
                return tr("Bytes the process passed to write calls. Includes pipes, sockets and cached writes; "
                          "not the same as data written to a disk.");
            case StorageWrites:
                return tr("Bytes the Linux kernel attributed to the process at the storage layer (write_bytes). "
                          "Not available on Windows. Still not the amount physically written to flash.");
            case LogicalReads: return tr("Bytes the process read through read calls since monitoring started.");
            default: return {};
        }
    }
    if (role == Qt::TextAlignmentRole && section != Name && section != Status && section != Alerts) {
        return (Qt::AlignRight | Qt::AlignVCenter).toInt();
    }
    return {};
}

QVariant ProcessTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) return {};
    const Row& r = rows_[static_cast<std::size_t>(index.row())];
    const bool readable = r.status == dww::SampleStatus::Ok;
    const int col = index.column();

    if (role == VisibilityRole) {
        if (!readable) return QStringLiteral("inaccessible");
        return r.running ? QStringLiteral("running") : QStringLiteral("exited");
    }

    if (role == Qt::DisplayRole || role == Qt::AccessibleTextRole) {
        switch (col) {
            case Name: return r.name;
            case Pid: return QString::number(r.key.pid);
            case Status:
                if (r.status == dww::SampleStatus::AccessDenied) return tr("Access denied");
                if (r.status == dww::SampleStatus::Unavailable) return tr("No counters");
                if (!r.running) return tr("Exited");
                return r.resets > 0 ? tr("Running (counter reset)") : tr("Running");
            case Rate: return readable && r.has_selected && r.running ? rate(r.rate) : QString();
            case SessionWrites: return readable && r.has_selected ? bytes(r.session) : QString();
            case LogicalWrites: return readable && r.has_logical ? bytes(r.logical_write) : QString();
            case StorageWrites:
                if (!storage_available_) return tr("n/a");
                return readable && r.has_storage ? bytes(r.storage_write) : QString();
            case LogicalReads: return readable && r.has_logical_read ? bytes(r.logical_read) : QString();
            case Alerts: {
                QStringList a;
                if (r.volume_alert) a << tr("volume");
                if (r.rate_alert) a << tr("rate");
                return a.join(QStringLiteral(", "));
            }
            default: return {};
        }
    }
    if (role == SortRole) {
        switch (col) {
            case Name: return r.name.toLower();
            case Pid: return static_cast<double>(r.key.pid);
            case Status: return static_cast<int>(r.status) * 2 + (r.running ? 0 : 1);
            case Rate: return readable && r.running ? r.rate : -1.0;
            case SessionWrites: return readable ? static_cast<double>(r.session) : -1.0;
            case LogicalWrites: return readable ? static_cast<double>(r.logical_write) : -1.0;
            case StorageWrites: return readable ? static_cast<double>(r.storage_write) : -1.0;
            case LogicalReads: return readable ? static_cast<double>(r.logical_read) : -1.0;
            case Alerts: return (r.volume_alert ? 2 : 0) + (r.rate_alert ? 1 : 0);
            default: return {};
        }
    }
    if (role == Qt::TextAlignmentRole && col != Name && col != Status && col != Alerts) {
        return (Qt::AlignRight | Qt::AlignVCenter).toInt();
    }
    if (role == Qt::BackgroundRole && (r.volume_alert || r.rate_alert)) {
        return QColor(245, 158, 11, 70);  // translucent amber: readable in light and dark themes
    }
    if (role == Qt::ForegroundRole && (!readable || !r.running)) {
        return QColor(128, 128, 128);
    }
    if (role == Qt::ToolTipRole) {
        if (r.status == dww::SampleStatus::AccessDenied) {
            return tr("The operating system does not let this user read this process's I/O counters. "
                      "Disk Write Watch does not need or ask for elevated rights.");
        }
        if (r.status == dww::SampleStatus::Unavailable) return tr("This process exposes no I/O counters.");
        if (r.resets > 0) {
            return tr("The counters of this process went backwards %n time(s); each reset interval counts as 0.", "",
                      static_cast<int>(r.resets));
        }
        if (!r.running) return tr("The process has exited. Its totals are kept for this session.");
    }
    return {};
}

void ProcessTableModel::refresh(const dww::ProcessTracker& tracker, const dww::AlertEngine& alerts,
                                dww::WriteMetric metric, bool storage_available) {
    const bool columns_changed = storage_available != storage_available_ || metric != metric_;
    storage_available_ = storage_available;
    metric_ = metric;
    const auto& processes = tracker.processes();

    // Remove rows of processes the tracker no longer keeps.
    for (int row = static_cast<int>(rows_.size()) - 1; row >= 0; --row) {
        if (processes.find(rows_[static_cast<std::size_t>(row)].key) == processes.end()) {
            beginRemoveRows({}, row, row);
            rows_.erase(rows_.begin() + row);
            endRemoveRows();
        }
    }
    rebuildIndex();

    // Append new processes.
    std::vector<const dww::TrackedProcess*> added;
    for (const auto& entry : processes) {
        if (index_.find(entry.first) == index_.end()) added.push_back(&entry.second);
    }
    if (!added.empty()) {
        const int first = static_cast<int>(rows_.size());
        beginInsertRows({}, first, first + static_cast<int>(added.size()) - 1);
        for (const dww::TrackedProcess* p : added) {
            Row r;
            r.key = p->key;
            rows_.push_back(r);
        }
        endInsertRows();
        rebuildIndex();
    }

    for (Row& r : rows_) {
        const dww::TrackedProcess& p = processes.at(r.key);
        r.name = QString::fromStdString(p.name);
        r.status = p.status;
        r.running = p.state == dww::ProcessState::Running;
        r.rate = p.write_rate(metric);
        r.session = p.session_write(metric);
        r.has_selected = p.has_write(metric);
        r.logical_write = p.session_logical_write;
        r.storage_write = p.session_storage_write;
        r.logical_read = p.session_logical_read;
        r.has_logical = p.has_logical_write;
        r.has_storage = p.has_storage_write;
        r.has_logical_read = p.last.logical_read_bytes.has_value();
        r.volume_alert = alerts.volume_active(p.key);
        r.rate_alert = alerts.rate_active(p.key);
        r.resets = p.counter_resets;
    }
    if (!rows_.empty()) emit dataChanged(index(0, 0), index(static_cast<int>(rows_.size()) - 1, ColumnCount - 1));
    if (columns_changed) emit headerDataChanged(Qt::Horizontal, 0, ColumnCount - 1);
}

std::optional<dww::ProcessKey> ProcessTableModel::keyAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) return std::nullopt;
    return rows_[static_cast<std::size_t>(row)].key;
}

int ProcessTableModel::rowOf(const dww::ProcessKey& key) const {
    auto it = index_.find(key);
    return it == index_.end() ? -1 : it->second;
}

void ProcessTableModel::rebuildIndex() {
    index_.clear();
    for (std::size_t i = 0; i < rows_.size(); ++i) index_[rows_[i].key] = static_cast<int>(i);
}

ProcessFilterModel::ProcessFilterModel(QObject* parent) : QSortFilterProxyModel(parent) {
    setSortRole(ProcessTableModel::SortRole);
    setDynamicSortFilter(true);
}

void ProcessFilterModel::setText(const QString& text) {
    text_ = text.trimmed();
    invalidate();
}

void ProcessFilterModel::setShowExited(bool show) {
    show_exited_ = show;
    invalidate();
}

void ProcessFilterModel::setShowInaccessible(bool show) {
    show_inaccessible_ = show;
    invalidate();
}

bool ProcessFilterModel::filterAcceptsRow(int source_row, const QModelIndex& source_parent) const {
    const QAbstractItemModel* m = sourceModel();
    const QString visibility = m->index(source_row, 0, source_parent).data(ProcessTableModel::VisibilityRole).toString();
    if (visibility == QLatin1String("inaccessible") && !show_inaccessible_) return false;
    if (visibility == QLatin1String("exited") && !show_exited_) return false;
    if (text_.isEmpty()) return true;
    const QString name = m->index(source_row, ProcessTableModel::Name, source_parent).data().toString();
    const QString pid = m->index(source_row, ProcessTableModel::Pid, source_parent).data().toString();
    return name.contains(text_, Qt::CaseInsensitive) || pid == text_;
}

}  // namespace dwwui
