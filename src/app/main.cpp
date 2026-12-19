#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>

#include "main_window.hpp"

namespace {

// Settings live in the platform's usual per-user location (registry on Windows,
// ~/.config/disk-write-watch on Linux). Only these numbers are stored; no process data.
dwwui::Settings load_settings() {
    QSettings s;
    dwwui::Settings out;
    out.interval_ms = s.value(QStringLiteral("sampling/interval_ms"), out.interval_ms).toInt();
    out.history_samples =
        static_cast<std::size_t>(s.value(QStringLiteral("sampling/history_samples"), 3600).toULongLong());
    if (s.contains(QStringLiteral("sampling/metric"))) {
        out.metric = s.value(QStringLiteral("sampling/metric")).toString() == QLatin1String("storage")
                         ? dww::WriteMetric::Storage
                         : dww::WriteMetric::Logical;
    }
    dww::AlertConfig& a = out.alerts;
    a.volume_enabled = s.value(QStringLiteral("alerts/volume_enabled"), a.volume_enabled).toBool();
    a.volume_bytes = s.value(QStringLiteral("alerts/volume_bytes"), QVariant::fromValue<qulonglong>(a.volume_bytes))
                         .toULongLong();
    a.volume_window_seconds = s.value(QStringLiteral("alerts/volume_window_seconds"), a.volume_window_seconds).toDouble();
    a.rate_enabled = s.value(QStringLiteral("alerts/rate_enabled"), a.rate_enabled).toBool();
    a.rate_bytes_per_second = s.value(QStringLiteral("alerts/rate_bytes_per_second"), a.rate_bytes_per_second).toDouble();
    a.rate_duration_seconds = s.value(QStringLiteral("alerts/rate_duration_seconds"), a.rate_duration_seconds).toDouble();
    return out;
}

void save_settings(const dwwui::Settings& in) {
    QSettings s;
    s.setValue(QStringLiteral("sampling/interval_ms"), in.interval_ms);
    s.setValue(QStringLiteral("sampling/history_samples"), QVariant::fromValue<qulonglong>(in.history_samples));
    if (in.metric) {
        s.setValue(QStringLiteral("sampling/metric"),
                   *in.metric == dww::WriteMetric::Storage ? QStringLiteral("storage") : QStringLiteral("logical"));
    }
    s.setValue(QStringLiteral("alerts/volume_enabled"), in.alerts.volume_enabled);
    s.setValue(QStringLiteral("alerts/volume_bytes"), QVariant::fromValue<qulonglong>(in.alerts.volume_bytes));
    s.setValue(QStringLiteral("alerts/volume_window_seconds"), in.alerts.volume_window_seconds);
    s.setValue(QStringLiteral("alerts/rate_enabled"), in.alerts.rate_enabled);
    s.setValue(QStringLiteral("alerts/rate_bytes_per_second"), in.alerts.rate_bytes_per_second);
    s.setValue(QStringLiteral("alerts/rate_duration_seconds"), in.alerts.rate_duration_seconds);
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("disk-write-watch"));
    QApplication::setApplicationName(QStringLiteral("disk-write-watch"));
    QApplication::setApplicationDisplayName(QStringLiteral("Disk Write Watch"));
    QApplication::setApplicationVersion(QStringLiteral(DWW_VERSION));

    // Only --help and --version. They print to the terminal (on Windows, when the output is
    // redirected; otherwise Qt shows them in a message box) and exit without sampling.
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Shows which processes write, how fast and how much, from the operating system's "
                       "per-process I/O counters. Read-only; needs no administrator rights."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(app);

    dwwui::MainWindow window(dww::make_platform_collector(), load_settings());
    window.resize(1180, 800);
    window.show();
    window.setSamplingActive(true);
    const int rc = app.exec();
    save_settings(window.settings());
    return rc;
}
