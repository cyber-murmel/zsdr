// SPDX-License-Identifier: GPL-3.0-or-later
#include "band_overlay.h"

#include <QVariantMap>

#include <utility>

namespace {

constexpr double WIFI_CHANNEL_WIDTH_HZ = 22e6;
constexpr double NARROW_HALF_WIDTH_HZ = 1e6;   // BLE and 802.15.4 channels span 2 MHz
constexpr int WIFI_CHANNELS = 14;
constexpr int WIFI_CHANNELS_ON_THE_GRID = 13;   // channel 14 sits alone at 2484 MHz
// 22 MHz wide channels on a 5 MHz grid: a channel overlaps the next four, the fifth is clear of it.
constexpr int WIFI_LANES = 5;
constexpr int BLE_LANE = WIFI_LANES;
constexpr int ZIGBEE_LANE = BLE_LANE + 1;
constexpr int BLE_CHANNELS = 40;
constexpr int ZIGBEE_CHANNELS = 16;
constexpr int ZIGBEE_FIRST_CHANNEL = 11;

BandOverlay::Channel makeChannel(BandGroup group, int lane, int number, double center_hz, double half_width_hz)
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
        const bool on_the_grid = index < WIFI_CHANNELS_ON_THE_GRID;
        const double center_mhz = on_the_grid ? 2412 + 5 * index : 2484;
        const int lane = on_the_grid ? index % WIFI_LANES : 0;   // channel 14 starts where 11, in lane 0, ends
        list.append(makeChannel(BandGroup::Wifi, lane, index + 1, center_mhz * 1e6, WIFI_CHANNEL_WIDTH_HZ / 2));
    }
}

void addBle(QList<BandOverlay::Channel> &list)
{
    int data_channel = 0;
    for (int step = 0; step < BLE_CHANNELS; step++) {
        const double center_mhz = 2402 + 2 * step;
        const int advertising = advertisingNumber(center_mhz);
        BandOverlay::Channel channel = makeChannel(BandGroup::Ble, BLE_LANE,
                                                   advertising >= 0 ? advertising : data_channel++,
                                                   center_mhz * 1e6, NARROW_HALF_WIDTH_HZ);
        channel.advertising = advertising >= 0;
        list.append(channel);
    }
}

void addZigbee(QList<BandOverlay::Channel> &list)
{
    for (int index = 0; index < ZIGBEE_CHANNELS; index++)
        list.append(makeChannel(BandGroup::Zigbee, ZIGBEE_LANE, ZIGBEE_FIRST_CHANNEL + index,
                                (2405 + 5 * index) * 1e6, NARROW_HALF_WIDTH_HZ));
}

QString displayName(BandGroup group)
{
    switch (group) {
    case BandGroup::Wifi:
        return "WiFi";
    case BandGroup::Ble:
        return "BLE";
    case BandGroup::Zigbee:
        return "802.15.4";
    }
    return {};
}

QString titleOf(const BandOverlay::Channel &channel)
{
    const QString name = displayName(channel.group);
    return QStringLiteral("%1 channel %2, %3 MHz").arg(name).arg(channel.number).arg(channel.center_hz / 1e6);
}

}   // namespace

namespace BandGroups {

std::optional<BandGroup> fromName(const QString &name)
{
    for (BandGroup group : {BandGroup::Wifi, BandGroup::Ble, BandGroup::Zigbee}) {
        if (nameOf(group) == name)
            return group;
    }
    return std::nullopt;
}

QString nameOf(BandGroup group)
{
    switch (group) {
    case BandGroup::Wifi:
        return "wifi";
    case BandGroup::Ble:
        return "ble";
    case BandGroup::Zigbee:
        return "zigbee";
    }
    return {};
}

}   // namespace BandGroups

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

const bool *BandOverlay::flagOf(BandGroup group) const
{
    switch (group) {
    case BandGroup::Wifi:
        return &m_wifi;
    case BandGroup::Ble:
        return &m_ble;
    case BandGroup::Zigbee:
        return &m_zigbee;
    }
    return nullptr;
}

bool *BandOverlay::flagOf(BandGroup group)
{
    return const_cast<bool *>(std::as_const(*this).flagOf(group));
}

bool BandOverlay::isEnabled(const QString &group) const
{
    const std::optional<BandGroup> known = BandGroups::fromName(group);
    return known && *flagOf(*known);
}

void BandOverlay::setEnabled(const QString &group, bool enabled)
{
    const std::optional<BandGroup> known = BandGroups::fromName(group);
    if (!known || *flagOf(*known) == enabled)
        return;
    *flagOf(*known) = enabled;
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
        if (!isEnabled(BandGroups::nameOf(channel.group)) || right <= 0 || left >= 1)
            continue;
        visible.append(QVariantMap{{"left", left}, {"right", right}, {"lane", channel.lane},
                                   {"group", BandGroups::nameOf(channel.group)},
                                   {"label", QString::number(channel.number)},
                                   {"title", titleOf(channel)}, {"advertising", channel.advertising}});
    }
    return visible;
}
