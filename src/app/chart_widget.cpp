#include "chart_widget.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>

#include "format.hpp"

namespace dwwui {

namespace {

// Rounds up to 1, 2 or 5 times a power of ten within a binary unit (B, KiB, MiB, ...), so axis
// labels read "50 MiB/s" rather than "47.7 MiB/s".
double nice_ceiling(double v) {
    if (!(v > 0)) return 1024;
    double unit = 1;
    while (v / unit >= 1024 && unit < 1125899906842624.0) unit *= 1024;
    const double x = v / unit;
    const double mag = std::pow(10.0, std::floor(std::log10(x)));
    const double f = x / mag;
    const double nf = f <= 1 ? 1 : f <= 2 ? 2 : f <= 5 ? 5 : 10;
    return nf * mag * unit;
}

}  // namespace

ChartWidget::ChartWidget(const QString& title, QWidget* parent) : QWidget(parent), title_(title) {
    format_ = [](double v) { return QString::fromStdString(dww::format_bytes(v)); };
    empty_text_ = tr("No data yet");
    setAccessibleName(title);
    setFocusPolicy(Qt::TabFocus);  // reachable by keyboard so screen readers announce the summary
    setAttribute(Qt::WA_OpaquePaintEvent);
    updateAccessibleDescription();
}

void ChartWidget::setSeries(std::vector<QPointF> points, double span_seconds) {
    points_ = std::move(points);
    span_ = span_seconds > 0 ? span_seconds : 60;
    updateAccessibleDescription();
    update();
}

void ChartWidget::setThreshold(std::optional<double> value, const QString& label) {
    threshold_ = value;
    threshold_label_ = label;
    update();
}

void ChartWidget::setValueFormatter(std::function<QString(double)> formatter) {
    format_ = std::move(formatter);
    updateAccessibleDescription();
    update();
}

void ChartWidget::setEmptyText(const QString& text) {
    empty_text_ = text;
    update();
}

double ChartWidget::maxValue() const {
    double m = 0;
    for (const QPointF& p : points_) m = std::max(m, p.y());
    return m;
}

QSize ChartWidget::sizeHint() const { return {520, 200}; }
QSize ChartWidget::minimumSizeHint() const { return {240, 120}; }

void ChartWidget::updateAccessibleDescription() {
    QString text;
    if (points_.empty()) {
        text = empty_text_;
    } else {
        text = tr("Latest %1, maximum %2 over the last %3")
                   .arg(format_(latestValue()), format_(maxValue()),
                        QString::fromStdString(dww::format_duration(span_)));
    }
    setAccessibleDescription(text);
    setToolTip(text);
}

void ChartWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPalette pal = palette();
    p.fillRect(rect(), pal.color(QPalette::Base));

    const QColor text = pal.color(QPalette::Text);
    QColor muted = text;
    muted.setAlpha(150);
    QColor grid = text;
    grid.setAlpha(40);
    const QColor line = pal.color(QPalette::Highlight);
    const QColor threshold_color(220, 38, 38);

    const QFontMetrics fm(font());
    const int top = fm.height() + 12;
    const int bottom = height() - fm.height() - 8;
    const int left = fm.horizontalAdvance(QStringLiteral("1000 MiB/s")) + 12;
    const int right = width() - 12;

    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(text);
    p.drawText(QRect(8, 4, width() - 16, fm.height() + 4), Qt::AlignLeft | Qt::AlignVCenter, title_);
    p.setFont(font());
    if (!points_.empty()) {
        p.setPen(muted);
        p.drawText(QRect(8, 4, width() - 16, fm.height() + 4), Qt::AlignRight | Qt::AlignVCenter,
                   tr("latest %1 · max %2").arg(format_(latestValue()), format_(maxValue())));
    }
    if (bottom - top < 20 || right - left < 40) return;

    double ymax = maxValue();
    if (threshold_) ymax = std::max(ymax, *threshold_);
    ymax = nice_ceiling(ymax);

    // Grid and y labels.
    for (int i = 0; i <= 4; ++i) {
        const double v = ymax * i / 4.0;
        const int y = bottom - static_cast<int>(std::lround((bottom - top) * i / 4.0));
        p.setPen(grid);
        p.drawLine(left, y, right, y);
        p.setPen(muted);
        p.drawText(QRect(0, y - fm.height() / 2, left - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, format_(v));
    }
    // x labels.
    p.setPen(muted);
    const int label_y = bottom + 4;
    p.drawText(QRect(left, label_y, 200, fm.height()), Qt::AlignLeft,
               QStringLiteral("−") + QString::fromStdString(dww::format_duration(span_)));
    p.drawText(QRect(right - 200, label_y, 200, fm.height()), Qt::AlignRight, tr("now"));

    auto map = [&](const QPointF& pt) {
        const double fx = (pt.x() + span_) / span_;
        const double fy = pt.y() / ymax;
        return QPointF(left + fx * (right - left), bottom - fy * (bottom - top));
    };

    if (points_.empty()) {
        p.setPen(muted);
        p.drawText(QRect(left, top, right - left, bottom - top), Qt::AlignCenter, empty_text_);
    } else {
        QPainterPath path;
        path.moveTo(map(points_.front()));
        for (std::size_t i = 1; i < points_.size(); ++i) path.lineTo(map(points_[i]));
        QPainterPath area = path;
        area.lineTo(map(QPointF(points_.back().x(), 0)));
        area.lineTo(map(QPointF(points_.front().x(), 0)));
        area.closeSubpath();
        QColor fill = line;
        fill.setAlpha(45);
        p.fillPath(area, fill);
        p.setPen(QPen(line, 2));
        p.drawPath(path);
    }

    if (threshold_) {
        const double y = map(QPointF(0, *threshold_)).y();
        p.setPen(QPen(threshold_color, 1.5, Qt::DashLine));
        p.drawLine(QPointF(left, y), QPointF(right, y));
        if (!threshold_label_.isEmpty()) {
            p.drawText(QRect(left + 6, static_cast<int>(y) - fm.height() - 2, right - left - 12, fm.height()),
                       Qt::AlignLeft | Qt::AlignBottom, threshold_label_);
        }
    }

    p.setPen(grid);
    p.drawLine(left, top, left, bottom);
    if (hasFocus()) {
        QPen focus(pal.color(QPalette::Highlight), 2);
        p.setPen(focus);
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

}  // namespace dwwui
