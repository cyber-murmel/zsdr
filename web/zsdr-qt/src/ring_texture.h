// SPDX-License-Identifier: GPL-3.0-or-later
// A float texture of HISTORY_ROWS rows by `bins` columns that the waterfall fills one row at a time. Rows are queued
// from the item's sync step and uploaded in commitTextureOperations(), on the thread that owns the QRhi. The queue
// holds QUEUE_ROWS_MAX rows: a texture that cannot be created or an item that is not drawn must not make it grow.
#pragma once

#include <QByteArray>
#include <rhi/qrhi.h>
#include <QSGTexture>

#include <atomic>
#include <deque>
#include <memory>

constexpr int HISTORY_ROWS = 2048;
constexpr int QUEUE_ROWS_MAX = 256;

class RingTexture : public QSGTexture
{
public:
    RingTexture();
    ~RingTexture() override;

    // A new width: the content is gone and the queued rows with it.
    void resize(int bins);
    void queueRow(int ring_row, const float *values);

    // The two below may be read from another thread than the one that uploads (they are atomic).
    // Rows handed to the QRhi since the last call.
    int takeUploadedRows() { return m_uploaded_rows.exchange(0); }
    // The texture of this width could not be created (wider than the GPU's texture limit, or out of memory).
    bool failed() const { return m_failed; }

    qint64 comparisonKey() const override;
    QRhiTexture *rhiTexture() const override { return m_texture.get(); }
    QSize textureSize() const override { return QSize(m_bins, HISTORY_ROWS); }
    bool hasAlphaChannel() const override { return false; }
    bool hasMipmaps() const override { return false; }
    void commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *updates) override;

private:
    struct QueuedRow
    {
        int ring_row;
        QByteArray bytes;
    };

    bool ensureTexture(QRhi *rhi);

    std::unique_ptr<QRhiTexture> m_texture;
    std::deque<QueuedRow> m_queue;
    std::atomic<int> m_uploaded_rows{0};
    std::atomic<bool> m_failed{false};
    int m_bins = 1;
};
