// SignalLab Studio: design predictive-maintenance pipelines on Windows, deploy them to
// QNX 8.0 and watch them run.
//
//   signallab-studio            normal start (opens the fan_monitor example)
//   signallab-studio --version | --help
//   signallab-studio --smoke    load the example, validate it, run it briefly on the
//                               simulated board, exit 0 on success (used by tests)
//   signallab-studio --selftest [--qnx]
//                               drive the UI like a user and check the results
//   signallab-studio --screenshots DIR [--qnx]
//                               fill every page with a real scenario and save PNGs
//                               (live page on the Windows simulator, or on QNX with --qnx)
//   signallab-studio --demo [--qnx] [--demo-grab DIR]
//                               guided demo with captions, for the submission video
//   signallab-studio --make-example-onnx
//                               train examples/models/*.onnx (PyTorch, design time)
//   signallab-studio --export-codelabs DIR
//                               write the tutorials (examples/tutorials) as Markdown codelabs

#include "applog.h"
#include "comparepage.h"
#include "demo.h"
#include "filterpage.h"
#include "learnerpage.h"
#include "livepage.h"
#include "qnxpage.h"
#include "mainwindow.h"
#include "preferences.h"
#include "accessibility.h"
#include "targetlink.h"
#include "targetwizard.h"
#include "pipelinepage.h"
#include "selftest.h"
#include "story.h"
#include "pythonblocks.h"
#include "startpage.h"
#include "ui.h"
#include "workspacepage.h"
#include "project.h"
#include "theme.h"
#include "tutorial.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"

#include <QApplication>
#include <QDesktopServices>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QDir>
#include <QStandardPaths>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QGroupBox>
#include <QLocale>
#include <QPixmap>
#include <QScrollArea>
#include <QProcess>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include "signallab/build_info.hpp"

#include <cstdio>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

// Studio is a GUI program: started from a console, it has no output of its own. For the
// command-line answers it writes to the console it was started from (unless redirected).
void useParentConsole() {
#if defined(_WIN32)
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) return;  // redirected
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
    }
#endif
}

const char* kUsage =
    "Usage: signallab-studio [project.slproj | pipeline.slpipe.json] [options]\n"
    "  --version                 print the version and exit\n"
    "  --help                    this text\n"
    "  --light, --dark           colour theme for this start\n"
    "  --smoke                   load the example, run it briefly on the simulated board, exit 0 on success\n"
    "  --selftest [--qnx]        drive the UI like a user and check the results (--qnx: with the QNX target)\n"
    "  --screenshots DIR [--qnx] fill every page with a real scenario and save PNGs\n"
    "  --demo [--qnx] [--demo-grab DIR]\n"
    "                            guided demo with captions\n"
    "  --export-codelabs DIR     write the tutorials as Markdown codelabs\n"
    "  --create-target NAME [--target-ip IP] [--data-mb MB] [--vm-folder DIR]\n"
    "                            build a QNX target VM without the window (Create QNX target)\n"
    "  --story CHAPTER --story-out DIR\n"
    "                            play the codelab's chapters on the target (documentation, video)\n"
    "  --make-example-models, --make-example-onnx, --qnx-experiment\n"
    "                            maintainer tools (docs/ENVIRONMENT.md)\n";

// --version, --help and unknown options (verification F-003): returns the exit code, or -1 to go on.
int commandLine(const QStringList& args) {
    static const QStringList flags = {"--light", "--dark", "--smoke", "--selftest", "--qnx", "--qnx-experiment", "--demo",
                                      "--make-example-models", "--make-example-onnx"};
    static const QStringList withValue = {"--screenshots", "--demo-grab", "--export-codelabs", "--create-target",
                                          "--target-ip", "--data-mb", "--vm-folder", "--story", "--story-out"};
    for (int i = 1; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == "--version" || a == "-v") {
            useParentConsole();
            std::printf("SignalLab Studio %s\n", signallab::build_info().version.c_str());
            return 0;
        }
        if (a == "--help" || a == "-h" || a == "/?") {
            useParentConsole();
            std::fputs(kUsage, stdout);
            return 0;
        }
        if (withValue.contains(a)) {
            if (i + 1 >= args.size()) {
                useParentConsole();
                std::fprintf(stderr, "signallab-studio: %s needs a folder\n%s", qPrintable(a), kUsage);
                return 2;
            }
            ++i;
            continue;
        }
        if (a.startsWith('-') && !flags.contains(a)) {
            useParentConsole();
            std::fprintf(stderr, "signallab-studio: unknown option %s\n%s", qPrintable(a), kUsage);
            return 2;
        }
    }
    return -1;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("SignalLab");
    QApplication::setApplicationName("SignalLab Studio");
    if (const int rc = commandLine(QApplication::arguments()); rc >= 0) {
        std::fflush(stdout);
        std::fflush(stderr);
        return rc;
    }
    // Numbers with a decimal point everywhere: input fields as well as results, plots, files and
    // the runtime's JSON (under a decimal-comma format the fields showed "200,00 Hz" next to
    // "200.0 Hz"; verification F-032). No thousands separators in the fields.
    {
        QLocale numbers(QLocale::English, QLocale::UnitedStates);
        numbers.setNumberOptions(QLocale::OmitGroupSeparator | QLocale::RejectGroupSeparator);
        QLocale::setDefault(numbers);
    }
    studio::applog::init();
    // Started from its own folder (the Start menu, the installer): runs write their files
    // (output.recorder paths) to Documents\SignalLab instead, which is writable also when
    // SignalLab is installed for all users under Program Files.
    if (QDir(QDir::currentPath()) == QDir(QCoreApplication::applicationDirPath())) {
        const QString work = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab");
        if (QDir().mkpath(work)) QDir::setCurrent(work);
    }
    // --light / --dark override the preference (screenshots, tests)
    studio::Theme::setLight(QApplication::arguments().contains("--light") ||
                            (!QApplication::arguments().contains("--dark") && studio::PreferencesDialog::appearance() == "light"));
    studio::Theme::apply(app);
    studio::installAccessibleNames(app);
    app.setWindowIcon(QIcon(":/signallab.png"));

    const int codelabIdx = QApplication::arguments().indexOf("--export-codelabs");
    if (codelabIdx > 0) {
        if (codelabIdx + 1 >= QApplication::arguments().size()) {
            std::fprintf(stderr, "usage: signallab-studio --export-codelabs DIR\n");
            return 2;
        }
        const QString dir = QApplication::arguments().at(codelabIdx + 1);
        const int n = studio::tutorial::exportCodelabs(dir);
        if (n < 0) return 1;
        std::printf("%d codelabs written to %s\n", n, qPrintable(QDir(dir).absolutePath()));
        return 0;
    }

    const int createIdx = QApplication::arguments().indexOf("--create-target");
    if (createIdx > 0) {
        const QStringList a = QApplication::arguments();
        studio::TargetWizard::Options o;
        o.name = a.value(createIdx + 1);
        if (const int k = a.indexOf("--target-ip"); k > 0) o.ip = a.value(k + 1);
        if (const int k = a.indexOf("--data-mb"); k > 0) o.dataMb = a.value(k + 1).toInt();
        o.sdp = studio::TargetWizard::defaultSdp();
        o.folder = studio::TargetWizard::defaultFolder(o.name);
        if (const int k = a.indexOf("--vm-folder"); k > 0) o.folder = QDir::fromNativeSeparators(a.value(k + 1));
        o.key = studio::TargetSettings::load().key;
        return studio::TargetWizard::runHeadless(o);
    }

    studio::MainWindow w;
    const bool smoke = QApplication::arguments().contains("--smoke");
    const bool opened = w.openExample("fan_monitor.slpipe.json");
    w.openExampleRecording();

    if (QApplication::arguments().contains("--make-example-models")) {
        // examples/blocks/*.slblock.py: <stem>.block.json (settings) and <stem>.model.json
        // (trained on fan_monitor's features with the simulated board), so they run without Python.
        studio::quietMode() = true;
        int rc = 0;
        for (const auto& f : studio::python::blockFiles()) {
            if (!f.example) continue;
            QString stem = f.path;
            stem.chop(QString(".slblock.py").size());
            const auto d = studio::python::describe(f.name, f.code);
            if (!d.ok) {
                std::fprintf(stderr, "%s: %s\n", qPrintable(f.name), qPrintable(d.error));
                rc = 1;
                continue;
            }
            QFile bj(stem + ".block.json");
            bj.open(QIODevice::WriteOnly);
            bj.write(QByteArray::fromStdString(d.data.dump(2) + "\n"));
            bj.close();
            w.openExample("fan_monitor.slpipe.json");
            QApplication::processEvents();
            w.pipelinePage()->selectBlock(w.pipelinePage()->rowOf("features"));
            QApplication::processEvents();
            const int row = w.pipelinePage()->addPythonBlock(f.path);
            QApplication::processEvents();
            const auto t = studio::python::train(w.project()->pipelineForRun(), row, 150);
            if (!t.ok) {
                std::fprintf(stderr, "%s: %s\n", qPrintable(f.name), qPrintable(t.error));
                rc = 1;
                continue;
            }
            QFile mj(stem + ".model.json");
            mj.open(QIODevice::WriteOnly);
            mj.write(QByteArray::fromStdString(t.model.dump() + "\n"));
            mj.close();
            std::printf("%s: %s\n", qPrintable(f.name), qPrintable(studio::python::modelSummary(t.model)));
        }
        return rc;
    }

    if (QApplication::arguments().contains("--make-example-onnx")) {
        // examples/models/*.onnx: trained in PyTorch (python/tools/make_onnx_examples.py) on data
        // that fan_monitor produces on the simulated board: its feature vector, and its filtered
        // vibration frames (hp.out), healthy and faulty.
        studio::quietMode() = true;
        w.openExample("fan_monitor.slpipe.json");
        QApplication::processEvents();
        const nlohmann::json pipe = w.project()->pipelineForRun();
        using studio::python::Segment;
        const std::vector<Segment> healthy = studio::python::defaultSegments("anomaly");
        const std::vector<Segment> labelled = studio::python::defaultSegments("classify");
        nlohmann::json data;
        auto put = [&](const char* key, const std::string& ref, const std::vector<Segment>& segs, int frames) {
            const auto d = studio::python::collectSegments(pipe, ref, segs, frames);
            if (!d.error.isEmpty()) {
                std::fprintf(stderr, "%s: %s\n", ref.c_str(), qPrintable(d.error));
                return false;
            }
            data[key] = {{"names", d.names}, {"X", d.X}, {"y", d.y}, {"classes", d.classes}};
            std::printf("%s: %zu frames of %zu values\n", ref.c_str(), d.X.size(), d.X.empty() ? std::size_t(0) : d.X[0].size());
            return true;
        };
        if (!put("healthy_features", "features.out", healthy, 400) || !put("labelled_features", "features.out", labelled, 80) ||
            !put("labelled_frames", "hp.out", labelled, 150)) {
            return 1;
        }
        QTemporaryDir tmp;
        const QString dataPath = tmp.filePath("data.json");
        QFile f(dataPath);
        f.open(QIODevice::WriteOnly);
        f.write(QByteArray::fromStdString(data.dump()));
        f.close();
        const QString root = QDir(studio::MainWindow::examplesDir()).absoluteFilePath("..");
        QProcess py;
        py.setProcessChannelMode(QProcess::ForwardedChannels);
        py.start(studio::python::interpreter(),
                 studio::python::interpreterArgs() << QDir(root).filePath("python/tools/make_onnx_examples.py") << dataPath
                                                   << QDir(studio::MainWindow::examplesDir()).filePath("models"));
        py.waitForFinished(-1);
        return py.exitCode();
    }

    if (smoke) {
        int rc = 0;
        if (!opened) {
            std::fprintf(stderr, "smoke: example not found\n");
            rc = 1;
        } else {
            const QString err = w.pipelinePage()->validate();
            if (!err.isEmpty()) {
                std::fprintf(stderr, "smoke: validation failed: %s\n", err.toUtf8().constData());
                rc = 1;
            } else {
                try {
                    auto board = signallab::io::make_sim_backend(false);
                    signallab::io::set_backend(board);
                    signallab::engine::Engine e(signallab::blocks::builtin_registry());
                    nlohmann::json p = w.project()->pipelineForRun();
                    e.load(p);
                    const auto learned = e.fit(10);
                    for (auto& b : p["blocks"]) {
                        if (learned.contains(b.value("id", ""))) b["params"]["learned"] = learned[b.value("id", "")];
                    }
                    e.load(p);
                    for (int i = 0; i < 20; ++i) e.step();
                    std::printf("smoke: ok (%d blocks, %llu steps)\n", static_cast<int>(e.size()),
                                static_cast<unsigned long long>(e.steps()));
                } catch (const std::exception& ex) {
                    std::fprintf(stderr, "smoke: run failed: %s\n", ex.what());
                    rc = 1;
                }
            }
        }
        w.show();
        QTimer::singleShot(200, &app, [rc] { QApplication::exit(rc); });
        return QApplication::exec();
    }

    if (QApplication::arguments().contains("--demo")) {
        // Guided demo for the video. --demo-grab DIR also saves a frame every 10 s (to check it).
        const bool qnx = QApplication::arguments().contains("--qnx");
        w.showMaximized();
        const int g = QApplication::arguments().indexOf("--demo-grab");
        if (g > 0 && g + 1 < QApplication::arguments().size()) {
            const QString dir = QApplication::arguments().at(g + 1);
            QDir().mkpath(dir);
            auto* t = new QTimer(&w);
            auto* n = new int(0);
            QObject::connect(t, &QTimer::timeout, &w, [&w, dir, n] {
                w.grab().save(QDir(dir).filePath(QString("demo_%1.png").arg((*n)++, 3, 10, QChar('0'))));
            });
            t->start(10000);
        }
        studio::runDemo(w, qnx);
        return QApplication::exec();
    }

    if (QApplication::arguments().contains("--qnx-experiment")) {
        // Developer switch: only the QNX page's priority experiment with fan_monitor, results printed
        w.openExample("fan_monitor.slpipe.json");
        QTimer::singleShot(0, &app, [&w] {
            auto* q = w.qnxPage();
            QObject::connect(q, &studio::QnxPage::experimentFinished, &w, [q] {
                const auto& ex = q->experiment();
                std::printf("experiment: %s\n", qPrintable(ex.error.isEmpty() ? QString("ok") : ex.error));
                for (const auto& r : ex.runs) {
                    std::printf("  prio %d: reaction %.0f ms, max gap %.0f ms, misses %lld, steps %lld, watchdog trips %d, safe '%s' %s\n",
                                r.priority, r.reactionMs, r.maxGapMs, r.misses, r.steps, r.watchdogTrips, qPrintable(r.safe),
                                qPrintable(r.error));
                }
                std::fflush(stdout);
                QApplication::exit(0);
            });
            q->runExperiment();
        });
        return QApplication::exec();
    }

    const int storyIdx = QApplication::arguments().indexOf("--story");
    if (storyIdx > 0 && storyIdx + 1 < QApplication::arguments().size()) {
        const QString chapter = QApplication::arguments().at(storyIdx + 1);
        const int outIdx = QApplication::arguments().indexOf("--story-out");
        const QString out = outIdx > 0 && outIdx + 1 < QApplication::arguments().size() ? QApplication::arguments().at(outIdx + 1)
                                                                                       : QString("story");
        QTimer::singleShot(0, &app, [&w, chapter, out] { QApplication::exit(studio::runStory(w, chapter, out)); });
        return QApplication::exec();
    }

    if (QApplication::arguments().contains("--selftest")) {
        const bool qnx = QApplication::arguments().contains("--qnx");
        QTimer::singleShot(0, &app, [&w, qnx] { QApplication::exit(studio::runSelfTest(w, qnx)); });
        return QApplication::exec();
    }

    const int shotIdx = QApplication::arguments().indexOf("--screenshots");
    if (shotIdx > 0 && shotIdx + 1 < QApplication::arguments().size()) {
        const QString dir = QApplication::arguments().at(shotIdx + 1);
        const bool qnx = QApplication::arguments().contains("--qnx");
        QDir().mkpath(dir);
        studio::quietMode() = true;  // no dialogs, no recent projects of this user in the pictures
        w.startPage()->refreshRecent();
        // SIGNALLAB_SHOT_SIZE=WxH checks the layout at other window sizes (e.g. 1280x720).
        int sw = 1600, sh = 960;
        const QStringList size = qEnvironmentVariable("SIGNALLAB_SHOT_SIZE").split('x');
        if (size.size() == 2 && size[0].toInt() > 0 && size[1].toInt() > 0) {
            sw = size[0].toInt();
            sh = size[1].toInt();
        }
        w.resize(sw, sh);
        w.show();
        auto grab = [&w, dir](int page, const QString& name) {
            w.showPage(page);
            w.statusBar()->clearMessage();  // e.g. "Recording saved: <path in the user's folder>"
            QApplication::processEvents();
            w.grab().save(QDir(dir).filePath(name));
            std::printf("saved %s\n", qPrintable(QDir(dir).filePath(name)));
            std::fflush(stdout);
        };
        // The fan_monitor example drives every page: pipeline run, live predictive maintenance,
        // filter design on the recorded data, pins, the Windows/QNX comparison.
        // AI blocks: the shipped Python blocks after 'features', the classifier's code in the editor.
        auto aiShot = [&w, grab] {
            w.openExample("fan_monitor.slpipe.json");
            QApplication::processEvents();
            auto* pp = w.pipelinePage();
            pp->selectBlock(pp->rowOf("features"));
            QApplication::processEvents();
            int row = -1;
            for (const auto& f : studio::python::blockFiles()) {
                if (f.name == "isolation_forest.slblock.py" || f.name == "fault_classifier.slblock.py") {
                    row = pp->addPythonBlock(f.path);
                    QApplication::processEvents();
                    pp->selectBlock(row);
                    QApplication::processEvents();
                }
            }
            pp->showDataFlow();
            const bool browser = w.browserDock()->isVisible();
            w.browserDock()->hide();  // room for the page and the editor
            emit pp->editPython(row);
            QElapsedTimer settle;  // the toolstrip updates its buttons every 400 ms
            settle.start();
            while (settle.elapsed() < 600) QApplication::processEvents(QEventLoop::AllEvents, 50);
            grab(studio::MainWindow::Pipeline, "ai.png");
            w.pythonDock()->hide();
            w.browserDock()->setVisible(browser);
            // ONNX: the PyTorch 1-D CNN after hp, checked against ONNX Runtime, its class in the last run
            w.openExample("fan_monitor.slpipe.json");
            QApplication::processEvents();
            pp->selectBlock(pp->rowOf("hp"));
            QApplication::processEvents();
            if (pp->addOnnxBlock(QDir(studio::MainWindow::examplesDir()).filePath("models/fan_fault_cnn.onnx")) >= 0) {
                QApplication::processEvents();
                bool ran = false;
                auto rc = QObject::connect(pp, &studio::PipelinePage::runFinished, &w, [&ran] { ran = true; });
                pp->runLocal();
                while (!ran) QApplication::processEvents(QEventLoop::AllEvents, 50);
                QObject::disconnect(rc);
                const int cnn = pp->rowOf("fan_fault_cnn");
                pp->selectBlock(cnn);
                QApplication::processEvents();
                bool checked = false;
                auto cc = QObject::connect(pp, &studio::PipelinePage::onnxChecked, &w, [&checked](bool, const QString&) { checked = true; });
                pp->checkOnnx(cnn);
                while (!checked) QApplication::processEvents(QEventLoop::AllEvents, 50);
                QObject::disconnect(cc);
                pp->showSignal("fan_fault_cnn.value");
                QApplication::processEvents();
                // scroll the block's details to the ONNX panel and its check
                for (auto* g : pp->findChildren<QGroupBox*>()) {
                    if (g->title() != "ONNX model") continue;
                    for (QWidget* p = g->parentWidget(); p; p = p->parentWidget()) {
                        if (auto* sa = qobject_cast<QScrollArea*>(p)) {
                            sa->ensureWidgetVisible(g, 0, 0);
                            break;
                        }
                    }
                }
                QApplication::processEvents();
                grab(studio::MainWindow::Pipeline, "onnx.png");
            }
            // Learner on the simulated fan faults
            auto* lp = w.learnerPage();
            w.openExample("fan_monitor.slpipe.json");
            QApplication::processEvents();
            w.showPage(studio::MainWindow::Learner);
            lp->usePreset(0);
            lp->setFeatureSource("features.out");
            lp->setFramesPerSegment(80);
            lp->run();
            while (lp->running()) QApplication::processEvents(QEventLoop::AllEvents, 50);
            QApplication::processEvents();
            grab(studio::MainWindow::Learner, "learner.png");
            // Real data: NASA IMS bearing test 2 (if python/tools/get_ims_data.py has run)
            if (QFileInfo(w.project()->resolveDataFile("ims_test2_bearing1.csv")).isAbsolute()) {
                w.openExample("ims_bearing.slpipe.json");
                QApplication::processEvents();
                w.showPage(studio::MainWindow::Pipeline);
                bool done = false;
                auto c = QObject::connect(w.pipelinePage(), &studio::PipelinePage::runFinished, &w, [&done] { done = true; });
                w.pipelinePage()->runLocal();
                while (!done) QApplication::processEvents(QEventLoop::AllEvents, 50);
                QObject::disconnect(c);
                w.pipelinePage()->selectBlock(w.pipelinePage()->rowOf("alarm"));
                w.pipelinePage()->showLastRun();
                QApplication::processEvents();
                grab(studio::MainWindow::Pipeline, "ims.png");
            }
            // Rotating machinery: the order map of the simulated fan through the protective slow-down
            {
                w.openExample("fan_orders.slpipe.json");
                QApplication::processEvents();
                w.showPage(studio::MainWindow::Pipeline);
                bool done = false;
                auto c = QObject::connect(w.pipelinePage(), &studio::PipelinePage::runFinished, &w, [&done] { done = true; });
                w.pipelinePage()->runLocal();
                while (!done) QApplication::processEvents(QEventLoop::AllEvents, 50);
                QObject::disconnect(c);
                w.pipelinePage()->selectBlock(w.pipelinePage()->rowOf("angle"));
                w.pipelinePage()->showSignal("orders.out (order map)");
                QApplication::processEvents();
                grab(studio::MainWindow::Pipeline, "orders.png");
            }
            // QNX system profiler: a trace of the loop from the data folders, if there is one
            if (w.qnxPage()->loadTrace(w.project()->resolveDataFile("traces/qnx_loop.kev"))) {
                grab(studio::MainWindow::Qnx, "trace.png");
            }
            // Project: turbofan remaining life (NASA C-MAPSS), if get_project_data.py has run
            if (QFileInfo(w.project()->resolveDataFile("cmapss/test_FD001.csv")).isAbsolute()) {
                w.openExample("cmapss_rul.slpipe.json");
                QApplication::processEvents();
                w.showPage(studio::MainWindow::Pipeline);
                bool done = false;
                auto c = QObject::connect(w.pipelinePage(), &studio::PipelinePage::runFinished, &w, [&done] { done = true; });
                w.pipelinePage()->runLocal();
                while (!done) QApplication::processEvents(QEventLoop::AllEvents, 50);
                QObject::disconnect(c);
                w.pipelinePage()->selectBlock(w.pipelinePage()->rowOf("rul"));
                w.pipelinePage()->showSignal("rul.value");
                QApplication::processEvents();
                grab(studio::MainWindow::Pipeline, "cmapss.png");
            }
        };
        // A tutorial step: the panel and the highlighted "Learn baseline" button.
        auto tutorialShot = [&w, grab] {
            auto settle = [](int ms) {
                QElapsedTimer t;
                t.start();
                while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 50);
            };
            auto* tp = w.tutorialPanel();
            tp->setAutoAdvance(false);
            w.startTutorial("first-pipeline");
            tp->doIt();  // opens fan_live
            settle(300);
            for (int i = 0; i < 3; ++i) tp->next();  // "Learn the healthy baseline"
            settle(1200);
            grab(studio::MainWindow::Pipeline, "tutorial.png");
            tp->stop();
            w.tutorialDock()->hide();
            tp->setAutoAdvance(true);
        };
        w.openExample("fan_monitor.slpipe.json");
        auto* live = w.livePage();
        QObject::connect(w.pipelinePage(), &studio::PipelinePage::runFinished, &w, [&, grab, live, aiShot] {
            static bool started = false;  // later runs (AI blocks, IMS) must not restart the tour
            if (started) return;
            started = true;
            w.pipelinePage()->selectBlock(11);  // alarm: threshold suggested from the healthy part
            grab(studio::MainWindow::Pipeline, "pipeline.png");
            w.pipelinePage()->showDataFlow();
            w.pipelinePage()->selectBlock(10);  // anomaly: its wires are highlighted
            grab(studio::MainWindow::Pipeline, "flow.png");
            grab(studio::MainWindow::Pins, "pins.png");
            // Live: deploy, record, start a bearing wear (exponential), grab while the RUL counts down
            w.showPage(studio::MainWindow::Live);
            live->deployTo(!qnx);
            const int base = qnx ? 5000 : 1000;
            QTimer::singleShot(base + 6000, &w, [live] { live->record(true); });
            QTimer::singleShot(base + 9000, &w, [live] {
                live->sendBoardCommand("wear_rate 0.002");
                live->sendBoardCommand("wear_growth 0.03");
            });
            QTimer::singleShot(base + 52000, &w, [&, grab, live] {
                grab(studio::MainWindow::Live, "live.png");
                live->record(false);
                live->sendBoardCommand("sensor_stall 3");
                QTimer::singleShot(1500, &w, [&, grab, live] {
                    grab(studio::MainWindow::Live, "live_safe.png");
                    live->stopRun();
                    QTimer::singleShot(3000, &w, [&, grab] {
                        grab(studio::MainWindow::Workspace, "workspace.png");
                        auto* f = w.filterPage();
                        studio::FilterSpec spec;
                        spec.kind = "bandpass";
                        spec.order = 4;
                        spec.f1 = 800;
                        spec.f2 = 1500;
                        f->setSpec(spec);
                        grab(studio::MainWindow::Filters, "filters.png");
                        // Compare: same pipeline and scenario on Windows and QNX
                        w.showPage(studio::MainWindow::Compare);
                        QObject::connect(w.comparePage(), &studio::ComparePage::finished, &w, [&, grab, qnx] {
                            grab(studio::MainWindow::Compare, "compare.png");
                            if (!qnx) {
                                aiShot();
                                tutorialShot();
                                grab(studio::MainWindow::Start, "start.png");  // target status checked by now
                                grab(studio::MainWindow::Target, "target.png");
                                QApplication::exit(0);
                                return;
                            }
                            // QNX page: the priority experiment, then threads and log.
                            w.showPage(studio::MainWindow::Qnx);
                            QObject::connect(w.qnxPage(), &studio::QnxPage::experimentFinished, &w, [&, grab] {
                                QTimer::singleShot(4000, &w, [&, grab] {
                                    // A live run on QNX, so the page shows /dev/signallab and the
                                    // runtime's user and abilities; an imbalance raises the alarm.
                                    auto settle = [](int ms) {
                                        QElapsedTimer t;
                                        t.start();
                                        while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 50);
                                    };
                                    auto* lp = w.livePage();
                                    lp->deployTo(false);
                                    QElapsedTimer wait;
                                    wait.start();
                                    while (lp->framesReceived() < 10 && wait.elapsed() < 60000) settle(200);
                                    lp->sendBoardCommand("imbalance 0.5");
                                    settle(4000);
                                    w.showPage(studio::MainWindow::Qnx);
                                    bool refreshed = false;
                                    auto rc = QObject::connect(w.qnxPage(), &studio::QnxPage::refreshed, &w, [&refreshed] { refreshed = true; });
                                    w.qnxPage()->refresh();
                                    wait.restart();
                                    while (!refreshed && wait.elapsed() < 20000) settle(100);
                                    QObject::disconnect(rc);
                                    grab(studio::MainWindow::Qnx, "qnx.png");
                                    lp->stopRun();
                                    wait.restart();
                                    while (lp->running() && wait.elapsed() < 15000) settle(200);
                                    aiShot();
                                    tutorialShot();
                                    grab(studio::MainWindow::Start, "start.png");
                                    grab(studio::MainWindow::Target, "target.png");
                                    QApplication::exit(0);
                                });
                            });
                            w.qnxPage()->runExperiment();
                        });
                        w.comparePage()->run(qnx);
                    });
                });
            });
        });
        w.showPage(studio::MainWindow::Pipeline);
        QTimer::singleShot(500, &w, [&w] { w.pipelinePage()->runLocal(); });
        return QApplication::exec();
    }

    w.show();
    // A project or pipeline on the command line (double-click on a .slproj file)
    for (int i = 1; i < QApplication::arguments().size(); ++i) {
        const QString a = QApplication::arguments().at(i);
        if (!a.startsWith("--") && (a.endsWith(".slproj") || a.endsWith(".slpipe.json")) && QFileInfo::exists(a)) {
            QTimer::singleShot(0, &w, [&w, a] { w.openProjectPath(a); });
            break;
        }
    }
    // The previous run crashed: say where its log and dump are.
    const QString crash = studio::applog::takeCrashReport();
    if (!crash.isEmpty()) {
        QTimer::singleShot(300, &w, [&w, crash] {
            QMessageBox box(QMessageBox::Warning, "SignalLab Studio",
                            "SignalLab Studio closed unexpectedly the last time.", QMessageBox::Ok, &w);
            box.setInformativeText("The log and a crash dump are in " + QDir::toNativeSeparators(studio::applog::directory()) +
                                   ". Please attach them to a bug report.\n\n" + crash);
            QPushButton* open = box.addButton("Open folder", QMessageBox::ActionRole);
            box.exec();
            if (box.clickedButton() == open) QDesktopServices::openUrl(QUrl::fromLocalFile(studio::applog::directory()));
        });
    }
    return QApplication::exec();
}
