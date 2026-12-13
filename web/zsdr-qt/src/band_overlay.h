// SPDX-License-Identifier: GPL-3.0-or-later
// The 2.4 GHz channel plans (WiFi 1 to 14, BLE 0 to 39, 802.15.4 channels 11 to 26) and the
// marks that fall into the displayed span, in lanes without overlaps. No emscripten here: it has unit tests.
#pragma once

#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantList>

#include <optional>

enum class BandGroup { Wifi, Ble, Zigbee };

namespace BandGroups {

// "wifi", "ble" or "zigbee" (the keys of the hash and of window.zsdr.set_band); no value for any other name.
std::optional<BandGroup> fromName(const QString &name);
QString nameOf(BandGroup group);

}   // namespace BandGroups

class BandOverlay : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool wifi MEMBER m_wifi NOTIFY changed)
    Q_PROPERTY(bool ble MEMBER m_ble NOTIFY changed)
    Q_PROPERTY(bool zigbee MEMBER m_zigbee NOTIFY changed)
    // Visible marks as {left, right, lane, group, label, title, advertising}; left and right are fractions of the
    // span (they may lie outside 0 to 1, the plot clips). A channel keeps its lane: the overlapping WiFi
    // channels are staggered over lanes 0 to 4, BLE is in 5, 802.15.4 in 6.
    Q_PROPERTY(QVariantList marks READ marks NOTIFY changed)

public:
    struct Channel
    {
        BandGroup group = BandGroup::Wifi;
        int lane = 0;
        int number = 0;
        double center_hz = 0;
        double low_hz = 0;
        double high_hz = 0;
        bool advertising = false;
    };

    explicit BandOverlay(QObject *parent = nullptr);

    // All channels of all groups, in the order WiFi, BLE, 802.15.4.
    static const QList<Channel> &channels();

    void setSpan(double low_hz, double high_hz);
    // An unknown group name is not enabled, and enabling it does nothing.
    bool isEnabled(const QString &group) const;
    void setEnabled(const QString &group, bool enabled);
    QVariantList marks() const;

signals:
    void changed();

private:
    const bool *flagOf(BandGroup group) const;
    bool *flagOf(BandGroup group);

    double m_low_hz = 2.4e9;
    double m_high_hz = 2.5e9;
    bool m_wifi = true;
    bool m_ble = true;
    bool m_zigbee = true;
};
