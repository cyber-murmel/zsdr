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
#include <atomic>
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

class WaterfallMaterial : public QSGMaterial
{
public:
    // Blending on: the shader returns premultiplied colour times qt_Opacity, so a faded waterfall shows what is behind.
    WaterfallMaterial() { setFlag(QSGMaterial::Blending, true); }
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
    std::atomic<int> drawn_rows{0};   // written by the render thread, taken by the item while it syncs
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
        auto *material = static_cast<WaterfallMaterial *>(new_material);
        std::memcpy(bytes + PARAMS_OFFSET, &material->params, sizeof(WaterfallParams));
        // The draw that follows samples the rows uploaded so far.
        material->drawn_rows += material->max_history.takeUploadedRows();
        material->mean_history.takeUploadedRows();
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

    bool textureFailed() const { return m_material.max_history.failed() || m_material.mean_history.failed(); }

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
    clearPending();
    update();
}

void WaterfallItem::clearPending()
{
    m_pending_first = 0;
    m_pending_count = 0;
    m_pending_ring_rows.assign(QUEUE_ROWS_MAX, 0);
    m_pending_max.resize(size_t(QUEUE_ROWS_MAX) * std::max(1, m_bins));
    m_pending_mean.resize(m_pending_max.size());
}

void WaterfallItem::takeRows(int bins, int count)
{
    if (m_paused || bins != m_bins)
        return;
    Bridge *bridge = Bridge::instance();
    for (int row = 0; row < count; row++) {
        if (m_pending_count == QUEUE_ROWS_MAX) {   // nobody draws: the oldest row is lost, as the ring would lose it
            m_pending_first = (m_pending_first + 1) % QUEUE_ROWS_MAX;
            m_pending_count--;
        }
        const int slot = (m_pending_first + m_pending_count) % QUEUE_ROWS_MAX;
        const size_t source = size_t(row) * bins;
        const size_t target = size_t(slot) * bins;
        m_pending_ring_rows[slot] = m_head;
        std::copy_n(bridge->maxBuffer().begin() + source, bins, m_pending_max.begin() + target);
        std::copy_n(bridge->meanBuffer().begin() + source, bins, m_pending_mean.begin() + target);
        m_pending_count++;
        m_head = (m_head + 1) % HISTORY_ROWS;
        m_filled_rows = std::min(HISTORY_ROWS, m_filled_rows + 1);
    }
    update();
}

void WaterfallItem::queuePendingRows(RingTexture &max_history, RingTexture &mean_history)
{
    for (int i = 0; i < m_pending_count; i++) {
        const int slot = (m_pending_first + i) % QUEUE_ROWS_MAX;
        max_history.queueRow(m_pending_ring_rows[slot], m_pending_max.data() + size_t(slot) * m_bins);
        mean_history.queueRow(m_pending_ring_rows[slot], m_pending_mean.data() + size_t(slot) * m_bins);
    }
    m_pending_first = 0;
    m_pending_count = 0;
}

QSGNode *WaterfallItem::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    auto *node = static_cast<WaterfallNode *>(old);
    if (!node) {
        node = new WaterfallNode;
        m_head = 0;   // the new textures are empty: the rows of the old ones are gone
        m_filled_rows = 0;
        clearPending();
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
    queuePendingRows(material.max_history, material.mean_history);
    Bridge::instance()->noteDrawnRows(material.drawn_rows.exchange(0));
    if (node->textureFailed())
        Bridge::instance()->noteRenderError(
            QStringLiteral("waterfall texture of %1 bins cannot be created").arg(m_bins));

    const double pixel_ratio = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    material.params = {float(m_view_start), float(m_view_end), float(m_db_min), float(m_db_max), std::max(1, m_bins),
                       m_head, m_filled_rows, m_use_mean ? 1 : 0, HISTORY_ROWS,
                       float(height() * pixel_ratio / HISTORY_ROWS), float(width() * pixel_ratio)};
    node->setRect(boundingRect());
    node->markMaterialDirty();
    return node;
}
