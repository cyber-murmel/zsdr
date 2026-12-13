// SPDX-License-Identifier: GPL-3.0-or-later
// The spectrum panel: grid and three line strips (mean, max of the last row, decaying max-hold) as scene graph
// nodes. Every bin is a vertex up to one per pixel, above that each pixel pair of columns keeps its
// smallest and largest bin: a one bin burst stays a visible spike at any zoom (as spectrum.js).
#pragma once

#include <QList>
#include <QQmlEngine>
#include <QQuickItem>

#include <vector>

class SpectrumItem : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(double dbMin MEMBER m_db_min NOTIFY displayChanged)
    Q_PROPERTY(double dbMax MEMBER m_db_max NOTIFY displayChanged)
    Q_PROPERTY(double viewStart MEMBER m_view_start NOTIFY displayChanged)
    Q_PROPERTY(double viewEnd MEMBER m_view_end NOTIFY displayChanged)
    Q_PROPERTY(bool paused MEMBER m_paused NOTIFY displayChanged)
    Q_PROPERTY(double rowPeriodS MEMBER m_row_period_s NOTIFY displayChanged)
    // Grid lines as fractions of the item, 0 to 1 from the left (x) and from the bottom (y).
    Q_PROPERTY(QList<double> gridX MEMBER m_grid_x NOTIFY displayChanged)
    Q_PROPERTY(QList<double> gridY MEMBER m_grid_y NOTIFY displayChanged)

public:
    explicit SpectrumItem(QQuickItem *parent = nullptr);

    Q_INVOKABLE void resetHold();

signals:
    void displayChanged();

protected:
    void componentComplete() override;
    void geometryChange(const QRectF &new_geometry, const QRectF &old_geometry) override;
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

private:
    void resetTraces(int bins);
    void takeRows(int bins, int count);

    double m_db_min = -110;
    double m_db_max = -10;
    double m_view_start = 0;
    double m_view_end = 1;
    bool m_paused = false;
    double m_row_period_s = 1.0 / 60;
    QList<double> m_grid_x;
    QList<double> m_grid_y;
    std::vector<float> m_max_db;
    std::vector<float> m_mean_db;
    std::vector<float> m_hold_db;
};
