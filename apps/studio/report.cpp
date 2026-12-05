#include "report.h"

#include "comparepage.h"
#include "learnerpage.h"
#include "livepage.h"
#include "mainwindow.h"
#include "pipelinepage.h"
#include "plotwidget.h"
#include "project.h"
#include "widgets.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/build_info.hpp"

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QPageLayout>
#include <QPageSize>
#include <QPdfWriter>
#include <QSysInfo>
#include <QTextDocument>

#include <map>

using nlohmann::json;

namespace studio {
namespace report {
namespace {

QString esc(const QString& s) { return s.toHtmlEscaped(); }
QString esc(const std::string& s) { return QString::fromStdString(s).toHtmlEscaped(); }

QString paramText(const json& params) {
    QStringList out;
    for (auto it = params.begin(); it != params.end(); ++it) {
        if (it.key() == "learned" || it.key() == "onnx" || it.key() == "python" || it.key() == "model") {
            out << esc(it.key()) + ": …";
            continue;
        }
        QString v = QString::fromStdString(it.value().dump());
        if (v.size() > 60) v = v.left(57) + "…";
        out << esc(it.key()) + " = " + esc(v);
    }
    return out.join("<br>");
}

// A plot as an <img>: inline PNG for HTML, a named resource for the PDF's QTextDocument.
QString image(const QImage& img, bool forPdf, QTextDocument* doc, const QString& name) {
    if (img.isNull()) return {};
    const QImage scaled = img.width() > 1400 ? img.scaledToWidth(1400, Qt::SmoothTransformation) : img;
    if (forPdf && doc) {
        doc->addResource(QTextDocument::ImageResource, QUrl(name), scaled);
        return QString("<p><img src='%1' width='640'></p>").arg(name);
    }
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    scaled.save(&buf, "PNG");
    return QString("<p><img style='max-width:100%' src='data:image/png;base64,%1'></p>").arg(QString::fromLatin1(png.toBase64()));
}

QString build(MainWindow& w, bool forPdf, QTextDocument* doc) {
    const auto bi = signallab::build_info();
    Project* project = w.project();
    const json pipe = project->pipeline();
    QString h;
    h += "<html><head><meta charset='utf-8'><title>SignalLab report: " + esc(project->name()) + "</title>"
         "<style>body{font-family:'Segoe UI',sans-serif;font-size:10pt;color:#1d272d;max-width:1100px;margin:24px auto;padding:0 16px}"
         "h1{font-size:18pt;margin-bottom:2px}h2{font-size:13pt;border-bottom:1px solid #c8d0d5;padding-bottom:3px;margin-top:22px}"
         "table{border-collapse:collapse;width:100%}td,th{border:1px solid #d4dadf;padding:3px 6px;text-align:left;vertical-align:top}"
         "th{background:#eef2f4}.muted{color:#5e6d76}.ok{color:#1d7a3c}.bad{color:#b23a17}</style></head><body>";
    h += "<h1>" + esc(project->name()) + "</h1>";
    h += QString("<p class='muted'>SignalLab Studio %1 · %2 · %3 · report of %4</p>")
             .arg(esc(bi.version), esc(QSysInfo::prettyProductName()),
                  esc(project->path().isEmpty() ? QString("unsaved project") : QFileInfo(project->path()).fileName()),
                  QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm"));
    if (pipe.contains("description")) h += "<p>" + esc(pipe.value("description", "")) + "</p>";

    // Pipeline
    const auto& reg = signallab::blocks::builtin_registry();
    h += "<h2>Pipeline</h2><table><tr><th>#</th><th>Block</th><th>Type</th><th>Inputs</th><th>Settings</th><th>Learned</th></tr>";
    int k = 0;
    for (const auto& b : pipe["blocks"]) {
        const std::string type = b.value("type", "");
        const std::string title = reg.has(type) ? reg.info(type).title : type;
        QStringList ins;
        if (b.contains("inputs")) {
            for (auto it = b["inputs"].begin(); it != b["inputs"].end(); ++it) ins << esc(it.key()) + " ← " + esc(it.value().is_string() ? it.value().get<std::string>() : it.value().dump());
        }
        const bool learned = project->learned().contains(b.value("id", ""));
        h += QString("<tr><td>%1</td><td><b>%2</b></td><td>%3<br><span class='muted'>%4</span></td><td>%5</td><td>%6</td><td>%7</td></tr>")
                 .arg(++k).arg(esc(b.value("id", ""))).arg(esc(title)).arg(esc(type)).arg(ins.join("<br>"))
                 .arg(paramText(b.value("params", json::object()))).arg(learned ? "yes" : "");
    }
    h += "</table>";

    // Last local run
    PipelinePage* pp = w.pipelinePage();
    if (pp->lastRunSteps() > 0) {
        h += "<h2>Last run on Windows</h2><p>" + esc(pp->statusText()) + "</p>";
        const auto& al = pp->lastRunAlarms();
        if (!al.empty()) {
            h += "<p>Alarm intervals: ";
            QStringList iv;
            for (const auto& [a, b] : al) iv << QString("%1 – %2 s").arg(a, 0, 'g', 6).arg(b, 0, 'g', 6);
            h += esc(iv.join(", ")) + "</p>";
        }
        if (PlotWidget* plot = pp->resultPlotWidget()) h += image(plot->image(), forPdf, doc, "run.png");
    }

    // Live run
    LivePage* live = w.livePage();
    bool liveData = false;
    for (KpiTile* t : live->tiles()) liveData = liveData || (t->value() != "–" && !t->value().isEmpty());
    if (liveData) {
        h += "<h2>Live run</h2><p>" + esc(live->phaseText()) + "</p><table><tr>";
        for (KpiTile* t : live->tiles()) h += "<th>" + esc(t->caption()) + "</th>";
        h += "</tr><tr>";
        for (KpiTile* t : live->tiles()) h += "<td><b>" + esc(t->value()) + "</b><br><span class='muted'>" + esc(t->detail()) + "</span></td>";
        h += "</tr></table>";
    }

    // Windows = QNX
    const auto& cr = w.comparePage()->result();
    if (!cr.diffs.empty()) {
        const QString banner = w.comparePage()->bannerText();
        h += "<h2>Windows and QNX</h2><p><b>" + esc(banner) + "</b></p>";
        if (!cr.qnxVersion.isEmpty()) h += "<p class='muted'>QNX runs " + esc(cr.qnxVersion) + "</p>";
        h += "<table><tr><th>Output</th><th>Values</th><th>Max |Windows − QNX|</th><th>Relative to range</th></tr>";
        for (const auto& d : cr.diffs) {
            const double rel = d.scale > 0 ? d.maxAbs / d.scale : d.maxAbs;
            h += QString("<tr><td>%1</td><td>%2</td><td>%3</td><td class='%4'>%5</td></tr>")
                     .arg(esc(d.ref)).arg(d.values).arg(d.missing ? QString("missing") : QString::number(d.maxAbs, 'g', 3))
                     .arg(d.missing || rel > 1e-6 ? "bad" : "ok").arg(d.missing ? QString() : QString::number(rel, 'g', 3));
        }
        h += "</table>";
        // per-block processing time on both platforms
        std::map<std::string, std::pair<double, double>> t;
        auto take = [&](const json& s, bool qnx) {
            if (!s.contains("blocks")) return;
            for (const auto& b : s["blocks"]) {
                auto& e = t[b.value("id", "")];
                (qnx ? e.second : e.first) = b.value("mean_us", -1.0);
            }
        };
        take(cr.winSummary, false);
        take(cr.qnxSummary, true);
        if (!t.empty()) {
            h += "<p><b>Processing time per step (µs, mean)</b></p><table><tr><th>Block</th><th>Windows</th><th>QNX</th></tr>";
            for (const auto& [id, v] : t) {
                h += QString("<tr><td>%1</td><td>%2</td><td>%3</td></tr>").arg(esc(id))
                         .arg(v.first >= 0 ? QString::number(v.first, 'f', 1) : QString())
                         .arg(v.second > 0 ? QString::number(v.second, 'f', 1) : QString());
            }
            h += "</table>";
        }
    }

    // Learner
    const auto& lr = w.learnerPage()->results();
    if (!lr.empty()) {
        h += "<h2>Learner</h2><p>" + esc(w.learnerPage()->data().splitNote) + "</p>"
             "<table><tr><th>AI block</th><th>Task</th><th>Accuracy</th><th>F1</th><th>AUC</th><th>µs / frame</th><th>Python = C++</th></tr>";
        for (const auto& r : lr) {
            if (!r.ok) {
                h += "<tr><td>" + esc(r.title) + "</td><td colspan='6' class='bad'>" + esc(r.error) + "</td></tr>";
                continue;
            }
            h += QString("<tr><td>%1</td><td>%2</td><td>%3 %</td><td>%4</td><td>%5</td><td>%6</td><td>%7</td></tr>")
                     .arg(esc(r.title), esc(r.task)).arg(100 * r.accuracy, 0, 'f', 1).arg(r.f1, 0, 'f', 3)
                     .arg(r.auc >= 0 ? QString::number(r.auc, 'f', 3) : QString("–")).arg(r.usPerFrame, 0, 'f', 1)
                     .arg(r.maxDiff <= 1e-9 ? "✓" : "✗");
        }
        h += "</table>";
    }
    h += "<p class='muted'>Generated by SignalLab Studio. The numbers are from runs on this PC and on the QNX target "
         "named above; reproduce them with the project file.</p></body></html>";
    return h;
}

}  // namespace

QString html(MainWindow& w, bool forPdf) { return build(w, forPdf, nullptr); }

QString write(MainWindow& w, const QString& path) {
    if (path.endsWith(".pdf", Qt::CaseInsensitive)) {
        QTextDocument doc;
        const QString h = build(w, true, &doc);
        doc.setHtml(h);
        QPdfWriter pdf(path);
        pdf.setPageSize(QPageSize(QPageSize::A4));
        pdf.setPageMargins(QMarginsF(15, 15, 15, 15), QPageLayout::Millimeter);
        pdf.setTitle("SignalLab report: " + w.project()->name());
        doc.setPageSize(QSizeF(pdf.width(), pdf.height()));
        doc.print(&pdf);
        return QFileInfo(path).size() > 0 ? QString() : "the PDF could not be written";
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return "cannot write " + path;
    f.write(build(w, false, nullptr).toUtf8());
    return {};
}

}  // namespace report
}  // namespace studio
