#pragma once

// Line plot for signals, spectra and trends. Draws any number of points by reducing each
// pixel column to its min/max, so the data itself is never thinned. Wheel zooms the x axis
// around the cursor, drag pans, double-click returns to automatic range, hovering shows
// the values under the cursor.
//
// Measurement (right-click menu, or Ctrl+click / Shift+click): two cursors A and B with Δx,
// 1/Δx and the mean, RMS, min and max of every series between them; the five highest peaks
// of the first series; harmonics of cursor A (2A ... 10A, for orders and bearing tones).
// Export: copy the image, save it as PNG or SVG, save the data as CSV.

#include <QColor>
#include <QImage>
#include <QString>
#include <QWidget>

#include <limits>
#include <vector>

namespace studio {

class PlotWidget : public QWidget {
    Q_OBJECT
public:
    explicit PlotWidget(QWidget* parent = nullptr);

    void setTitle(const QString& t);
    QString title() const { return title_; }
    void setXLabel(const QString& unit);
    void setYLabel(const QString& unit);
    void setLogY(bool on);
    void setYRange(double lo, double hi);  // fixed range
    void setAutoY();
    void setXWindow(double seconds);       // live trends: show only the last `seconds`

    int addSeries(const QString& name, const QColor& color);
    void clearSeries();
    // Uniformly sampled: y[i] at x0 + i*dx
    void setUniform(int s, std::vector<double> y, double x0, double dx);
    // Explicit, increasing x
    void setXY(int s, std::vector<double> x, std::vector<double> y);
    // Append to an explicit-x series, keeping at most maxPoints
    void append(int s, double x, double y, std::size_t maxPoints = 200000);
    void clearData();

    void setHLines(std::vector<std::pair<double, QString>> lines);
    void setRegions(std::vector<std::pair<double, double>> xRanges);  // shaded, e.g. alarm intervals

    // Visible x range (for "analyse visible range").
    double viewX0() const;
    double viewX1() const;

    // Measurement and export (also used by the self-test and the report)
    void setCursors(double a, double b);  // NaN switches a cursor off
    double cursorA() const { return curA_; }
    double cursorB() const { return curB_; }
    QString cursorText() const;  // Δx and the statistics between the cursors ("" without both)
    void setPeakMarkers(bool on);
    void setHarmonics(bool on);
    std::vector<std::pair<double, double>> peaks(int count = 5) const;  // (x, y) of the first series, in view
    bool savePng(const QString& path) const;
    bool saveSvg(const QString& path);
    bool saveCsv(const QString& path) const;
    QImage image() const;

signals:
    void viewChanged(double x0, double x1);

protected:
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;

private:
    struct Series {
        QString name;
        QColor color;
        bool uniform = true;
        double x0 = 0, dx = 1;
        std::vector<double> x, y;
        std::size_t size() const { return y.size(); }
        double xAt(std::size_t i) const { return uniform ? x0 + static_cast<double>(i) * dx : x[i]; }
        std::size_t lowerIndex(double xv) const;  // first index with x >= xv
    };

    bool dataXRange(double& lo, double& hi) const;
    void currentX(double& lo, double& hi) const;
    void currentY(double x0, double x1, double& lo, double& hi) const;
    double mapY(double v) const;  // log transform if enabled
    QRect plotRect() const;

    QString title_, xLabel_, yLabel_;
    bool logY_ = false;
    bool fixedY_ = false;
    double yLo_ = 0, yHi_ = 1;
    bool autoX_ = true;
    double xLo_ = 0, xHi_ = 1;
    double window_ = 0;
    std::vector<Series> series_;
    std::vector<std::pair<double, QString>> hlines_;
    std::vector<std::pair<double, double>> regions_;
    bool dragging_ = false;
    QPoint dragStart_;
    double dragX0_ = 0, dragX1_ = 0;
    int hoverX_ = -1;
    double curA_ = std::numeric_limits<double>::quiet_NaN(), curB_ = std::numeric_limits<double>::quiet_NaN();
    int movingCursor_ = 0;  // 1 = A, 2 = B while dragging a cursor line
    bool peakMarkers_ = false, harmonics_ = false;
    double xAtPixel(int px) const;
    double pixelOfX(double x) const;
};

}  // namespace studio
