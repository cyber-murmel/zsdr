// SPDX-License-Identifier: GPL-3.0-or-later
#include "waterfall_item.h"

#include "bridge.h"
#include "colormaps.h"
#include "ring_texture.h"

#include <QImage>
#include <QQuickWindow>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>

#include <algorithm>
#include <cstring>

namespace {

// What the fragment shader needs besides the textures; the order is that of the uniform block in the shaders.
struct WaterfallParams
{
    float view_start = 0;
    float view_end = 1;
    float db_min = -110;
    float db_max = -10;
    int bins = 1;
    int head = 0;
    int filled_rows = 0;
    int use_mean = 0;
    int history_rows = HISTORY_ROWS;
    float row_scale = 1;
    float screen_width = 1;
};

constexpr int MATRIX_BYTES = 64;
constexpr int OPACITY_OFFSET = MATRIX_BYTES;
constexpr int PARAMS_OFFSET = OPACITY_OFFSET + int(sizeof(float));   // std140 allows scalars back to back
constexpr int UNIFORM_BYTES = PARAMS_OFFSET + int(sizeof(WaterfallParams));
constexpr int BINDING_MAX = 1;
constexpr int BINDING_MEAN = 2;
constexpr int BINDING_COLORMAP = 3;
// Rows of the ring queued for the next frame at most; the older ones of a stalled GUI would be overwritten anyway.
constexpr int PENDING_ROWS_MAX = HISTORY_ROWS;

class WaterfallMaterial : public QSGMaterial
{
public:
    WaterfallMaterial()
        : max_history([](int count) { Bridge::instance()->noteDrawnRows(count); }), mean_history()
    {
        setFlag(QSGMaterial::Blending, false);
    }
    ~WaterfallMaterial() override { delete colormap; }

    QSGMaterialType *type() const override
    {
        static QSGMaterialType type;
        return &type;
    }
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode) const override;

    void setColormap(QSGTexture *texture)
    {
        delete colormap;
        colormap = texture;
    }

    WaterfallParams params;
    RingTexture max_history;
    RingTexture mean_history;
    QSGTexture *colormap = nullptr;
};

class WaterfallShader : public QSGMaterialShader
{
public:
    WaterfallShader()
    {
        setShaderFileName(VertexStage, QStringLiteral(":/zsdr/shaders/waterfall.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/zsdr/shaders/waterfall.frag.qsb"));
    }

    bool updateUniformData(RenderState &state, QSGMaterial *new_material, QSGMaterial *) override
    {
        QByteArray *buffer = state.uniformData();
        Q_ASSERT(buffer->size() >= UNIFORM_BYTES);
        char *bytes = buffer->data();
        if (state.isMatrixDirty())
            std::memcpy(bytes, state.combinedMatrix().constData(), MATRIX_BYTES);
        const float opacity = state.opacity();
        std::memcpy(bytes + OPACITY_OFFSET, &opacity, sizeof(opacity));
        std::memcpy(bytes + PARAMS_OFFSET, &static_cast<WaterfallMaterial *>(new_material)->params,
                    sizeof(WaterfallParams));
        return true;
    }

    // The renderer commits only textures that already own a QRhiTexture, and these have none before their first
    // upload, so they are committed here, before the draw that samples them.
    void updateSampledImage(RenderState &state, int binding, QSGTexture **texture, QSGMaterial *new_material,
                            QSGMaterial *) override
    {
        auto *material = static_cast<WaterfallMaterial *>(new_material);
        if (binding == BINDING_MAX)
            *texture = &material->max_history;
        else if (binding == BINDING_MEAN)
            *texture = &material->mean_history;
        else if (binding == BINDING_COLORMAP)
            *texture = material->colormap;
        if (*texture)
            (*texture)->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
    }
};

QSGMaterialShader *WaterfallMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new WaterfallShader;
}

class WaterfallNode : public QSGGeometryNode
{
public:
    WaterfallNode() : m_geometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4)
    {
        m_geometry.setDrawingMode(QSGGeometry::DrawTriangleStrip);
        setGeometry(&m_geometry);
        setMaterial(&m_material);
    }

    WaterfallMaterial &material() { return m_material; }

    void setRect(const QRectF &rect)
    {
        QSGGeometry::updateTexturedRectGeometry(&m_geometry, rect, QRectF(0, 0, 1, 1));
        markDirty(DirtyGeometry);
    }

    void resetHistory(int bins)
    {
        m_material.max_history.resize(bins);
        m_material.mean_history.resize(bins);
    }

    void markMaterialDirty() { markDirty(DirtyMaterial); }

private:
    QSGGeometry m_geometry;
    WaterfallMaterial m_material;
};

QImage colormap_image(const QString &name)
{
    const QByteArray bytes = Colormaps::build(name);
    return QImage(reinterpret_cast<const uchar *>(bytes.constData()), Colormaps::ENTRIES, 1,
                  QImage::Format_RGBA8888).copy();
}

}   // namespace

WaterfallItem::WaterfallItem(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    connect(this, &WaterfallItem::displayChanged, this, &QQuickItem::update);
    connect(this, &WaterfallItem::colormapChanged, this, &QQuickItem::update);
}

void WaterfallItem::componentComplete()
{
    QQuickItem::componentComplete();
    Bridge *bridge = Bridge::instance();
    connect(bridge, &Bridge::rowsReceived, this, &WaterfallItem::takeRows);
    connect(bridge, &Bridge::binsChanged, this, [this, bridge] { resetHistory(bridge->bins()); });
    resetHistory(bridge->bins());
}

void WaterfallItem::setColormap(const QString &name)
{
    if (name == m_colormap)
        return;
    m_colormap = name;
    m_colormap_dirty = true;
    emit colormapChanged();
}

// A new FFT size: the history has another width, so it starts over.
void WaterfallItem::resetHistory(int bins)
{
    m_bins = bins;
    m_head = 0;
    m_filled_rows = 0;
    m_history_reset = true;
    m_pending_ring_rows.clear();
    m_pending_max.clear();
    m_pending_mean.clear();
    update();
}

void WaterfallItem::takeRows(int bins, int count)
{
    if (m_paused || bins != m_bins)
        return;
    Bridge *bridge = Bridge::instance();
    for (int row = 0; row < count; row++) {
        if (int(m_pending_ring_rows.size()) == PENDING_ROWS_MAX) {
            m_pending_ring_rows.erase(m_pending_ring_rows.begin());
            m_pending_max.erase(m_pending_max.begin(), m_pending_max.begin() + bins);
            m_pending_mean.erase(m_pending_mean.begin(), m_pending_mean.begin() + bins);
        }
        const size_t first = size_t(row) * bins;
        m_pending_ring_rows.push_back(m_head);
        m_pending_max.insert(m_pending_max.end(), bridge->maxBuffer().begin() + first,
                             bridge->maxBuffer().begin() + first + bins);
        m_pending_mean.insert(m_pending_mean.end(), bridge->meanBuffer().begin() + first,
                              bridge->meanBuffer().begin() + first + bins);
        m_head = (m_head + 1) % HISTORY_ROWS;
        m_filled_rows = std::min(HISTORY_ROWS, m_filled_rows + 1);
    }
    update();
}

QSGNode *WaterfallItem::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    auto *node = static_cast<WaterfallNode *>(old);
    if (!node) {
        node = new WaterfallNode;
        m_history_reset = true;
        m_colormap_dirty = true;
    }
    WaterfallMaterial &material = node->material();
    if (m_history_reset && m_bins > 0) {
        node->resetHistory(m_bins);
        m_history_reset = false;
    }
    if (m_colormap_dirty && window()) {
        QSGTexture *texture = window()->createTextureFromImage(colormap_image(m_colormap));
        texture->setFiltering(QSGTexture::Linear);
        material.setColormap(texture);
        m_colormap_dirty = false;
    }
    for (size_t row = 0; row < m_pending_ring_rows.size(); row++) {
        material.max_history.queueRow(m_pending_ring_rows[row], m_pending_max.data() + row * m_bins);
        material.mean_history.queueRow(m_pending_ring_rows[row], m_pending_mean.data() + row * m_bins);
    }
    m_pending_ring_rows.clear();
    m_pending_max.clear();
    m_pending_mean.clear();

    const double pixel_ratio = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    material.params = {float(m_view_start), float(m_view_end), float(m_db_min), float(m_db_max), std::max(1, m_bins),
                       m_head, m_filled_rows, m_use_mean ? 1 : 0, HISTORY_ROWS,
                       float(height() * pixel_ratio / HISTORY_ROWS), float(width() * pixel_ratio)};
    node->setRect(boundingRect());
    node->markMaterialDirty();
    return node;
}
