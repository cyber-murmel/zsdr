// SPDX-License-Identifier: GPL-3.0-or-later
#include "spectrum_item.h"

#include "bridge.h"
#include "trace_columns.h"

#include <QColor>
#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>

#include <algorithm>
#include <cmath>

namespace {

// A strip keeps one smallest and largest pair per this many pixels (the strips of every bin cost the GPU much).
constexpr double PIXELS_PER_COLUMN = 2;
constexpr float NO_SIGNAL_DB = -200;
// Max-hold falls this many dB per second, whatever the row rate.
constexpr double HOLD_DECAY_DB_PER_S = 8;
const QColor MEAN_COLOR = QColor::fromRgbF(0.35f, 0.85f, 0.45f, 1);
const QColor ROW_MAX_COLOR = QColor::fromRgbF(0.95f, 0.85f, 0.3f, 1);
const QColor HOLD_COLOR = QColor::fromRgbF(0.9f, 0.35f, 0.35f, 0.8f);
const QColor GRID_COLOR = QColor::fromRgbF(1, 1, 1, 0.12f);

// The nodes of the tree, in drawing order (later ones on top).
enum TraceIndex { GRID, HOLD, MEAN, ROW_MAX, TRACE_COUNT };

class LineNode : public QSGGeometryNode
{
public:
    LineNode(int drawing_mode, const QColor &color) : m_geometry(QSGGeometry::defaultAttributes_Point2D(), 0)
    {
        m_geometry.setDrawingMode(drawing_mode);
        m_geometry.setLineWidth(1);
        m_material.setColor(color);
        setGeometry(&m_geometry);
        setMaterial(&m_material);
    }

    QSGGeometry::Point2D *allocate(int vertex_count)
    {
        m_geometry.allocate(vertex_count);
        markDirty(DirtyGeometry);
        return m_geometry.vertexDataAsPoint2D();
    }

private:
    QSGGeometry m_geometry;
    QSGFlatColorMaterial m_material;
};

struct Panel
{
    double width, height;
    double view_start, view_end;
    double db_min, db_max;
};

QSGGeometry::Point2D to_vertex(double x_fraction, float db, const Panel &panel)
{
    QSGGeometry::Point2D vertex;
    const double y = (db - panel.db_min) / (panel.db_max - panel.db_min);
    vertex.set(float(x_fraction * panel.width), float((1 - y) * panel.height));
    return vertex;
}

// One vertex per bin while the visible bins are no more than the vertices of the columns.
void fill_bins(QSGGeometry::Point2D *vertices, const std::vector<float> &db, int first, int last, const Panel &panel)
{
    const int bins = int(db.size());
    const double view_span = panel.view_end - panel.view_start;
    for (int bin = first; bin < last; bin++)
        *vertices++ = to_vertex(((bin + 0.5) / bins - panel.view_start) / view_span, db[bin], panel);
}

// Above that, per column the smallest and the largest bin in bin order: peaks stay, the strip stays short.
void fill_columns(QSGGeometry::Point2D *vertices, const std::vector<float> &db, int first, int last, int columns,
                  const Panel &panel)
{
    const int bins = int(db.size());
    const double view_span = panel.view_end - panel.view_start;
    for (const TracePoint &point : splitIntoColumns(db, first, last, columns))
        *vertices++ = to_vertex((point.bin_position / bins - panel.view_start) / view_span, point.db, panel);
}

void fill_trace(LineNode &node, const std::vector<float> &db, const Panel &panel)
{
    const int bins = int(db.size());
    const int first = std::clamp(int(std::floor(panel.view_start * bins)) - 1, 0, bins);
    const int last = std::clamp(int(std::ceil(panel.view_end * bins)) + 1, first, bins);
    const int columns = std::max(1, int(panel.width / PIXELS_PER_COLUMN));
    if (last - first <= 2 * columns) {
        fill_bins(node.allocate(last - first), db, first, last, panel);
        return;
    }
    fill_columns(node.allocate(2 * columns), db, first, last, columns, panel);
}

void fill_grid(LineNode &node, const QList<double> &grid_x, const QList<double> &grid_y, const Panel &panel)
{
    QSGGeometry::Point2D *vertices = node.allocate(2 * int(grid_x.size() + grid_y.size()));
    for (double x : grid_x) {
        (vertices++)->set(float(x * panel.width), 0);
        (vertices++)->set(float(x * panel.width), float(panel.height));
    }
    for (double y : grid_y) {
        (vertices++)->set(0, float((1 - y) * panel.height));
        (vertices++)->set(float(panel.width), float((1 - y) * panel.height));
    }
}

QSGNode *make_tree()
{
    auto *root = new QSGNode;
    root->appendChildNode(new LineNode(QSGGeometry::DrawLines, GRID_COLOR));
    root->appendChildNode(new LineNode(QSGGeometry::DrawLineStrip, HOLD_COLOR));
    root->appendChildNode(new LineNode(QSGGeometry::DrawLineStrip, MEAN_COLOR));
    root->appendChildNode(new LineNode(QSGGeometry::DrawLineStrip, ROW_MAX_COLOR));
    return root;
}

LineNode &line_at(QSGNode *root, int index)
{
    QSGNode *child = root->firstChild();
    for (int i = 0; i < index; i++)
        child = child->nextSibling();
    return *static_cast<LineNode *>(child);
}

}   // namespace

SpectrumItem::SpectrumItem(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    setClip(true);   // the traces start at -200 dB and are drawn outside the item
    connect(this, &SpectrumItem::displayChanged, this, &QQuickItem::update);
}

// A resize changes the pixel columns: the strips are made again also while paused.
void SpectrumItem::geometryChange(const QRectF &new_geometry, const QRectF &old_geometry)
{
    QQuickItem::geometryChange(new_geometry, old_geometry);
    update();
}

void SpectrumItem::componentComplete()
{
    QQuickItem::componentComplete();
    Bridge *bridge = Bridge::instance();
    connect(bridge, &Bridge::rowsReceived, this, &SpectrumItem::takeRows);
    connect(bridge, &Bridge::binsChanged, this, [this, bridge] { resetTraces(bridge->bins()); });
    connect(bridge, &Bridge::contextChanged, this, &SpectrumItem::resetHold);
    resetTraces(bridge->bins());
}

void SpectrumItem::resetTraces(int bins)
{
    m_max_db.assign(bins, NO_SIGNAL_DB);
    m_mean_db.assign(bins, NO_SIGNAL_DB);
    m_hold_db.assign(bins, NO_SIGNAL_DB);
    update();
}

void SpectrumItem::resetHold()
{
    std::fill(m_hold_db.begin(), m_hold_db.end(), NO_SIGNAL_DB);
    Bridge::instance()->countHoldReset();
    Bridge::instance()->publishHoldPeak(NO_SIGNAL_DB);
    update();
}

// The hold sees every row of a batch, so a short burst in an earlier row is not lost.
void SpectrumItem::takeRows(int bins, int count)
{
    if (m_paused || bins != int(m_max_db.size()))
        return;
    const Bridge *bridge = Bridge::instance();
    const float decay_db = float(HOLD_DECAY_DB_PER_S * m_row_period_s);
    for (int row = 0; row < count; row++) {
        const float *max_row = bridge->maxBuffer().data() + size_t(row) * bins;
        for (int bin = 0; bin < bins; bin++)
            m_hold_db[bin] = std::max(max_row[bin], m_hold_db[bin] - decay_db);
    }
    const size_t last = size_t(count - 1) * bins;
    Bridge::instance()->publishHoldPeak(*std::max_element(m_hold_db.begin(), m_hold_db.end()));
    std::copy_n(bridge->maxBuffer().begin() + last, bins, m_max_db.begin());
    std::copy_n(bridge->meanBuffer().begin() + last, bins, m_mean_db.begin());
    update();
}

QSGNode *SpectrumItem::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    QSGNode *root = old ? old : make_tree();
    const Panel panel{width(), height(), m_view_start, m_view_end, m_db_min, m_db_max};
    fill_grid(line_at(root, GRID), m_grid_x, m_grid_y, panel);
    fill_trace(line_at(root, HOLD), m_hold_db, panel);
    fill_trace(line_at(root, MEAN), m_mean_db, panel);
    fill_trace(line_at(root, ROW_MAX), m_max_db, panel);
    return root;
}
