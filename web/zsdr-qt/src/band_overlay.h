// SPDX-License-Identifier: GPL-3.0-or-later
// The 2.4 GHz channel plans of bands.js of web/zsdr-web (WiFi 1 to 14, BLE 0 to 39, 802.15.4 channels 11 to 26) and the
// marks that fall into the displayed span, one lane per group. No emscripten here: it has unit tests.
#pragma once

#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantList>

class BandOverlay : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool wifi MEMBER m_wifi NOTIFY changed)
    Q_PROPERTY(bool ble MEMBER m_ble NOTIFY changed)
    Q_PROPERTY(bool zigbee MEMBER m_zigbee NOTIFY changed)
    // Visible marks as {left, right, lane, group, label, title, advertising}; left and right are fractions of the
    // span (they may lie outside 0 to 1, the plot clips).
    Q_PROPERTY(QVariantList marks READ marks NOTIFY changed)

public:
    struct Channel
    {
        QString group;   // "wifi", "ble" or "zigbee"
        int lane = 0;
        int number = 0;
        double center_hz = 0;
        double low_hz = 0;
        double high_hz = 0;
        bool advertising = false;
    };

    explicit BandOverlay(QObject *parent = nullptr);

    // All channels of all groups, in the order of bands.js.
    static const QList<Channel> &channels();

    void setSpan(double low_hz, double high_hz);
    bool isEnabled(const QString &group) const;
    void setEnabled(const QString &group, bool enabled);
    QVariantList marks() const;

signals:
    void changed();

private:
    double m_low_hz = 2.4e9;
    double m_high_hz = 2.5e9;
    bool m_wifi = true;
    bool m_ble = true;
    bool m_zigbee = true;
};
