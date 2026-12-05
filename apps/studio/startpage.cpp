#include "startpage.h"

#include <iterator>

#include "mainwindow.h"
#include "icons.h"
#include "theme.h"
#include "tutorial.h"
#include "ui.h"
#include "widgets.h"

#include "signallab/build_info.hpp"

#include <QFileInfo>
#include <QStandardPaths>
#include <QDir>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace studio {

namespace {

QPushButton* linkButton(const QString& icon, const QString& title, const QString& detail, const QColor& accent = QColor()) {
    return new CardButton(icon, title, detail, accent);
}

// One step of the "how it works" strip.
QWidget* step(const QString& icon, const QString& title, const QString& text) {
    auto* w = new QWidget;
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    auto* ic = new QLabel;
    ic->setPixmap(Icons::pixmap(icon, 26, Theme::signal(), 2.0));
    ic->setFixedSize(34, 34);
    ic->setAlignment(Qt::AlignCenter);
    auto* t = new QLabel(QString("<b style='color:%1'>%2</b><br><span style='color:%3'>%4</span>")
                             .arg(Theme::text().name(), title, Theme::muted().name(), text));
    t->setWordWrap(true);
    l->addWidget(ic, 0, Qt::AlignTop);
    l->addWidget(t, 1);
    return w;
}

}  // namespace

StartPage::StartPage(QWidget* parent) : QWidget(parent) {
    auto* icon = new QLabel;
    icon->setPixmap(QPixmap(":/signallab.png").scaled(72, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    auto* title = new QLabel("QNX SignalLab Studio");
    title->setFont(Theme::uiFont(20, QFont::Bold));
    auto* tagline = new QLabel(QString("Design predictive-maintenance algorithms on Windows, run them in real time on "
                                       "QNX 8.0.   Version %1 · simulated Raspberry Pi and fan, no hardware needed.")
                                   .arg(QString::fromStdString(signallab::build_info().version)));
    tagline->setProperty("role", "hint");
    tagline->setWordWrap(true);
    auto* titles = new QVBoxLayout;
    titles->addWidget(title);
    titles->addWidget(tagline);
    auto* head = new QHBoxLayout;
    head->addWidget(icon);
    head->addSpacing(8);
    head->addLayout(titles, 1);

    // How it works
    auto* how = new QGroupBox("How it works");
    auto* hl = new QHBoxLayout(how);
    hl->setSpacing(10);
    auto arrow = [] {
        auto* a = new QLabel;
        a->setPixmap(Icons::pixmap("arrow-right", 18, Theme::faint(), 2.0));
        return a;
    };
    hl->addWidget(step("pipeline", "1  Design", "Build a pipeline from blocks, tune it on recordings and on the simulated board."), 1);
    hl->addWidget(arrow());
    hl->addWidget(step("deploy", "2  Deploy", "One click to QNX 8.0: a SCHED_FIFO loop, a virtual industrial I/O board as a resource manager."), 1);
    hl->addWidget(arrow());
    hl->addWidget(step("live", "3  Monitor", "Live plots, alarms, remaining life, safe states; Windows and QNX compared."), 1);

    // Examples
    auto* exBox = new QGroupBox("Start from an example");
    auto* el = new QVBoxLayout(exBox);
    struct Ex {
        const char* file;
        const char* title;
        const char* detail;
    };
    for (const Ex& e : {Ex{"fan_monitor.slpipe.json", "fan_monitor", "Predictive maintenance: envelope analysis, order tracking, "
                                                                     "Mahalanobis anomaly, remaining useful life, safe states"},
                        Ex{"fan_live.slpipe.json", "fan_live", "Live condition monitoring with a z-score detector"},
                        Ex{"fan_basic.slpipe.json", "fan_basic", "Offline: generated signal, filters, features, CSV recorders"}}) {
        auto* b = linkButton("pipeline", e.title, e.detail);
        const QString file = e.file;
        connect(b, &QPushButton::clicked, this, [this, file] { emit openExample(file); });
        el->addWidget(b);
    }
    el->addStretch(1);

    // Projects on public real-world data (docs/PROJECTS.md)
    auto* projBox = new QGroupBox("Projects on real data");
    auto* pg = new QGridLayout(projBox);
    pg->setSpacing(6);
    struct Proj {
        const char* file;
        const char* title;
        const char* result;
        const char* data;  // a file of the data set in Documents/SignalLab/data
        const char* get;
    };
    const Proj projs[] = {
        {"ims_bearing.slpipe.json", "Bearing run to failure · NASA IMS", "alarm 67 h before the outer-race failure, no false alarm",
         "ims_test2_bearing1.csv", "get_ims_data.py"},
        {"cmapss_rul.slpipe.json", "Turbofan remaining life · NASA C-MAPSS", "LSTM (ONNX): RMSE 14.7 cycles on the 100 test engines",
         "cmapss/test_FD001.csv", "get_project_data.py cmapss"},
        {"hydraulic.slpipe.json", "Hydraulic test rig · UCI", "cooler, valve, pump 100 %, accumulator 80.8 % on held-out blocks of cycles",
         "hydraulic/profile.txt", "get_project_data.py hydraulic"},
        {"skab_pump.slpipe.json", "Water-pump rig anomalies · SKAB", "T-squared with a learned limit: 33 of 34 anomalies found",
         "skab/valve1/1.csv", "get_project_data.py skab"},
        {"skab_convae.slpipe.json", "Pump anomalies in time · SKAB Conv-AE", "1-D conv autoencoder (ONNX): F1 0.77, 33 of 34 found",
         "skab/valve1/1.csv", "get_project_data.py skab"},
    };
    const QString dataDir = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/data");
    for (int k = 0; k < static_cast<int>(std::size(projs)); ++k) {
        const Proj& pr = projs[k];
        const bool have = QFileInfo::exists(QDir(dataDir).filePath(pr.data));
        const QString detail = have ? QString(pr.result) : QString("%1 · data: python\\tools\\%2").arg(pr.result, pr.get);
        auto* b = linkButton("gauge", pr.title, detail, have ? Theme::signal() : Theme::faint());
        const QString file = pr.file;
        connect(b, &QPushButton::clicked, this, [this, file] { emit openExample(file); });
        pg->addWidget(b, k / 2, k % 2);
    }

    // Recent projects
    auto* recBox = new QGroupBox("Recent projects");
    auto* rl = new QVBoxLayout(recBox);
    recentList_ = new QVBoxLayout;
    rl->addLayout(recentList_);
    auto* openBtn = new QPushButton("Open project…");
    connect(openBtn, &QPushButton::clicked, this, &StartPage::openProjectDialog);
    rl->addStretch(1);
    rl->addWidget(openBtn, 0, Qt::AlignLeft);

    // Learn: tutorials and the guided demo
    auto* demoBox = new QGroupBox("Learn");
    auto* dl = new QVBoxLayout(demoBox);
    auto* learnHint = new QLabel("Tutorials in Studio: each step shows where to click, and <b>Do it for me</b> does "
                                 "the step. Your progress is kept.");
    learnHint->setWordWrap(true);
    learnHint->setProperty("role", "hint");
    dl->addWidget(learnHint);
    tutorials_ = new QGridLayout;
    tutorials_->setSpacing(6);
    dl->addLayout(tutorials_);
    auto* demoHint = new QLabel("<b>Guided demo</b> · about two minutes with captions, hands off: recording, filter "
                                "design, pipeline, live run with faults, safety, Windows/QNX comparison.");
    demoHint->setWordWrap(true);
    demoHint->setProperty("role", "hint");
    auto* demoQnx = new QPushButton("Run on QNX 8.0");
    demoQnx->setProperty("accent", true);
    auto* demoSim = new QPushButton("Run on the Windows simulator");
    connect(demoQnx, &QPushButton::clicked, this, [this] { emit startDemo(true); });
    connect(demoSim, &QPushButton::clicked, this, [this] { emit startDemo(false); });
    dl->addSpacing(4);
    dl->addWidget(demoHint);
    auto* db = new QHBoxLayout;
    db->addWidget(demoQnx);
    db->addWidget(demoSim);
    db->addStretch(1);
    dl->addLayout(db);

    auto* tgBox = new QGroupBox("QNX target");
    auto* tl = new QVBoxLayout(tgBox);
    target_ = new QLabel("Checking the target…");
    target_->setWordWrap(true);
    auto* tgBtn = new QPushButton("Target settings");
    connect(tgBtn, &QPushButton::clicked, this, [this] { emit goToPage(MainWindow::Target); });
    tl->addWidget(target_);
    tl->addWidget(tgBtn, 0, Qt::AlignLeft);

    // Shortcuts
    auto* goBox = new QGroupBox("Go to");
    auto* gl = new QGridLayout(goBox);
    struct Go {
        const char* title;
        const char* detail;
        int page;
    };
    const Go gos[] = {{"Workspace", "look at a recording", MainWindow::Workspace},
                      {"Filter design", "Butterworth / FIR", MainWindow::Filters},
                      {"Live", "deploy and watch", MainWindow::Live},
                      {"Compare", "Windows vs QNX", MainWindow::Compare},
                      {"QNX", "threads, log, priorities", MainWindow::Qnx},
                      {"Pins", "Raspberry Pi header", MainWindow::Pins}};
    const char* goIcons[] = {"wave", "filter", "live", "compare", "server", "chip"};
    for (int i = 0; i < 6; ++i) {
        auto* b = linkButton(goIcons[i], gos[i].title, gos[i].detail, Theme::target());
        const int page = gos[i].page;
        connect(b, &QPushButton::clicked, this, [this, page] { emit goToPage(page); });
        gl->addWidget(b, i / 3, i % 3);
    }

    auto* grid = new QGridLayout;
    grid->addWidget(exBox, 0, 0);
    grid->addWidget(recBox, 0, 1);
    grid->addWidget(projBox, 1, 0, 1, 2);
    grid->addWidget(demoBox, 2, 0, 1, 2);
    grid->addWidget(goBox, 3, 0);
    grid->addWidget(tgBox, 3, 1);
    grid->setColumnStretch(0, 3);
    grid->setColumnStretch(1, 2);

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(head);
    lay->addSpacing(4);
    lay->addWidget(how);
    lay->addLayout(grid);
    lay->addStretch(1);
    refreshRecent();
    refreshTutorials();
}

QStringList StartPage::recentProjects() {
    if (quietMode()) return {};
    return QSettings().value("recentProjects").toStringList();
}

void StartPage::addRecentProject(const QString& path) {
    if (quietMode()) return;
    QStringList l = recentProjects();
    l.removeAll(path);
    l.prepend(path);
    while (l.size() > 6) l.removeLast();
    QSettings().setValue("recentProjects", l);
}

void StartPage::refreshRecent() {
    while (QLayoutItem* it = recentList_->takeAt(0)) {
        if (QWidget* old = it->widget()) {
            old->hide();  // deleted later: it may be the button whose click led here
            old->deleteLater();
        }
        delete it;
    }
    int shown = 0;
    for (const QString& p : recentProjects()) {
        if (!QFileInfo::exists(p)) continue;
        auto* b = linkButton("folder", QFileInfo(p).completeBaseName(), QFileInfo(p).absolutePath(), Theme::warn());
        connect(b, &QPushButton::clicked, this, [this, p] { emit openProjectFile(p); });
        recentList_->addWidget(b);
        ++shown;
    }
    if (shown == 0) {
        auto* none = new QLabel("No saved projects yet. File → Save writes the pipeline, its learned baseline and "
                                "the recording into one project file.");
        none->setWordWrap(true);
        none->setProperty("role", "hint");
        recentList_->addWidget(none);
    }
}

void StartPage::refreshTutorials() {
    while (QLayoutItem* it = tutorials_->takeAt(0)) {
        if (QWidget* old = it->widget()) {
            old->hide();  // deleted later: it may be the button whose click led here
            old->deleteLater();
        }
        delete it;
    }
    int i = 0;
    for (const tutorial::Tutorial& t : tutorial::all()) {
        if (!t.error.isEmpty()) continue;
        QString detail = t.summary + QString(" · %1 min").arg(t.minutes);
        const bool done = tutorial::finished(t.id);
        if (done) detail += QString::fromUtf8(" · ✓ done");
        else if (tutorial::progress(t.id) > 0) detail += QString(" · step %1 of %2").arg(tutorial::progress(t.id) + 1).arg(t.steps.size());
        auto* b = linkButton("learn", t.title, detail, done ? Theme::ok() : Theme::signal());
        const QString id = t.id;
        connect(b, &QPushButton::clicked, this, [this, id] { emit startTutorial(id); });
        tutorials_->addWidget(b, i / 3, i % 3);
        ++i;
    }
}

void StartPage::setTargetStatus(const QString& text, bool ok) {
    target_->setText(text);
    target_->setStyleSheet(QString("color: %1;").arg(ok ? Theme::ok().name() : Theme::warn().name()));
}

}  // namespace studio
