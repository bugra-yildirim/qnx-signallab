#include "pinspage.h"

#include "pinheader.h"
#include "pipelinepage.h"
#include "project.h"
#include "theme.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <set>

namespace studio {

using nlohmann::json;

namespace {
// Pins the simulated board wires to the fan; never available for general outputs.
bool reservedForFan(int gpio) { return gpio == 18 || gpio == 23; }
}  // namespace

PinsPage::PinsPage(Project* project, PipelinePage* pipeline, QWidget* parent)
    : QWidget(parent), project_(project), pipeline_(pipeline) {
    auto* heading = new QLabel("Pins");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("Board pins used by the pipeline. Choose the GPIO of each output and what it does when "
                            "the runtime loses control (sensor stopped, deadlines missed, runtime stopped or crashed: "
                            "the board watchdog applies the same safe state).");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    header_ = new PinHeader;
    header_->setFixedWidth(360);

    table_ = new QTableWidget(0, 6);
    table_->setAccessibleName("Pins used by the pipeline");
    table_->setHorizontalHeaderLabels({"GPIO", "Header pin", "Block", "Function", "Direction", "On loss of control"});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);

    conflictLabel_ = new QLabel;
    conflictLabel_->setWordWrap(true);
    freeLabel_ = new QLabel;
    freeLabel_->setProperty("role", "hint");
    freeLabel_->setWordWrap(true);

    auto* right = new QVBoxLayout;
    right->addWidget(table_, 1);
    right->addWidget(conflictLabel_);
    right->addWidget(freeLabel_);
    auto* body = new QHBoxLayout;
    body->addWidget(header_);
    body->addLayout(right, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addLayout(body, 1);

    // Queued: a combo box in the table may be the sender of the change that triggers this.
    connect(project_, &Project::pipelineChanged, this, &PinsPage::refresh, Qt::QueuedConnection);
    refresh();
}

int PinsPage::rowOfBlock(const std::string& id) const {
    const auto& bl = project_->pipeline()["blocks"];
    for (int i = 0; i < static_cast<int>(bl.size()); ++i) if (bl[i].value("id", "") == id) return i;
    return -1;
}

void PinsPage::refresh() {
    if (building_) return;
    building_ = true;
    const json pipe = project_->pipeline();
    const auto pins = signallab::engine::pipeline_pins(signallab::blocks::builtin_registry(), pipe);
    conflicts_.clear();
    for (const auto& c : signallab::engine::pin_conflicts(pins)) conflicts_ << QString::fromStdString(c);
    std::set<int> conflicting, used;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        used.insert(pins[i].gpio);
        for (std::size_t j = 0; j < pins.size(); ++j) {
            if (i != j && pins[i].gpio == pins[j].gpio && (pins[i].output || pins[j].output)) conflicting.insert(pins[i].gpio);
        }
    }

    // Header
    QMap<int, PinHeader::Role> roles;
    for (const auto& p : pins) {
        QColor c = p.output ? Theme::alarm() : Theme::signal();
        if (p.gpio == 18 || p.gpio == 23) c = Theme::target();
        if (conflicting.count(p.gpio)) c = Theme::warn();
        QString label = toQ(p.function);
        if (roles.contains(p.gpio)) label = roles[p.gpio].label + " + " + toQ(p.block);
        roles[p.gpio] = {label.left(20), c};
    }
    header_->setRoles(roles);
    header_->setStates(QString());

    // Table: one row per pin use
    for (int r = 0; r < table_->rowCount(); ++r) {
        for (int c = 0; c < table_->columnCount(); ++c) {
            if (QWidget* w = table_->cellWidget(r, c)) {
                w->blockSignals(true);
                w->deleteLater();
            }
        }
    }
    table_->clearContents();
    table_->setRowCount(static_cast<int>(pins.size()));
    auto item = [](const QString& t, bool warnColor = false) {
        auto* it = new QTableWidgetItem(t);
        if (warnColor) it->setForeground(Theme::warn());
        return it;
    };
    // A cell that holds an editor still needs a name of its own for screen readers (an empty
    // cell was reported as an unnamed item; verification V10.1).
    auto editorCell = [this](int r, int c, QWidget* editor, const QString& name) {
        auto* it = new QTableWidgetItem;
        it->setData(Qt::AccessibleTextRole, name);
        it->setFlags(it->flags() & ~Qt::ItemIsEditable);
        table_->setItem(r, c, it);
        editor->setAccessibleName(name);
        table_->setCellWidget(r, c, editor);
    };
    for (int r = 0; r < static_cast<int>(pins.size()); ++r) {
        const auto& p = pins[static_cast<std::size_t>(r)];
        const int blockRow = rowOfBlock(p.block);
        const json& b = project_->pipeline()["blocks"][blockRow];
        const std::string type = b.value("type", "");
        const json params = b.value("params", json::object());
        const bool bad = conflicting.count(p.gpio) > 0;

        if (type == "output.gpio") {
            auto* combo = new QComboBox;
            for (int g = 0; g <= 27; ++g) {
                if (reservedForFan(g)) continue;
                QString text = QString("GPIO%1").arg(g);
                if (g != p.gpio && used.count(g)) text += "  (in use)";
                combo->addItem(text, g);
            }
            combo->setCurrentIndex(std::max(0, combo->findData(p.gpio)));
            connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, blockRow] {
                pipeline_->setBlockParams(blockRow, {{"pin", combo->currentData().toInt()}});
            });
            editorCell(r, 0, combo, QString("Pin of %1").arg(toQ(p.block)));
        } else {
            table_->setItem(r, 0, item(QString("GPIO%1").arg(p.gpio), bad));
        }
        table_->setItem(r, 1, item(QString::number(PinHeader::physicalPin(p.gpio)), bad));
        table_->setItem(r, 2, item(toQ(p.block), bad));
        table_->setItem(r, 3, item(toQ(p.function), bad));
        table_->setItem(r, 4, item(p.output ? "output" : "input", bad));

        if (type == "output.gpio") {
            auto* safe = new QComboBox;
            safe->addItem("off", "off");
            safe->addItem("on", "on");
            safe->setCurrentIndex(params.value("safe_state", "off") == "on" ? 1 : 0);
            connect(safe, &QComboBox::currentIndexChanged, this, [this, safe, blockRow] {
                pipeline_->setBlockParams(blockRow, {{"safe_state", safe->currentData().toString().toStdString()}});
            });
            editorCell(r, 5, safe, QString("Safe state of %1").arg(toQ(p.block)));
        } else if (type == "output.pwm") {
            auto* duty = new QDoubleSpinBox;
            duty->setRange(0, 100);
            duty->setDecimals(1);
            duty->setSuffix(" % duty");
            duty->setKeyboardTracking(false);
            duty->setValue(params.value("safe_duty", 40.0));
            connect(duty, &QDoubleSpinBox::valueChanged, this, [this, blockRow](double v) {
                pipeline_->setBlockParams(blockRow, {{"safe_duty", v}});
            });
            editorCell(r, 5, duty, QString("Safe duty of %1").arg(toQ(p.block)));
        } else {
            table_->setItem(r, 5, item("-"));
        }
    }

    if (conflicts_.isEmpty()) {
        conflictLabel_->setText(pins.empty() ? "The pipeline uses no board pins (it runs on recordings or generated signals)."
                                             : "No pin conflicts.");
        conflictLabel_->setStyleSheet("color: " + Theme::ok().name() + ";");
    } else {
        conflictLabel_->setText("Pin conflicts (the runtime refuses this pipeline):\n• " + conflicts_.join("\n• "));
        conflictLabel_->setStyleSheet("color: " + Theme::warn().name() + ";");
    }
    QStringList free;
    for (int g = 0; g <= 27; ++g) if (!used.count(g) && !reservedForFan(g)) free << QString::number(g);
    freeLabel_->setText("Free GPIOs: " + free.join(", ") + ".  GPIO18 (fan PWM) and GPIO23 (fan tach) are wired to the fan.");
    building_ = false;
}

}  // namespace studio
