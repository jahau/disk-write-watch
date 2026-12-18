#pragma once

#include <QPointF>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

namespace dwwui {

// A small time-series line chart painted with QPainter (Qt GUI, LGPL-3.0). Qt Charts and Qt
// Graphs are not used because they are licensed under GPL-3.0 or a commercial licence only; see
// docs/license-review.md.
//
// x values are seconds relative to the newest point (<= 0); y values are in bytes or bytes/s.
class ChartWidget : public QWidget {
    Q_OBJECT
public:
    explicit ChartWidget(const QString& title, QWidget* parent = nullptr);

    void setSeries(std::vector<QPointF> points, double span_seconds);
    void setThreshold(std::optional<double> value, const QString& label = {});
    void setValueFormatter(std::function<QString(double)> formatter);
    void setEmptyText(const QString& text);

    std::size_t pointCount() const { return points_.size(); }
    double maxValue() const;
    double latestValue() const { return points_.empty() ? 0.0 : points_.back().y(); }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void updateAccessibleDescription();

    QString title_;
    QString empty_text_;
    std::vector<QPointF> points_;
    double span_ = 60;
    std::optional<double> threshold_;
    QString threshold_label_;
    std::function<QString(double)> format_;
};

}  // namespace dwwui
