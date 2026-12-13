// SPDX-License-Identifier: GPL-3.0-or-later
#include "band_overlay.h"

#include <QVariantMap>

namespace {

constexpr double WIFI_CHANNEL_WIDTH_HZ = 22e6;
constexpr double NARROW_HALF_WIDTH_HZ = 1e6;   // BLE and 802.15.4 channels span 2 MHz
constexpr int WIFI_CHANNELS = 14;
constexpr int WIFI_CHANNELS_ON_THE_GRID = 13;   // channel 14 sits alone at 2484 MHz
constexpr int BLE_CHANNELS = 40;
constexpr int ZIGBEE_CHANNELS = 16;
constexpr int ZIGBEE_FIRST_CHANNEL = 11;

BandOverlay::Channel makeChannel(const QString &group, int lane, int number, double center_hz, double half_width_hz)
{
    BandOverlay::Channel channel;
    channel.group = group;
    channel.lane = lane;
    channel.number = number;
    channel.center_hz = center_hz;
    channel.low_hz = center_hz - half_width_hz;
    channel.high_hz = center_hz + half_width_hz;
    return channel;
}

// BLE advertising channels 37, 38, 39 sit at 2402, 2426 and 2480 MHz; data channels 0 to 36 fill the gaps in
// 2 MHz steps.
int advertisingNumber(double center_mhz)
{
    if (center_mhz == 2402)
        return 37;
    if (center_mhz == 2426)
        return 38;
    return center_mhz == 2480 ? 39 : -1;
}

void addWifi(QList<BandOverlay::Channel> &list)
{
    for (int index = 0; index < WIFI_CHANNELS; index++) {
        const double center_mhz = index < WIFI_CHANNELS_ON_THE_GRID ? 2412 + 5 * index : 2484;
        list.append(makeChannel("wifi", 0, index + 1, center_mhz * 1e6, WIFI_CHANNEL_WIDTH_HZ / 2));
    }
}

void addBle(QList<BandOverlay::Channel> &list)
{
    int data_channel = 0;
    for (int step = 0; step < BLE_CHANNELS; step++) {
        const double center_mhz = 2402 + 2 * step;
        const int advertising = advertisingNumber(center_mhz);
        BandOverlay::Channel channel = makeChannel("ble", 1, advertising >= 0 ? advertising : data_channel++,
                                                   center_mhz * 1e6, NARROW_HALF_WIDTH_HZ);
        channel.advertising = advertising >= 0;
        list.append(channel);
    }
}

void addZigbee(QList<BandOverlay::Channel> &list)
{
    for (int index = 0; index < ZIGBEE_CHANNELS; index++)
        list.append(makeChannel("zigbee", 2, ZIGBEE_FIRST_CHANNEL + index, (2405 + 5 * index) * 1e6,
                                NARROW_HALF_WIDTH_HZ));
}

QString titleOf(const BandOverlay::Channel &channel)
{
    const QString name = channel.group == "wifi" ? "WiFi" : channel.group == "ble" ? "BLE" : "802.15.4";
    return QStringLiteral("%1 channel %2, %3 MHz").arg(name).arg(channel.number).arg(channel.center_hz / 1e6);
}

}   // namespace

BandOverlay::BandOverlay(QObject *parent) : QObject(parent) {}

const QList<BandOverlay::Channel> &BandOverlay::channels()
{
    static const QList<Channel> list = [] {
        QList<Channel> built;
        addWifi(built);
        addBle(built);
        addZigbee(built);
        return built;
    }();
    return list;
}

void BandOverlay::setSpan(double low_hz, double high_hz)
{
    if (low_hz == m_low_hz && high_hz == m_high_hz)
        return;
    m_low_hz = low_hz;
    m_high_hz = high_hz;
    emit changed();
}

bool BandOverlay::isEnabled(const QString &group) const
{
    return group == "wifi" ? m_wifi : group == "ble" ? m_ble : m_zigbee;
}

void BandOverlay::setEnabled(const QString &group, bool enabled)
{
    bool &flag = group == "wifi" ? m_wifi : group == "ble" ? m_ble : m_zigbee;
    if (flag == enabled)
        return;
    flag = enabled;
    emit changed();
}

QVariantList BandOverlay::marks() const
{
    QVariantList visible;
    const double span_hz = m_high_hz - m_low_hz;
    if (!(span_hz > 0))
        return visible;
    for (const Channel &channel : channels()) {
        const double left = (channel.low_hz - m_low_hz) / span_hz;
        const double right = (channel.high_hz - m_low_hz) / span_hz;
        if (!isEnabled(channel.group) || right <= 0 || left >= 1)
            continue;
        visible.append(QVariantMap{{"left", left}, {"right", right}, {"lane", channel.lane},
                                   {"group", channel.group}, {"label", QString::number(channel.number)},
                                   {"title", titleOf(channel)}, {"advertising", channel.advertising}});
    }
    return visible;
}
