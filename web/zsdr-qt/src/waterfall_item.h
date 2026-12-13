// SPDX-License-Identifier: GPL-3.0-or-later
// The waterfall: a QQuickItem whose scene graph node draws a ring texture of dB rows through its own material
// (shaders/waterfall.*). Rows come from the Bridge, one row of the ring per accepted row.
#pragma once

#include <QQmlEngine>
#include <QQuickItem>

#include <vector>

class WaterfallItem : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(double dbMin MEMBER m_db_min NOTIFY displayChanged)
    Q_PROPERTY(double dbMax MEMBER m_db_max NOTIFY displayChanged)
    Q_PROPERTY(double viewStart MEMBER m_view_start NOTIFY displayChanged)
    Q_PROPERTY(double viewEnd MEMBER m_view_end NOTIFY displayChanged)
    Q_PROPERTY(bool useMean MEMBER m_use_mean NOTIFY displayChanged)
    Q_PROPERTY(bool paused MEMBER m_paused NOTIFY displayChanged)
    Q_PROPERTY(QString colormap READ colormap WRITE setColormap NOTIFY colormapChanged)

public:
    explicit WaterfallItem(QQuickItem *parent = nullptr);

    QString colormap() const { return m_colormap; }
    void setColormap(const QString &name);

signals:
    void displayChanged();
    void colormapChanged();

protected:
    void componentComplete() override;
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

private:
    void resetHistory(int bins);
    void takeRows(int bins, int count);

    double m_db_min = -110;
    double m_db_max = -10;
    double m_view_start = 0;
    double m_view_end = 1;
    bool m_use_mean = false;
    bool m_paused = false;
    QString m_colormap = QStringLiteral("turbo");
    bool m_colormap_dirty = true;
    bool m_history_reset = true;
    int m_bins = 0;
    int m_head = 0;
    int m_filled_rows = 0;
    std::vector<int> m_pending_ring_rows;
    std::vector<float> m_pending_max;   // one row of m_bins floats per entry of m_pending_ring_rows
    std::vector<float> m_pending_mean;
};
