#include "mainwindow.h"
#include "signallab/engine/engine.hpp"

#include "applog.h"
#include "importer.h"
#include "report.h"
#include "comparepage.h"
#include "console.h"
#include "demo.h"
#include "filterpage.h"
#include "learnerpage.h"
#include "icons.h"
#include "livepage.h"
#include "pinspage.h"
#include "pipelinepage.h"
#include "preferences.h"
#include "projectbrowser.h"
#include "pythonblocks.h"
#include "pythoneditor.h"
#include "qnxpage.h"
#include "project.h"
#include "shell.h"
#include "startpage.h"
#include "targetpage.h"
#include "theme.h"
#include "tutorial.h"
#include "ui.h"
#include "workspacepage.h"

#include "signallab/build_info.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QDesktopServices>
#include <QUrl>
#include <QMimeData>
#include <QDropEvent>
#include <QDragEnterEvent>
#include <QShortcut>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace studio {

namespace {

// Holds one page. The page fills the visible area and only scrolls when the window is smaller
// than the page's minimum size. (QScrollArea's own resizing follows the height-for-width of
// word-wrapping labels, which made pages taller than needed and scroll on small screens.)
class PageScroll : public QScrollArea {
public:
    explicit PageScroll(QWidget* page) {
        setWidget(page);
        setWidgetResizable(false);
        setFrameShape(QFrame::NoFrame);
        page->installEventFilter(this);
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QScrollArea::resizeEvent(e);
        fit();
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == widget() && e->type() == QEvent::LayoutRequest) fit();
        return QScrollArea::eventFilter(o, e);
    }

private:
    void fit() {
        QWidget* page = widget();
        if (!page) return;
        const QSize min = page->minimumSizeHint().expandedTo(page->minimumSize());
        const QSize view = maximumViewportSize();
        QSize size(std::max(view.width(), min.width()), std::max(view.height(), min.height()));
        // A horizontal scroll bar takes height from the view, a vertical one width.
        if (size.width() > view.width()) size.setHeight(std::max(min.height(), view.height() - horizontalScrollBar()->sizeHint().height()));
        if (size.height() > view.height()) size.setWidth(std::max(min.width(), view.width() - verticalScrollBar()->sizeHint().width()));
        if (page->size() != size) page->resize(size);
    }
};

// The toolstrip tab that belongs to each page.
int tabFor(int page) {
    switch (page) {
    case MainWindow::Workspace:
    case MainWindow::Filters: return MainWindow::AnalyzeTab;
    case MainWindow::Pipeline:
    case MainWindow::Pins:
    case MainWindow::Learner: return MainWindow::PipelineTab;
    case MainWindow::Live:
    case MainWindow::Qnx: return MainWindow::LiveTab;
    default: return MainWindow::HomeTab;
    }
}

QToolBar* fixedBar(const QString& name) {
    auto* t = new QToolBar(name);
    t->setObjectName(name);
    t->setMovable(false);
    t->setFloatable(false);
    t->setContextMenuPolicy(Qt::PreventContextMenu);
    return t;
}

}  // namespace

MainWindow::MainWindow() {
    setObjectName("mainWindow");
    setAcceptDrops(true);  // recordings dropped on the window are imported
    project_ = new Project(this);
    workspace_ = new WorkspacePage(project_);
    pipeline_ = new PipelinePage(project_);
    target_ = new TargetPage;
    live_ = new LivePage(project_, target_);
    filters_ = new FilterPage(project_, pipeline_, workspace_);
    pins_ = new PinsPage(project_, pipeline_);
    compare_ = new ComparePage(project_, target_);
    qnx_ = new QnxPage(project_, target_);
    start_ = new StartPage;
    learner_ = new LearnerPage(project_, pipeline_);

    stack_ = new QStackedWidget;
    // Same order as the Page enum.
    for (QWidget* w : {static_cast<QWidget*>(start_), static_cast<QWidget*>(workspace_), static_cast<QWidget*>(pipeline_),
                       static_cast<QWidget*>(filters_), static_cast<QWidget*>(pins_), static_cast<QWidget*>(live_),
                       static_cast<QWidget*>(compare_), static_cast<QWidget*>(qnx_), static_cast<QWidget*>(target_),
                       static_cast<QWidget*>(learner_)}) {
        w->setContentsMargins(14, 10, 14, 10);
        // On a small screen a page scrolls instead of making the window larger than the screen.
        stack_->addWidget(new PageScroll(w));
    }

    auto* central = new QWidget;
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    caption_ = new QLabel;  // demo captions (signallab-studio --demo)
    caption_->setWordWrap(true);
    caption_->setStyleSheet(QString("background:%1; color:" + Theme::onAccent().name() + "; font-size:15pt; font-weight:600; padding:10px 18px;")
                                .arg(Theme::accentDeep().name()));
    caption_->hide();
    outer->addWidget(caption_);
    outer->addWidget(stack_, 1);
    setCentralWidget(central);

    // Navigation (left)
    nav_ = new NavBar;
    nav_->addPage(Start, "home", "Start", "Examples, recent projects, guided demo (Ctrl+1)");
    nav_->addGroup("Design");
    nav_->addPage(Workspace, "wave", "Workspace", "Recordings: signal, spectrogram, spectrum (Ctrl+2)");
    nav_->addPage(Pipeline, "pipeline", "Pipeline", "Blocks, settings, data flow, local runs (Ctrl+3)");
    nav_->addPage(Filters, "filter", "Filter design", "Butterworth and FIR design on the recording (Ctrl+4)");
    nav_->addPage(Pins, "chip", "Pins", "Raspberry Pi pins and safe states (Ctrl+5)");
    nav_->addPage(Learner, "learn", "Learner", "Compare AI blocks on labelled data and use the best one");
    nav_->addGroup("Run");
    nav_->addPage(Live, "live", "Live", "Deploy and watch the real-time run (Ctrl+6)");
    nav_->addPage(Compare, "compare", "Compare", "Windows and QNX, output by output (Ctrl+7)");
    nav_->addPage(Qnx, "server", "QNX", "Threads, system log, priority experiment (Ctrl+8)");
    nav_->addGroup("Setup");
    nav_->addPage(Target, "link", "Target", "The QNX 8.0 virtual machine (Ctrl+9)");
    nav_->finish();
    auto* navBar = fixedBar("navbar");
    navBar->addWidget(nav_);
    addToolBar(Qt::LeftToolBarArea, navBar);
    connect(nav_, &NavBar::pageRequested, this, &MainWindow::showPage);
    for (int i = 0; i < 9; ++i) {
        auto* sc = new QShortcut(QKeySequence(Qt::CTRL | static_cast<Qt::Key>(Qt::Key_1 + i)), this);
        connect(sc, &QShortcut::activated, this, [this, i] { showPage(i); });
    }

    // Docks
    browser_ = new ProjectBrowser(project_);
    browserDock_ = new QDockWidget("Browser");
    browserDock_->setObjectName("browserDock");
    browserDock_->setWidget(browser_);
    browserDock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    browserDock_->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);
    browser_->setMinimumWidth(210);
    addDockWidget(Qt::LeftDockWidgetArea, browserDock_);
    console_ = new ConsoleView;
    consoleDock_ = new QDockWidget("Console");
    consoleDock_->setObjectName("consoleDock");
    consoleDock_->setWidget(console_);
    consoleDock_->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::RightDockWidgetArea);
    consoleDock_->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);
    addDockWidget(Qt::BottomDockWidgetArea, consoleDock_);
    consoleDock_->hide();
    pyEditor_ = new PythonEditor(project_);
    pyDock_ = new QDockWidget("Python editor");
    pyDock_->setObjectName("pythonDock");
    pyDock_->setWidget(pyEditor_);
    pyDock_->setAllowedAreas(Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea | Qt::LeftDockWidgetArea);
    pyDock_->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    addDockWidget(Qt::RightDockWidgetArea, pyDock_);
    pyDock_->hide();
    tutorialDock_ = new QDockWidget("Tutorial");
    tutorialDock_->setObjectName("tutorialDock");
    tutorial_ = new TutorialPanel(this);
    tutorialDock_->setWidget(tutorial_);
    tutorialDock_->setAllowedAreas(Qt::RightDockWidgetArea | Qt::LeftDockWidgetArea);
    tutorialDock_->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    addDockWidget(Qt::RightDockWidgetArea, tutorialDock_);
    tutorialDock_->hide();
    // Closed with its title-bar button: end the tutorial (its progress is kept).
    connect(tutorialDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (!visible && tutorialDock_->isHidden() && tutorial_->active()) tutorial_->stop();
    });
    connect(tutorial_, &TutorialPanel::progressChanged, this, [this] { start_->refreshTutorials(); });
    connect(learner_, &LearnerPage::usedInPipeline, this, [this](int row) {
        showPage(Pipeline);
        pipeline_->selectBlock(row);
    });
    connect(pipeline_, &PipelinePage::editPython, this, [this](int row) {
        pyEditor_->open(row);
        pyDock_->show();
        pyDock_->raise();
        resizeDocks({pyDock_}, {std::max(420, width() / 3)}, Qt::Horizontal);
    });
    connect(pyEditor_, &PythonEditor::applied, this, [this](int row, const QString& code, const QString& spec) {
        pipeline_->setPythonCode(row, code, nlohmann::json::parse(spec.toStdString(), nullptr, false));
    });
    resizeDocks({consoleDock_}, {140}, Qt::Vertical);

    connect(browser_, &ProjectBrowser::openPipeline, this, [this](const QString& f) { loadExample(f); });
    connect(browser_, &ProjectBrowser::openRecording, this, [this](const QString& p) {
        workspace_->openRecording(p);
        showPage(Workspace);
    });
    connect(browser_, &ProjectBrowser::insertBlock, this, [this](const QString& type) {
        showPage(Pipeline);
        const int row = pipeline_->insertBlock(type.toStdString(), nlohmann::json::object());
        postConsole(ConsoleLevel::Info, QString("Added block %1 at position %2").arg(type).arg(row + 1));
    });
    connect(browser_, &ProjectBrowser::insertPythonBlock, this, [this](const QString& path) {
        showPage(Pipeline);
        pipeline_->addPythonBlock(path);
    });
    connect(browser_, &ProjectBrowser::insertOnnxModel, this, [this](const QString& path) {
        showPage(Pipeline);
        pipeline_->addOnnxBlock(path);
    });
    connect(browser_, &ProjectBrowser::showBlock, this, &MainWindow::selectBlock);
    connect(browser_, &ProjectBrowser::showPage, this, &MainWindow::showPage);

    // Status bar
    targetStatus_ = new QLabel("Target: not checked");
    // Errors are not only in the console: a badge counts the ones not seen yet and opens it.
    errorBadge_ = new QToolButton;
    errorBadge_->setObjectName("errorBadge");
    errorBadge_->setAutoRaise(true);
    errorBadge_->setToolTip("Errors since the console was last opened. Click to show the console.");
    errorBadge_->setStyleSheet(QString("color: %1; font-weight: 600; padding: 0 8px;").arg(Theme::alarm().name()));
    errorBadge_->hide();
    statusBar()->addPermanentWidget(errorBadge_);
    connect(errorBadge_, &QToolButton::clicked, this, [this] {
        consoleDock_->show();
        consoleDock_->raise();
        unseenErrors_ = 0;
        errorBadge_->hide();
    });
    connect(ConsoleHub::instance(), &ConsoleHub::posted, this, [this](const ConsoleHub::Line& l) {
        if (l.level != ConsoleLevel::Error) return;
        if (consoleDock_->isVisible() && !consoleDock_->visibleRegion().isEmpty()) return;
        ++unseenErrors_;
        errorBadge_->setText(QString("✗ %1 error%2").arg(unseenErrors_).arg(unseenErrors_ == 1 ? "" : "s"));
        errorBadge_->show();
    });
    statusBar()->addPermanentWidget(targetStatus_);
    statusBar()->showMessage(QString("SignalLab Studio %1 · pipelines run on Windows and on QNX 8.0")
                                 .arg(QString::fromStdString(signallab::build_info().version)));
    connect(statusBar(), &QStatusBar::messageChanged, this, [](const QString& m) {
        if (!m.isEmpty()) postConsole(ConsoleLevel::Info, m);
    });

    connect(project_, &Project::modifiedChanged, this, &MainWindow::updateTitle);
    connect(project_, &Project::loaded, this, &MainWindow::updateTitle);
    connect(project_, &Project::pipelineChanged, this, &MainWindow::updateTitle);
    auto onStatus = [this](const QString& text, bool ok) {
        targetStatus_->setText(text);
        targetStatus_->setStyleSheet(QString("color: %1; padding-right: 8px;").arg(ok ? Theme::ok().name() : Theme::warn().name()));
    };
    connect(target_, &TargetPage::status, this, onStatus);
    connect(target_, &TargetPage::status, this, [this](const QString& text, bool ok) {
        targetOk_ = ok;
        nav_->setTargetState(text, ok);
        browser_->setTargetStatus(text, ok);
        postConsole(ok ? ConsoleLevel::Good : ConsoleLevel::Warn, text);
    });
    connect(target_, &TargetPage::status, start_, &StartPage::setTargetStatus);
    connect(start_, &StartPage::openExample, this, [this](const QString& f) { loadExample(f); });
    connect(start_, &StartPage::startTutorial, this, &MainWindow::startTutorial);
    connect(start_, &StartPage::openProjectFile, this, [this](const QString& p) {
        if (maybeSave() && openProjectPath(p)) showPage(Pipeline);
    });
    connect(start_, &StartPage::openProjectDialog, this, &MainWindow::openProject);
    connect(start_, &StartPage::startDemo, this, &MainWindow::startDemo);
    connect(start_, &StartPage::goToPage, this, &MainWindow::showPage);
    connect(live_, &LivePage::status, this, onStatus);
    connect(live_, &LivePage::message, this, [](const QString& text, int level) { postConsole(static_cast<ConsoleLevel>(level), text); });
    connect(live_, &LivePage::recordingSaved, this, [this](const QString& path) {
        workspace_->openRecording(path);
        browser_->refresh();
        statusBar()->showMessage("Recording saved: " + QFileInfo(path).fileName(), 8000);
        showPage(Workspace);
    });
    connect(pipeline_, &PipelinePage::runFinished, this, [this] {
        const QString s = pipeline_->statusText();
        postConsole(s.startsWith(QChar(0x2717)) ? ConsoleLevel::Error : ConsoleLevel::Good, s);
    });
    connect(compare_, &ComparePage::finished, this, [this] {
        const QString b = compare_->bannerText();
        postConsole(b.contains("=") ? ConsoleLevel::Good : ConsoleLevel::Warn, b.isEmpty() ? compare_->statusText() : b);
    });
    // Pages that follow the project when shown; the toolstrip follows the page.
    connect(stack_, &QStackedWidget::currentChanged, this, [this](int i) {
        if (i == Filters) filters_->recompute();
        if (i == Pins) pins_->refresh();
        if (i == Learner) learner_->refreshSources();
        nav_->setCurrent(i);
        strip_->setCurrentTab(tabFor(i));
    });

    buildMenus();
    buildToolstrip();
    auto* stripBar = fixedBar("toolstrip");
    stripBar->addWidget(strip_);
    addToolBar(Qt::TopToolBarArea, stripBar);
    setMenuBar(nullptr);

    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &MainWindow::updateActions);
    timer->start(400);

    setMinimumSize(800, 500);
    resize(1500, 920);
    showPage(Start);
    updateTitle();
    updateActions();
    // Check the target in the background so its status is known without a click.
    QTimer::singleShot(800, target_, &TargetPage::check);
}

void MainWindow::buildMenus() {
    fileMenu_ = new QMenu("File", this);
    fileMenu_->addAction(Icons::get("file-new"), "New project", QKeySequence::New, this, &MainWindow::newProject);
    auto* examples = fileMenu_->addMenu(Icons::get("pipeline"), "Open example");
    const QDir ex(examplesDir());
    for (const auto& f : ex.entryList({"*.slpipe.json"}, QDir::Files, QDir::Name)) {
        examples->addAction(f, this, [this, f] {
            if (maybeSave()) openExample(f);
        });
    }
    fileMenu_->addAction(Icons::get("folder"), "Open project…", QKeySequence::Open, this, &MainWindow::openProject);
    fileMenu_->addAction(Icons::get("save"), "Save", QKeySequence::Save, this, [this] { save(false); });
    fileMenu_->addAction("Save as…", QKeySequence::SaveAs, this, [this] { save(true); });
    fileMenu_->addSeparator();
    fileMenu_->addAction(Icons::get("recording"), "Import recording…", QKeySequence("Ctrl+I"), this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Import recording", QString(),
                                                       "Recordings (*.csv *.txt *.tsv *.dat *.wav *.mat);;All files (*)");
        if (!p.isEmpty()) importRecording(p);
    });
    fileMenu_->addAction(Icons::get("book"), "Export report…", QKeySequence("Ctrl+Shift+E"), this, [this] {
        const QString base = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(project_->name() + "_report.html");
        const QString p = QFileDialog::getSaveFileName(this, "Export report", base, "HTML report (*.html);;PDF (*.pdf)");
        if (p.isEmpty()) return;
        const QString err = report::write(*this, p);
        if (err.isEmpty()) {
            postConsole(ConsoleLevel::Good, "Report written: " + QDir::toNativeSeparators(p));
            QDesktopServices::openUrl(QUrl::fromLocalFile(p));
        } else {
            postConsole(ConsoleLevel::Error, "Report: " + err);
        }
    });
    fileMenu_->addAction(Icons::get("recording"), "Open recording…", this, [this] {
        showPage(Workspace);
        workspace_->openDialog();
    });
    fileMenu_->addSeparator();
    fileMenu_->addAction(Icons::get("wrench"), "Preferences…", QKeySequence("Ctrl+,"), this, &MainWindow::showPreferences);
    fileMenu_->addSeparator();
    fileMenu_->addAction("Exit", QKeySequence::Quit, this, &QWidget::close);
    // Window-wide shortcuts of the menu entries (the menus live in the toolstrip).
    addActions(fileMenu_->actions());

    // Edit: undo / redo of pipeline edits; copy, paste, duplicate blocks. Text fields keep their
    // own Ctrl+Z / Ctrl+C / Ctrl+V (they take those keys first while they have the focus).
    editMenu_ = new QMenu("Edit", this);
    QAction* undo = editMenu_->addAction("Undo", QKeySequence::Undo, this, [this] { project_->undo(); });
    undo->setObjectName("actionUndo");
    QAction* redo = editMenu_->addAction("Redo", QKeySequence("Ctrl+Y"), this, [this] { project_->redo(); });
    redo->setObjectName("actionRedo");
    redo->setShortcuts({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")});
    editMenu_->addSeparator();
    auto onPipeline = [this](auto f) {
        return [this, f] {
            if (currentPage() != Pipeline) return;
            f();
        };
    };
    editMenu_->addAction("Copy block", QKeySequence::Copy, this, onPipeline([this] {
        if (!pipeline_->copySelected().isEmpty()) statusBar()->showMessage("Block copied", 3000);
    }));
    editMenu_->addAction("Paste block", QKeySequence::Paste, this, onPipeline([this] {
        if (pipeline_->pasteBlock() < 0) statusBar()->showMessage("The clipboard holds no SignalLab block", 4000);
    }));
    editMenu_->addAction("Duplicate block", QKeySequence("Ctrl+D"), this, onPipeline([this] { pipeline_->duplicateSelected(); }));
    auto history = [this, undo, redo] {
        undo->setEnabled(project_->canUndo());
        redo->setEnabled(project_->canRedo());
    };
    connect(project_, &Project::historyChanged, this, history);
    history();
    addActions(editMenu_->actions());

    viewMenu_ = new QMenu("View", this);
    QAction* b = browserDock_->toggleViewAction();
    b->setIcon(Icons::get("panel-left"));
    b->setShortcut(QKeySequence("Ctrl+B"));
    QAction* c = consoleDock_->toggleViewAction();
    c->setIcon(Icons::get("console"));
    c->setShortcut(QKeySequence("Ctrl+J"));
    viewMenu_->addAction(b);
    viewMenu_->addAction(c);
    QAction* pe = pyDock_->toggleViewAction();
    pe->setIcon(Icons::get("console"));
    pe->setShortcut(QKeySequence("Ctrl+E"));
    viewMenu_->addAction(pe);
    viewMenu_->addSeparator();
    viewMenu_->addAction("Collapse or expand the toolstrip", QKeySequence("Ctrl+F1"), this, [this] { strip_->setCollapsed(!strip_->collapsed()); });
    viewMenu_->addAction("Reset layout", this, [this] {
        browserDock_->show();
        consoleDock_->hide();
        addDockWidget(Qt::LeftDockWidgetArea, browserDock_);
        addDockWidget(Qt::BottomDockWidgetArea, consoleDock_);
        strip_->setCollapsed(false);
    });
    addActions(viewMenu_->actions());

    helpMenu_ = new QMenu("Help", this);
    helpMenu_->addAction(Icons::get("demo"), "Guided demo on QNX 8.0", this, [this] { startDemo(true); });
    helpMenu_->addAction(Icons::get("demo"), "Guided demo on the Windows simulator", this, [this] { startDemo(false); });
    helpMenu_->addSeparator();
    {
        QMenu* tm = helpMenu_->addMenu(Icons::get("learn"), "Tutorials");
        tm->addAction("All tutorials…", QKeySequence("F1"), this, [this] { showTutorials(); });
        tm->addSeparator();
        for (const tutorial::Tutorial& t : tutorial::all()) {
            if (!t.error.isEmpty()) continue;
            const QString id = t.id;
            tm->addAction(t.title, this, [this, id] { startTutorial(id); });
        }
        addActions(tm->actions());
    }
    helpMenu_->addSeparator();
#if defined(Q_OS_WIN)
    helpMenu_->addAction(Icons::get("folder"), "Open .slproj files with SignalLab Studio", this, [this] {
        const QString err = registerFileTypes();
        if (err.isEmpty()) postConsole(ConsoleLevel::Good, "SignalLab projects (.slproj) now open with this Studio (for your Windows user)");
        else warn(this, "File association", err);
    });
#endif
    helpMenu_->addAction(Icons::get("help"), "About SignalLab Studio", this, [this] { showAbout(); });
}

QString MainWindow::aboutText() {
    const auto bi = signallab::build_info();
    const QString licences = QDir(QCoreApplication::applicationDirPath()).filePath("licenses");
    return QString("<b>QNX SignalLab Studio %1</b>"
                   "<p>Design predictive-maintenance pipelines on Windows, deploy them to QNX 8.0 and watch them run "
                   "in real time.</p>"
                   "<table cellspacing=4>"
                   "<tr><td>Studio and runtime</td><td>%1 (%2, %3 %4, C++ %5)</td></tr>"
                   "<tr><td>Qt</td><td>%6 (run time %7), LGPL-3.0</td></tr>"
                   "<tr><td>Target</td><td>QNX SDP 8.0, x86_64 and aarch64le</td></tr>"
                   "<tr><td>Pipeline format</td><td>%8</td></tr>"
                   "<tr><td>ONNX</td><td>SignalLab's own interpreter, opsets 7 to 23, ai.onnx.ml 1 to 5</td></tr>"
                   "</table>"
                   "<p><b>Licences</b>: SignalLab is open source under the MIT licence. It uses pocketfft (BSD-3-Clause, "
                   "with a small patch), nlohmann/json (MIT), doctest (MIT, tests only), Qt 6 (LGPL-3.0, dynamically "
                   "linked, replaceable) and the Microsoft Visual C++ runtime (redistributable). The texts are in "
                   "<a href=\"%9\">licenses</a> and THIRD_PARTY_NOTICES.md.</p>")
        .arg(QString::fromStdString(bi.version), QString::fromStdString(bi.build_type), QString::fromStdString(bi.compiler_id),
             QString::fromStdString(bi.compiler_version))
        .arg(bi.cxx_standard)
        .arg(QT_VERSION_STR, qVersion(), QString::fromStdString(signallab::engine::kPipelineFormat),
             QUrl::fromLocalFile(licences).toString());
}

void MainWindow::showAbout() {
    QMessageBox box(QMessageBox::Information, "About SignalLab Studio", aboutText(), QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.setTextInteractionFlags(Qt::TextBrowserInteraction);
    box.setIconPixmap(windowIcon().pixmap(64, 64));
    box.exec();
}

QString MainWindow::registerFileTypes() {
#if defined(Q_OS_WIN)
    // Per-user file association (HKCU\Software\Classes): no administrator rights needed
    QSettings cls("HKEY_CURRENT_USER\\Software\\Classes", QSettings::NativeFormat);
    const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    cls.setValue(".slproj/Default", "SignalLab.Project");
    cls.setValue("SignalLab.Project/Default", "SignalLab project");
    cls.setValue("SignalLab.Project/DefaultIcon/Default", "\"" + exe + "\",0");
    cls.setValue("SignalLab.Project/shell/open/command/Default", "\"" + exe + "\" \"%1\"");
    cls.sync();
    if (cls.status() != QSettings::NoError) return "Windows refused the change (" + QString::number(cls.status()) + ").";
    return {};
#else
    return "File associations are set up by the desktop environment.";
#endif
}

void MainWindow::buildToolstrip() {
    strip_ = new Toolstrip;
    strip_->addMenu("File", fileMenu_);
    strip_->addMenu("Edit", editMenu_);
    strip_->addMenu("View", viewMenu_);
    strip_->addMenu("Help", helpMenu_);
    const int home = strip_->addTab("HOME");
    const int pipe = strip_->addTab("PIPELINE");
    const int analyze = strip_->addTab("ANALYZE");
    const int live = strip_->addTab("LIVE");
    auto on = [this](QToolButton* b, auto f) { connect(b, &QToolButton::clicked, this, f); };

    // HOME
    QWidget* g = strip_->addGroup(home, "File");
    on(strip_->addButton(g, "file-new", "New", "An empty pipeline"), [this] { newProject(); });
    on(strip_->addButton(g, "folder", "Open", "Open a project or pipeline file"), [this] { openProject(); });
    on(strip_->addButton(g, "save", "Save", "Pipeline, pins, learned baseline and recording in one project file"), [this] { save(false); });
    g = strip_->addGroup(home, "Run");
    on(strip_->addButton(g, "play", "Run", "Run the pipeline on Windows with the simulated board"), [this] {
        showPage(Pipeline);
        pipeline_->runLocal();
    });
    on(strip_->addButton(g, "deploy", "Deploy", "Deploy to the QNX 8.0 target and run in real time"), [this] {
        showPage(Live);
        live_->deployTo(false);
    });
    on(strip_->addButton(g, "monitor", "Simulate", "Run live on the Windows simulator (no QNX)"), [this] {
        showPage(Live);
        live_->deployTo(true);
    });
    on(strip_->addButton(g, "stop", "Stop", "Stop the live run"), [this] { live_->stopRun(); });
    g = strip_->addGroup(home, "Verify");
    on(strip_->addButton(g, "compare", "Compare", "The same pipeline and scenario on Windows and QNX, output by output"), [this] {
        showPage(Compare);
        compare_->run(targetOk_);
    });
    g = strip_->addGroup(home, "Learn");
    QToolButton* demo = strip_->addButton(g, "demo", "Demo", "About two minutes with captions");
    auto* demoMenu = new QMenu(demo);
    demoMenu->addAction("Guided demo on QNX 8.0", this, [this] { startDemo(true); });
    demoMenu->addAction("Guided demo on the Windows simulator", this, [this] { startDemo(false); });
    demo->setMenu(demoMenu);
    demo->setPopupMode(QToolButton::InstantPopup);
    on(strip_->addButton(g, "learn", "Tutorials", "Step-by-step tutorials in Studio (F1)"), [this] { showTutorials(); });
    g = strip_->addGroup(home, "View");
    QToolButton* bb = strip_->addButton(g, "panel-left", "Browser", "Project, pipelines, recordings, blocks, models, targets (Ctrl+B)");
    bb->setDefaultAction(browserDock_->toggleViewAction());
    bb->setText("Browser");
    QToolButton* cb = strip_->addButton(g, "console", "Console", "Messages of every page (Ctrl+J)");
    cb->setDefaultAction(consoleDock_->toggleViewAction());
    cb->setText("Console");

    // PIPELINE
    g = strip_->addGroup(pipe, "Build");
    on(strip_->addButton(g, "check", "Validate", "Check the pipeline with the engine that runs on QNX"), [this] {
        showPage(Pipeline);
        const QString err = pipeline_->validate();
        postConsole(err.isEmpty() ? ConsoleLevel::Good : ConsoleLevel::Error, err.isEmpty() ? pipeline_->statusText() : err);
    });
    on(strip_->addButton(g, "flow", "Data flow", "The pipeline as a diagram"), [this] {
        showPage(Pipeline);
        pipeline_->showDataFlow();
    });
    on(strip_->addButton(g, "chip", "Pins", "Raspberry Pi pins and safe states"), [this] { showPage(Pins); });
    g = strip_->addGroup(pipe, "Learn");
    on(strip_->addButton(g, "learn", "Learn", "Learn the baseline of the fittable blocks from healthy data"), [this] {
        showPage(Pipeline);
        pipeline_->learnBaseline();
    });
    g = strip_->addGroup(pipe, "AI");
    on(strip_->addButton(g, "learn", "Train", "Train the selected Python block and check it against the C++ engine"),
       [this] { pipeline_->trainPython(pipeline_->selectedBlock()); });
    on(strip_->addButton(g, "file-new", "ONNX", "Import a trained ONNX model (PyTorch, Keras, scikit-learn, MATLAB) as a block"),
       [this] { importOnnx(); });
    on(strip_->addButton(g, "console", "Edit code", "The selected Python block's code"), [this] { emit pipeline_->editPython(pipeline_->selectedBlock()); });
    QToolButton* pyb = strip_->addButton(g, "help", "Python", "Python for designing blocks: check, set up, choose");
    auto* pyMenu = new QMenu(pyb);
    pythonMenu(pyMenu);
    pyb->setMenu(pyMenu);
    pyb->setPopupMode(QToolButton::InstantPopup);
    g = strip_->addGroup(pipe, "Run");
    on(strip_->addButton(g, "play", "Run", "Run on Windows with the simulated board"), [this] {
        showPage(Pipeline);
        pipeline_->runLocal();
    });
    on(strip_->addButton(g, "deploy", "Deploy", "Deploy to the QNX 8.0 target"), [this] {
        showPage(Live);
        live_->deployTo(false);
    });

    // ANALYZE
    g = strip_->addGroup(analyze, "Data");
    on(strip_->addButton(g, "recording", "Open", "Open a CSV recording"), [this] {
        showPage(Workspace);
        workspace_->openDialog();
    });
    on(strip_->addButton(g, "wave", "Example", "The recording of a wearing bearing"), [this] {
        openExampleRecording();
        showPage(Workspace);
    });
    g = strip_->addGroup(analyze, "Design");
    on(strip_->addButton(g, "filter", "Filter", "Design a Butterworth or FIR filter on the recording"), [this] { showPage(Filters); });
    g = strip_->addGroup(analyze, "View");
    QToolButton* sg = strip_->addButton(g, "spectrogram", "Spectrogram", "Show or hide the spectrogram");
    sg->setCheckable(true);
    sg->setChecked(true);
    connect(sg, &QToolButton::toggled, this, [this](bool v) {
        workspace_->setSpectrogramVisible(v);
        showPage(Workspace);
    });

    // LIVE
    g = strip_->addGroup(live, "Run");
    on(strip_->addButton(g, "deploy", "Deploy", "Deploy to the QNX 8.0 target"), [this] {
        showPage(Live);
        live_->deployTo(false);
    });
    on(strip_->addButton(g, "monitor", "Simulate", "Run on the Windows simulator"), [this] {
        showPage(Live);
        live_->deployTo(true);
    });
    on(strip_->addButton(g, "stop", "Stop", "Stop the run"), [this] { live_->stopRun(); });
    g = strip_->addGroup(live, "Alarm");
    on(strip_->addButton(g, "bell", "Acknowledge", "Clear a latched alarm and leave the safe state"), [this] { live_->acknowledge(); });
    g = strip_->addGroup(live, "Faults (simulated plant)");
    on(strip_->addButton(g, "zap", "Imbalance", "Rotor imbalance (amount set on the Live page)"), [this] { live_->applyScenario("imbalance"); });
    on(strip_->addButton(g, "zap", "Bearing", "Outer-race bearing defect"), [this] { live_->applyScenario("bearing"); });
    on(strip_->addButton(g, "gauge", "Wear", "Growing bearing wear: the remaining useful life counts down"), [this] { live_->applyScenario("wear"); });
    on(strip_->addButton(g, "power", "Sensor stall", "The accelerometer stops delivering data"), [this] { live_->applyScenario("sensor_stall"); });
    on(strip_->addButton(g, "wrench", "Repair", "A healthy fan"), [this] { live_->applyScenario("reset"); });
    g = strip_->addGroup(live, "Safety");
    on(strip_->addButton(g, "shield", "Kill runtime", "QNX: SIGKILL the runtime; the board watchdog applies the safe outputs"),
       [this] { live_->killRuntime(); });
    g = strip_->addGroup(live, "Data");
    QToolButton* rec = strip_->addButton(g, "record", "Record", "Record the full-resolution sensor stream");
    rec->setCheckable(true);
    connect(rec, &QToolButton::clicked, this, [this](bool on) { live_->record(on); });
    g = strip_->addGroup(live, "QNX");
    on(strip_->addButton(g, "server", "Threads", "Threads, priorities and the system log on the target"), [this] {
        showPage(Qnx);
        qnx_->refresh();
    });
    on(strip_->addButton(g, "gauge", "Priority test", "The pipeline above and below a CPU load"), [this] {
        showPage(Qnx);
        qnx_->runExperiment();
    });
}

void MainWindow::updateActions() {
    const bool running = live_->running();
    for (QToolButton* b : strip_->buttons()) {
        const QString t = b->text();
        if (t == "Deploy" || t == "Simulate") b->setEnabled(!running);
        else if (t == "Stop" || t == "Acknowledge" || t == "Record")
            b->setEnabled(running);
        else if (t == "Imbalance" || t == "Bearing" || t == "Wear" || t == "Sensor stall" || t == "Repair")
            b->setEnabled(running && live_->usesBoard());  // faults of the simulated plant only
        else if (t == "Kill runtime") b->setEnabled(running && !live_->localMode() && live_->usesBoard());
        else if (t == "Compare") b->setEnabled(!compare_->running());
        else if (t == "Priority test") b->setEnabled(!qnx_->experimentRunning() && !running);
        else if (t == "ONNX") b->setEnabled(true);
        else if (t == "Train" || t == "Edit code") {
            const int r = pipeline_->selectedBlock();
            const auto& bl = project_->pipeline()["blocks"];
            const bool py = r >= 0 && r < static_cast<int>(bl.size()) &&
                            bl[r].value("params", nlohmann::json::object()).contains("python");
            b->setEnabled(py && !(t == "Train" && pipeline_->training()));
        }
    }
    if (QToolButton* r = strip_->button("Record")) {
        if (r->isChecked() != live_->isRecording()) r->setChecked(live_->isRecording());
    }
    if (!running) nav_->setRunState("Not running", Theme::faint());
    else if (live_->alarmActive()) nav_->setRunState("ALARM", Theme::alarm());
    else if (!live_->safeState().isEmpty()) nav_->setRunState("Safe state", Theme::warn());
    else nav_->setRunState(live_->localMode() ? "Live on Windows" : "Live on QNX", Theme::signal());
}

void MainWindow::pythonMenu(QMenu* m) {
    m->addAction("Check Python", this, [this] {
        auto* w = new QFutureWatcher<python::Check>(this);
        connect(w, &QFutureWatcher<python::Check>::finished, this, [this, w] {
            const python::Check c = w->result();
            w->deleteLater();
            postConsole(c.ok ? ConsoleLevel::Good : ConsoleLevel::Warn, c.text);
            inform(this, "Python", c.text + "\n\nInterpreter: " + (python::interpreter().isEmpty() ? QString("none") : python::interpreter()) +
                                       "\nSDK: " + python::sdkDir());
        });
        w->setFuture(QtConcurrent::run([] {
            python::setInterpreter(QSettings().value("python/interpreter").toString());  // re-check
            return python::check();
        }));
    });
    m->addAction("Set up Python (downloads packages)…", this, [this] {
        if (!quietMode() && QMessageBox::question(this, "Set up Python",
                                                  "Create a Python environment in Documents\\SignalLab\\python and install NumPy, "
                                                  "SciPy and scikit-learn (downloads about 100 MB)?") != QMessageBox::Yes) {
            return;
        }
        postConsole(ConsoleLevel::Info, "Setting up Python…");
        auto* w = new QFutureWatcher<python::Check>(this);
        connect(w, &QFutureWatcher<python::Check>::finished, this, [this, w] {
            const python::Check c = w->result();
            w->deleteLater();
            postConsole(c.ok ? ConsoleLevel::Good : ConsoleLevel::Error, "Python set-up: " + c.text);
            inform(this, "Set up Python", c.text);
        });
        w->setFuture(QtConcurrent::run([] {
            return python::setupEnvironment([](const QString& s) { postConsole(ConsoleLevel::Info, s); });
        }));
    });
    m->addAction("Choose interpreter…", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Python interpreter", QString(), "python.exe (python.exe)");
        if (p.isEmpty()) return;
        python::setInterpreter(p);
        postConsole(ConsoleLevel::Info, "Python interpreter: " + p);
    });
}

void MainWindow::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    if (!firstShow_) return;
    firstShow_ = false;
    // Automated runs (selftest, screenshots, demo) always use the default layout.
    const QByteArray state = quietMode() ? QByteArray() : QSettings().value("shell/state").toByteArray();
    if (state.isEmpty() || !restoreState(state)) {
        // The Browser only when the pages keep enough width.
        browserDock_->setVisible(width() >= 1450);
        resizeDocks({browserDock_}, {235}, Qt::Horizontal);
        consoleDock_->hide();
        strip_->setCollapsed(height() < 800);
    }
}

QString MainWindow::examplesDir() {
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString& c : {app + "/examples", app + "/../../examples", app + "/../examples"}) {
        if (QFileInfo::exists(c + "/fan_monitor.slpipe.json")) return QDir(c).absolutePath();
    }
    return QString();
}

bool MainWindow::openExample(const QString& fileName) {
    const QString dir = examplesDir();
    if (dir.isEmpty()) return false;
    try {
        project_->fromPipelineFile(QDir(dir).filePath(fileName));
        postConsole(ConsoleLevel::Info, "Opened example " + fileName);
        lastExample_ = QFileInfo(fileName).fileName().section('.', 0, 0);
        ++examplesOpened_;
        return true;
    } catch (const std::exception& e) {
        warn(this, "Open example", e.what());
        return false;
    }
}

void MainWindow::importOnnx() {
    QString dir = QSettings().value("onnx/lastDir").toString();
    if (dir.isEmpty()) dir = QDir(examplesDir()).filePath("models");
    const QString path = QFileDialog::getOpenFileName(this, "Import an ONNX model", dir, "ONNX models (*.onnx)");
    if (path.isEmpty()) return;
    if (!quietMode()) QSettings().setValue("onnx/lastDir", QFileInfo(path).absolutePath());
    showPage(Pipeline);
    if (pipeline_->addOnnxBlock(path) >= 0) {
        statusBar()->showMessage("Imported " + QFileInfo(path).fileName() + ": select its input, then Check against ONNX Runtime", 10000);
    }
}

bool MainWindow::loadExample(const QString& f) {
    if (!maybeSave() || !openExample(f)) return false;
    if (f == "fan_monitor.slpipe.json") openExampleRecording();
    showPage(Pipeline);
    return true;
}

void MainWindow::startTutorial(const QString& id) {
    showTutorials();
    tutorial_->start(id);
}

void MainWindow::showTutorials() {
    const bool wasHidden = tutorialDock_->isHidden();
    tutorialDock_->show();
    tutorialDock_->raise();
    if (wasHidden && !tutorialDock_->isFloating()) resizeDocks({tutorialDock_}, {std::clamp(width() / 4, 320, 400)}, Qt::Horizontal);
    if (!tutorial_->active()) tutorial_->showList();
}

void MainWindow::showPage(int index) {
    if (index < 0 || index >= stack_->count()) return;
    stack_->setCurrentIndex(index);
    nav_->setCurrent(index);
    strip_->setCurrentTab(tabFor(index));
}

int MainWindow::currentPage() const { return stack_->currentIndex(); }

void MainWindow::selectBlock(const QString& id) {
    const int row = pipeline_->rowOf(id);
    showPage(Pipeline);
    if (row >= 0) pipeline_->selectBlock(row);
}

void MainWindow::openExampleRecording() {
    const QString path = QDir(examplesDir()).filePath("recordings/fan_bearing_wear.csv");
    if (!examplesDir().isEmpty() && QFileInfo::exists(path)) workspace_->openRecording(path);
}

void MainWindow::startDemo(bool onQnx) {
    if (demoRunning_ || !maybeSave()) return;
    demoRunning_ = true;
    runDemo(*this, onQnx, [this] {
        setCaption("");
        showPage(Start);
        demoRunning_ = false;
    });
}

void MainWindow::setCaption(const QString& text) {
    caption_->setText(text);
    caption_->setVisible(!text.isEmpty());
}

void MainWindow::updateTitle() {
    setWindowTitle(QString("%1%2 — SignalLab Studio").arg(project_->name(), project_->modified() ? " *" : ""));
}

void MainWindow::importRecording(const QString& path) {
    bool signallab = false;
    if (path.endsWith(".csv", Qt::CaseInsensitive)) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) signallab = QString::fromUtf8(f.read(4096)).contains("# fs=");
    }
    QString open = path;
    if (!signallab) {
        ImportDialog d(path, this);
        if (d.exec() != QDialog::Accepted) return;
        open = d.outputPath();
        postConsole(ConsoleLevel::Good, "Imported " + QFileInfo(path).fileName() + " as " + QDir::toNativeSeparators(open));
    }
    workspace_->openRecording(open);
    showPage(Workspace);
    browser_->refresh();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    for (const QUrl& u : e->mimeData()->urls()) {
        if (u.isLocalFile() && importer::isRecordingFile(u.toLocalFile())) {
            e->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::dropEvent(QDropEvent* e) {
    for (const QUrl& u : e->mimeData()->urls()) {
        if (u.isLocalFile() && importer::isRecordingFile(u.toLocalFile())) {
            importRecording(u.toLocalFile());
            e->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::showPreferences() {
    PreferencesDialog d(this);
    connect(&d, &PreferencesDialog::targetSettingsChanged, this, [this] { target_->reloadSettings(); });
    connect(&d, &PreferencesDialog::layoutResetRequested, this, [this] {
        QSettings().remove("shell/state");
        browserDock_->show();
        consoleDock_->hide();
        statusBar()->showMessage("Window layout reset", 5000);
    });
    d.exec();
}

bool MainWindow::maybeSave() {
    pipeline_->applyEdits();  // settings changed on the Pipeline page but not saved there
    if (!project_->modified() || quietMode()) return true;
    const auto b = QMessageBox::question(this, "Unsaved changes", "Save the current project first?",
                                         QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (b == QMessageBox::Cancel) return false;
    if (b == QMessageBox::Save) return save(false);
    return true;
}

void MainWindow::newProject() {
    if (!maybeSave()) return;
    Project fresh;
    project_->setPipeline(fresh.pipeline());
    project_->setLearned(nlohmann::json::object());
    showPage(Pipeline);
}

void MainWindow::openProject() {
    if (!maybeSave()) return;
    const QString p = QFileDialog::getOpenFileName(this, "Open project", QString(),
                                                   "SignalLab projects (*.slproj);;Pipelines (*.slpipe.json *.json)");
    if (p.isEmpty()) return;
    if (openProjectPath(p)) showPage(Pipeline);
}

bool MainWindow::openProjectPath(const QString& p) {
    try {
        if (p.endsWith(".slproj")) project_->load(p);
        else project_->fromPipelineFile(p);
        if (!project_->recording().isEmpty() && QFileInfo::exists(project_->recording())) {
            workspace_->openRecording(project_->recording());
        }
        StartPage::addRecentProject(QFileInfo(p).absoluteFilePath());
        start_->refreshRecent();
        postConsole(ConsoleLevel::Info, "Opened " + QFileInfo(p).fileName());
        return true;
    } catch (const std::exception& e) {
        warn(this, "Open project", e.what());
        return false;
    }
}

bool MainWindow::save(bool saveAs) {
    pipeline_->applyEdits();
    QString p = project_->path();
    if (saveAs || p.isEmpty()) {
        p = QFileDialog::getSaveFileName(this, "Save project", project_->name() + ".slproj", "SignalLab projects (*.slproj)");
        if (p.isEmpty()) return false;
    }
    try {
        project_->save(p);
        StartPage::addRecentProject(QFileInfo(p).absoluteFilePath());
        start_->refreshRecent();
        statusBar()->showMessage("Saved " + QFileInfo(p).fileName(), 5000);
        return true;
    } catch (const std::exception& e) {
        warn(this, "Save project", e.what());
        return false;
    }
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    if (!quietMode()) QSettings().setValue("shell/state", saveState());
    e->accept();
}

}  // namespace studio
