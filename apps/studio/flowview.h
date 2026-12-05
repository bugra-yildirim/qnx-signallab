#pragma once

// Data-flow diagram of a pipeline: blocks laid out in columns by their distance from the
// sources, wires from each output to the inputs it feeds. Clicking a block selects it; dragging
// from one block onto another connects them; the context menu removes or duplicates a block
// or disconnects an input; Delete removes the selected block. The page does the editing.

#include <nlohmann/json.hpp>

#include <QRectF>
#include <QWidget>

#include <map>
#include <string>
#include <vector>

namespace studio {

class FlowView : public QWidget {
    Q_OBJECT
public:
    explicit FlowView(QWidget* parent = nullptr);

    // `catalog`: block type -> catalogue entry (category, title).
    void setPipeline(const nlohmann::json& pipeline, const std::map<std::string, nlohmann::json>& catalog);
    void setSelected(int row);
    int nodeCount() const { return static_cast<int>(nodes_.size()); }
    int edgeCount() const { return static_cast<int>(edges_.size()); }
    int columnCount() const { return columns_; }

    QSize sizeHint() const override { return {900, 260}; }
    QSize minimumSizeHint() const override { return {300, 120}; }

    // Inputs of a block as shown in its context menu: (port, "source.port" or "")
    std::vector<std::pair<std::string, std::string>> inputsOf(int row) const;

signals:
    void blockClicked(int row);
    void connectRequested(int fromRow, int toRow);
    void removeRequested(int row);
    void duplicateRequested(int row);
    void disconnectRequested(int row, const QString& port);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    bool event(QEvent* e) override;  // tooltips with the full block id and type

private:
    struct Node {
        std::string id, title, detail, category;
        std::vector<std::pair<std::string, std::string>> inputs;  // port -> source reference
        int column = 0, slot = 0;
        QRectF rect;
    };
    struct Edge {
        int from, to;
    };
    void layoutNodes();

    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    int columns_ = 0;
    int selected_ = -1;
    int dragFrom_ = -1;
    QPointF dragAt_, pressAt_;
    bool dragging_ = false;
    int nodeAt(const QPointF& p) const;
};

}  // namespace studio
