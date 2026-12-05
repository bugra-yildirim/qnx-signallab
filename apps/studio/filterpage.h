#pragma once

// Filter design: Butterworth (IIR) or window-method FIR; magnitude and phase response, the
// filter applied to the Workspace recording (before / after in time and frequency), and
// the result added to the pipeline or written into a selected filter block.

#include "analysis.h"

#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

namespace studio {

class PipelinePage;
class PlotWidget;
class Project;
class WorkspacePage;

class FilterPage : public QWidget {
    Q_OBJECT
public:
    FilterPage(Project* project, PipelinePage* pipeline, WorkspacePage* workspace, QWidget* parent = nullptr);

    FilterSpec spec() const;
    void setSpec(const FilterSpec& s);
    double sampleRate() const;
    const FilterDesign& design() const { return design_; }
    QString infoText() const;

    // Pipeline exchange
    int addToPipeline();     // returns the new block's row, -1 on error
    bool loadSelected();     // false if the selected block is not a filter
    bool updateSelected();

public slots:
    void recompute();

private:
    void updateVisibility();
    void applyToSignal();
    int selectedFilterRow() const;

    Project* project_;
    PipelinePage* pipeline_;
    WorkspacePage* workspace_;

    QComboBox* impl_;
    QComboBox* kind_;
    QSpinBox* order_;
    QSpinBox* taps_;
    QDoubleSpinBox* f1_;
    QDoubleSpinBox* f2_;
    QDoubleSpinBox* fs_;
    QLabel* orderLabel_;
    QLabel* tapsLabel_;
    QLabel* f2Label_;
    QLabel* info_;
    QLabel* selectedInfo_;
    QPushButton* loadBtn_;
    QPushButton* updateBtn_;
    QLabel* signalLabel_;
    PlotWidget* mag_;
    PlotWidget* phase_;
    PlotWidget* time_;
    PlotWidget* spec_;
    QTimer* debounce_;
    FilterDesign design_;
};

}  // namespace studio
