// dww-screenshots: renders real screenshots of the application. It opens the main window with the
// platform adapter of the machine it runs on, starts the demo workload (dww-workload), samples
// the real system every 0.5 s while the workload writes, and saves the window as PNG files.
//
// Usage: dww-screenshots <path-to-dww-workload> <output-directory>
// Run it with QT_QPA_PLATFORM=offscreen on a machine whose process list may be published (CI).
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QPixmap>
#include <QProcess>
#include <QTableView>
#include <QThread>

#include <cstdio>

#include "main_window.hpp"

namespace {

void wait_ms(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
}

bool save(QWidget& w, const QDir& dir, const QString& name) {
    QApplication::processEvents();
    const QString path = dir.filePath(name);
    const bool ok = w.grab().save(path, "PNG");
    std::printf("%s %s\n", ok ? "saved" : "FAILED to save", qPrintable(QDir::toNativeSeparators(path)));
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const QStringList args = QApplication::arguments();
    if (args.size() != 3) {
        std::fprintf(stderr, "usage: dww-screenshots <dww-workload> <output-dir>\n");
        return 2;
    }
    QDir out(args[2]);
    if (!out.mkpath(QStringLiteral("."))) return 1;

    dwwui::Settings settings;
    settings.interval_ms = 500;
    settings.history_samples = 3600;
    settings.alerts.volume_bytes = 128ull * 1024 * 1024;
    settings.alerts.volume_window_seconds = 60;
    settings.alerts.rate_bytes_per_second = 10.0 * 1024 * 1024;
    settings.alerts.rate_duration_seconds = 3;

    dwwui::MainWindow window(dww::make_platform_collector(), settings);
    window.resize(1280, 860);
    window.show();
    window.setSamplingActive(false);  // samples are taken below, at a fixed pace

    // Some quiet samples first, so the charts show the moment the workload starts.
    for (int i = 0; i < 6; ++i) {
        window.sampleNow();
        wait_ms(500);
    }

    QProcess workload;
    workload.setProgram(args[1]);
    workload.setArguments({QStringLiteral("--mib"), QStringLiteral("400"), QStringLiteral("--seconds"),
                           QStringLiteral("14"), QStringLiteral("--linger"), QStringLiteral("4")});
    workload.start();
    if (!workload.waitForStarted(10000)) {
        std::fprintf(stderr, "could not start %s\n", qPrintable(args[1]));
        return 1;
    }
    const auto pid = static_cast<std::uint64_t>(workload.processId());

    bool ok = true;
    bool main_saved = false;
    QElapsedTimer running;
    running.start();
    while (workload.state() != QProcess::NotRunning && running.elapsed() < 60000) {
        window.sampleNow();
        if (!main_saved && running.elapsed() >= 11000) {
            window.selectProcess(pid);
            window.showTab(0);
            ok = save(window, out, QStringLiteral("main-window.png")) && ok;
            main_saved = true;
        }
        wait_ms(500);
    }
    workload.waitForFinished(10000);
    for (int i = 0; i < 2; ++i) {
        window.sampleNow();
        wait_ms(500);
    }
    if (!main_saved) {
        window.selectProcess(pid);
        ok = save(window, out, QStringLiteral("main-window.png")) && ok;
    }
    window.showTab(1);
    ok = save(window, out, QStringLiteral("alerts.png")) && ok;
    window.showTab(2);
    ok = save(window, out, QStringLiteral("alert-rules.png")) && ok;
    window.setShowInaccessible(true);
    window.table()->clearSelection();
    window.showTab(3);
    ok = save(window, out, QStringLiteral("about-the-numbers.png")) && ok;
    std::printf("workload pid %llu, %d alert(s)\n", static_cast<unsigned long long>(pid), window.alertRows());
    return ok && window.alertRows() > 0 ? 0 : 1;
}
