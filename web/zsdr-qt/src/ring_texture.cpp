// SPDX-License-Identifier: GPL-3.0-or-later
#include "ring_texture.h"

RingTexture::RingTexture()
{
    setFiltering(QSGTexture::Nearest);   // 32 bit float textures are not filterable in WebGL2
}

RingTexture::~RingTexture() = default;

void RingTexture::resize(int bins)
{
    m_bins = bins;
    m_texture.reset();
    m_queue.clear();
    m_failed = false;
}

void RingTexture::queueRow(int ring_row, const float *values)
{
    if (m_failed)
        return;
    if (int(m_queue.size()) == QUEUE_ROWS_MAX)
        m_queue.pop_front();
    m_queue.push_back({ring_row, QByteArray(reinterpret_cast<const char *>(values), m_bins * int(sizeof(float)))});
}

qint64 RingTexture::comparisonKey() const
{
    return qint64(reinterpret_cast<quintptr>(m_texture ? static_cast<const void *>(m_texture.get()) : this));
}

bool RingTexture::ensureTexture(QRhi *rhi)
{
    if (m_texture)
        return true;
    if (m_failed)
        return false;
    const bool fits = m_bins <= rhi->resourceLimit(QRhi::TextureSizeMax);
    m_texture.reset(fits ? rhi->newTexture(QRhiTexture::R32F, textureSize()) : nullptr);
    if (m_texture && m_texture->create())
        return true;
    m_texture.reset();
    m_failed = true;
    m_queue.clear();
    return false;
}

void RingTexture::commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (!ensureTexture(rhi) || m_queue.empty())
        return;
    std::vector<QRhiTextureUploadEntry> entries;
    for (const QueuedRow &row : m_queue) {
        QRhiTextureSubresourceUploadDescription description(row.bytes.constData(), quint32(row.bytes.size()));
        description.setSourceSize(QSize(m_bins, 1));
        description.setDestinationTopLeft(QPoint(0, row.ring_row));
        entries.emplace_back(0, 0, description);
    }
    QRhiTextureUploadDescription upload;
    upload.setEntries(entries.begin(), entries.end());
    updates->uploadTexture(m_texture.get(), upload);
    m_uploaded_rows += int(m_queue.size());
    m_queue.clear();
}
