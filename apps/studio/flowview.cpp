#include "flowview.h"
#include <QToolTip>
#include <QHelpEvent>

#include "project.h"
#include "theme.h"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace studio {

using nlohmann::json;

FlowView::FlowView(QWidget* parent) : QWidget(parent) {
    setMouseTracking(false);
    setFocusPolicy(Qt::ClickFocus);  // Delete removes the selected block
    setProperty("a11yView", true);
    setAccessibleName("Data flow diagram");
}

void FlowView::setPipeline(const json& pipeline, const std::map<std::string, json>& catalog) {
    nodes_.clear();
    edges_.clear();
    std::map<std::string, int> index;
    const json blocks = pipeline.value("blocks", json::array());
    for (const auto& b : blocks) {
        Node n;
        n.id = b.value("id", "");
        const std::string type = b.value("type", "");
        const auto it = catalog.find(type);
        n.title = it != catalog.end() ? it->second.value("title", type) : type;
        const json pyb = b.value("params", json::object()).value("python", json::object()).value("block", json::object());
        if (pyb.contains("title")) n.title = pyb.value("title", n.title);
        n.category = it != catalog.end() ? it->second.value("category", "") : "";
        const json p = b.value("params", json::object());
        if (type == "output.gpio") n.detail = "GPIO" + std::to_string(p.value("pin", 17));
        else if (type == "output.pwm") n.detail = "GPIO18 PWM";
        else if (type == "source.accel") n.detail = "I2C GPIO2/3";
        else if (type == "source.tach") n.detail = "GPIO23";
        index[n.id] = static_cast<int>(nodes_.size());
        nodes_.push_back(n);
    }
    // Wires and columns: a block sits one column right of its rightmost input.
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const json ins = blocks[i].value("inputs", json::object());
        int col = 0;
        // every input port of the block type, connected or not
        const auto cat = catalog.find(blocks[i].value("type", ""));
        if (cat != catalog.end()) {
            for (const auto& port : cat->second.value("inputs", json::array())) {
                const std::string name = port.value("name", "");
                const json v = ins.value(name, json());
                nodes_[i].inputs.push_back({name, v.is_string() ? v.get<std::string>() : std::string()});
            }
        }
        for (auto it = ins.begin(); it != ins.end(); ++it) {
            if (!it.value().is_string()) continue;
            const std::string ref = it.value().get<std::string>();
            const auto src = index.find(ref.substr(0, ref.find('.')));
            if (src == index.end() || src->second >= static_cast<int>(i)) continue;
            edges_.push_back({src->second, static_cast<int>(i)});
            col = std::max(col, nodes_[static_cast<std::size_t>(src->second)].column + 1);
        }
        nodes_[i].column = col;
    }
    columns_ = 0;
    std::map<int, int> perColumn;
    for (auto& n : nodes_) {
        n.slot = perColumn[n.column]++;
        columns_ = std::max(columns_, n.column + 1);
    }
    layoutNodes();
    update();
}

void FlowView::setSelected(int row) {
    selected_ = row;
    update();
}

void FlowView::layoutNodes() {
    if (nodes_.empty()) return;
    int rows = 1;
    for (const auto& n : nodes_) rows = std::max(rows, n.slot + 1);
    const double margin = 10, gapX = 26;
    const double colW = std::max(60.0, (width() - 2 * margin - gapX * (columns_ - 1)) / std::max(1, columns_));
    const double rowH = std::min(54.0, std::max(30.0, (height() - 2 * margin) / rows));
    const double boxH = rowH - 8;
    for (auto& n : nodes_) {
        n.rect = QRectF(margin + n.column * (colW + gapX), margin + n.slot * rowH, colW, boxH);
    }
}

void FlowView::paintEvent(QPaintEvent*) {
    layoutNodes();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), Theme::plotBackground());
    if (nodes_.empty()) {
        p.setPen(Theme::muted());
        p.drawText(rect(), Qt::AlignCenter, "No blocks yet: double-click a block in the catalogue.");
        return;
    }
    // Wires first, the ones of the selected block on top in the accent colour.
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& e : edges_) {
            const bool hot = e.from == selected_ || e.to == selected_;
            if ((pass == 1) != hot) continue;
            const QRectF& a = nodes_[static_cast<std::size_t>(e.from)].rect;
            const QRectF& b = nodes_[static_cast<std::size_t>(e.to)].rect;
            const QPointF s(a.right(), a.center().y()), t(b.left(), b.center().y());
            QPainterPath path(s);
            const double dx = std::max(20.0, (t.x() - s.x()) * 0.5);
            path.cubicTo(s + QPointF(dx, 0), t - QPointF(dx, 0), t);
            p.setPen(QPen(hot ? Theme::signal() : Theme::edge(), hot ? 2.0 : 1.3));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            p.setBrush(hot ? Theme::signal() : Theme::edge());
            p.drawPolygon(QPolygonF({t, t + QPointF(-6, -3.5), t + QPointF(-6, 3.5)}));
        }
    }
    // a connection being dragged
    if (dragging_ && dragFrom_ >= 0) {
        const QRectF& a = nodes_[static_cast<std::size_t>(dragFrom_)].rect;
        const int over = nodeAt(dragAt_);
        p.setPen(QPen(Theme::signal(), 2.0, Qt::DashLine));
        p.drawLine(QPointF(a.right(), a.center().y()), dragAt_);
        if (over >= 0 && over != dragFrom_) {
            p.setPen(QPen(Theme::signal(), 2.0));  // either way: the page moves the target below its source
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(nodes_[static_cast<std::size_t>(over)].rect.adjusted(-3, -3, 3, 3), 6, 6);
        }
    }
    QFont bold = font();
    bold.setBold(true);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.85);
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Node& n = nodes_[i];
        const QColor c = Theme::category(QString::fromStdString(n.category));
        const bool sel = static_cast<int>(i) == selected_;
        QColor fill = c;
        fill.setAlpha(sel ? 70 : 34);
        // Opaque underlay: wires that pass a column run behind the boxes, not through the text.
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::plotBackground());
        p.drawRoundedRect(n.rect, 5, 5);
        p.setPen(QPen(sel ? Theme::text() : c, sel ? 2.0 : 1.2));
        p.setBrush(fill);
        p.drawRoundedRect(n.rect, 5, 5);
        const QRectF inner = n.rect.adjusted(6, 2, -4, -2);
        p.setFont(bold);
        p.setPen(Theme::text());
        const bool twoLines = inner.height() >= 30;
        p.drawText(QRectF(inner.left(), inner.top(), inner.width(), twoLines ? inner.height() / 2 + 2 : inner.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(QString::fromStdString(n.id), Qt::ElideRight, static_cast<int>(inner.width())));
        if (twoLines) {
            p.setFont(small);
            p.setPen(c.lighter(115));
            const QString sub = QString::fromStdString(n.detail.empty() ? n.title : n.title + " · " + n.detail);
            p.drawText(QRectF(inner.left(), inner.center().y(), inner.width(), inner.height() / 2),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(sub, Qt::ElideRight, static_cast<int>(inner.width())));
        }
    }
}

bool FlowView::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const auto* he = static_cast<QHelpEvent*>(e);
        for (const auto& n : nodes_) {
            if (n.rect.contains(he->pos())) {
                QToolTip::showText(he->globalPos(), QString::fromStdString(n.id + "\n" + n.title + (n.detail.empty() ? "" : " · " + n.detail)), this);
                return true;
            }
        }
        QToolTip::hideText();
        e->ignore();
        return true;
    }
    return QWidget::event(e);
}

int FlowView::nodeAt(const QPointF& p) const {
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (nodes_[i].rect.contains(p)) return static_cast<int>(i);
    }
    return -1;
}

std::vector<std::pair<std::string, std::string>> FlowView::inputsOf(int row) const {
    if (row < 0 || row >= static_cast<int>(nodes_.size())) return {};
    return nodes_[static_cast<std::size_t>(row)].inputs;
}

void FlowView::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    dragFrom_ = nodeAt(e->position());
    pressAt_ = dragAt_ = e->position();
    dragging_ = false;
    if (dragFrom_ >= 0) emit blockClicked(dragFrom_);
}

void FlowView::mouseMoveEvent(QMouseEvent* e) {
    if (dragFrom_ < 0) return;
    dragAt_ = e->position();
    if (!dragging_ && (dragAt_ - pressAt_).manhattanLength() > 8) {
        dragging_ = true;
        setCursor(Qt::CrossCursor);
    }
    if (dragging_) update();
}

void FlowView::mouseReleaseEvent(QMouseEvent* e) {
    const int from = dragFrom_;
    const bool dragged = dragging_;
    dragFrom_ = -1;
    dragging_ = false;
    unsetCursor();
    update();
    if (!dragged || from < 0) return;
    const int to = nodeAt(e->position());
    if (to >= 0 && to != from) emit connectRequested(from, to);
}

void FlowView::contextMenuEvent(QContextMenuEvent* e) {
    const int row = nodeAt(e->pos());
    if (row < 0) return;
    emit blockClicked(row);
    const Node& n = nodes_[static_cast<std::size_t>(row)];
    QMenu menu(this);
    menu.addSection(QString::fromStdString(n.id));
    QMenu* dis = menu.addMenu("Disconnect input");
    for (const auto& [port, src] : n.inputs) {
        QAction* a = dis->addAction(QString::fromStdString(port + (src.empty() ? "  (open)" : "  ← " + src)));
        a->setEnabled(!src.empty());
        const QString p = QString::fromStdString(port);
        connect(a, &QAction::triggered, this, [this, row, p] { emit disconnectRequested(row, p); });
    }
    dis->setEnabled(!n.inputs.empty());
    menu.addAction("Duplicate", this, [this, row] { emit duplicateRequested(row); });
    menu.addAction("Remove", this, [this, row] { emit removeRequested(row); });
    menu.addSeparator();
    menu.addAction("Connect: drag from a block onto a later one")->setEnabled(false);
    menu.exec(e->globalPos());
}

void FlowView::keyPressEvent(QKeyEvent* e) {
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && selected_ >= 0) {
        emit removeRequested(selected_);
        return;
    }
    QWidget::keyPressEvent(e);
}

}  // namespace studio
