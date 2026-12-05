#pragma once

// Workspace: open a recording, look at it in time and frequency, measure the visible range.

#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QTimer;

namespace studio {

class PlotWidget;
class Spectrogram;
class Project;

class WorkspacePage : public QWidget {
    Q_OBJECT
public:
    WorkspacePage(Project* project, QWidget* parent = nullptr);

    // The signal being analysed (selected column), for the filter designer.
    const std::vector<double>& signal() const { return signal_; }
    double sampleRate() const;
    // Envelope band from the whole recording (spectral kurtosis); applied to the pipeline's
    // first analysis.envelope block when `apply` is set. Returns a one-line description.
    QString suggestBand(bool apply);
    QString signalName() const;
    const Spectrogram* spectrogram() const { return spectrogram_; }
    void setSpectrogramVisible(bool visible);
    bool spectrogramVisible() const;

signals:
    void signalChanged();

public slots:
    void openRecording(const QString& path);
    void openDialog();

private:
    void loadColumn();
    void analyseVisible();

    Project* project_;
    QLabel* fileLabel_;
    QComboBox* column_;
    QDoubleSpinBox* fs_;
    QCheckBox* logY_;
    QLabel* stats_;
    PlotWidget* time_;
    PlotWidget* spectrum_;
    Spectrogram* spectrogram_;
    QTimer* debounce_;

    QString path_;
    QStringList header_, units_;
    QCheckBox* allChannels_ = nullptr;
    std::vector<std::vector<double>> columns_;
    std::vector<double> signal_;
};

}  // namespace studio
