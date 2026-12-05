#pragma once

// Pin assignment: the Raspberry Pi header with every pin the pipeline uses, a table of the
// hardware blocks where output pins and their safe states are chosen, and pin conflicts
// (the runtime refuses a pipeline that has any).

#include <QStringList>
#include <QWidget>

class QLabel;
class QTableWidget;

namespace studio {

class PinHeader;
class PipelinePage;
class Project;

class PinsPage : public QWidget {
    Q_OBJECT
public:
    PinsPage(Project* project, PipelinePage* pipeline, QWidget* parent = nullptr);

    const QStringList& conflicts() const { return conflicts_; }
    QTableWidget* table() const { return table_; }

public slots:
    void refresh();

private:
    int rowOfBlock(const std::string& id) const;

    Project* project_;
    PipelinePage* pipeline_;
    PinHeader* header_;
    QTableWidget* table_;
    QLabel* conflictLabel_;
    QLabel* freeLabel_;
    QStringList conflicts_;
    bool building_ = false;
};

}  // namespace studio
