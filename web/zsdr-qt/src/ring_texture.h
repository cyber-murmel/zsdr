// SPDX-License-Identifier: GPL-3.0-or-later
// A float texture of HISTORY_ROWS rows by `bins` columns that the waterfall fills one row at a time. Rows are queued
// from the item's sync step and uploaded in commitTextureOperations(), on the thread that owns the QRhi.
#pragma once

#include <QByteArray>
#include <rhi/qrhi.h>
#include <QSGTexture>

#include <functional>
#include <memory>
#include <vector>

constexpr int HISTORY_ROWS = 2048;

class RingTexture : public QSGTexture
{
public:
    // on_uploaded(count) is called after each batch of rows has been handed to the QRhi.
    explicit RingTexture(std::function<void(int)> on_uploaded = {});
    ~RingTexture() override;

    // A new width: the content is gone and the queued rows with it.
    void resize(int bins);
    void queueRow(int ring_row, const float *values);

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

    std::function<void(int)> m_on_uploaded;
    std::unique_ptr<QRhiTexture> m_texture;
    std::vector<QueuedRow> m_queue;
    int m_bins = 1;
};
