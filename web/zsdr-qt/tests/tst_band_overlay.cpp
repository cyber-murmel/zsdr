// SPDX-License-Identifier: GPL-3.0-or-later
#include "band_overlay.h"

#include <QtTest>

class TstBandOverlay : public QObject
{
    Q_OBJECT

private slots:
    void planHasTheChannelsOfBandsJs();
    void bleAdvertisingChannelsAreThe37To39();
    void wifiChannel14SitsAt2484();
    void marksInsideTheSpanCarryTheirFractions();
    void disabledGroupsAreHidden();
    void marksOutsideTheSpanAreHidden();
    void changeIsEmittedOnlyOnARealChange();
    void bleDataChannelsAreNumberedFrom0();
    void labelsAreChannelNumbers();
    void groupsSitInTheirLanes();
    void marksOfALaneDoNotOverlap();
    void advertisingFlagMarksOnlyBle();
    void titleNamesTheStandardTheChannelAndTheFrequency();
    void unknownGroupNamesDoNothing();
};

namespace {

int countOfGroup(const QVariantList &marks, const QString &group)
{
    int count = 0;
    for (const QVariant &mark : marks)
        count += mark.toMap().value("group").toString() == group;
    return count;
}

}   // namespace

void TstBandOverlay::planHasTheChannelsOfBandsJs()
{
    int wifi = 0, ble = 0, zigbee = 0;
    for (const BandOverlay::Channel &channel : BandOverlay::channels()) {
        wifi += channel.group == BandGroup::Wifi;
        ble += channel.group == BandGroup::Ble;
        zigbee += channel.group == BandGroup::Zigbee;
    }
    QCOMPARE(wifi, 14);
    QCOMPARE(ble, 40);
    QCOMPARE(zigbee, 16);
}

void TstBandOverlay::bleAdvertisingChannelsAreThe37To39()
{
    QMap<int, double> advertising;
    int highest_data_channel = -1;
    for (const BandOverlay::Channel &channel : BandOverlay::channels()) {
        if (channel.group != BandGroup::Ble)
            continue;
        if (channel.advertising)
            advertising[channel.number] = channel.center_hz;
        else
            highest_data_channel = qMax(highest_data_channel, channel.number);
    }
    QCOMPARE(advertising.value(37), 2402e6);
    QCOMPARE(advertising.value(38), 2426e6);
    QCOMPARE(advertising.value(39), 2480e6);
    QCOMPARE(highest_data_channel, 36);
}

void TstBandOverlay::wifiChannel14SitsAt2484()
{
    for (const BandOverlay::Channel &channel : BandOverlay::channels()) {
        if (channel.group == BandGroup::Wifi && channel.number == 14)
            QCOMPARE(channel.center_hz, 2484e6);
        if (channel.group == BandGroup::Wifi && channel.number == 6)
            QCOMPARE(channel.center_hz, 2437e6);
    }
}

void TstBandOverlay::marksInsideTheSpanCarryTheirFractions()
{
    BandOverlay overlay;
    overlay.setSpan(2426e6, 2448e6);   // WiFi channel 6 (2426 to 2448 MHz) fills it
    for (const QVariant &entry : overlay.marks()) {
        const QVariantMap mark = entry.toMap();
        if (mark.value("group") != "wifi" || mark.value("label") != "6")
            continue;
        QCOMPARE(mark.value("left").toDouble(), 0.0);
        QCOMPARE(mark.value("right").toDouble(), 1.0);
        QCOMPARE(mark.value("lane").toInt(), 0);
        return;
    }
    QFAIL("WiFi channel 6 is not among the marks");
}

void TstBandOverlay::disabledGroupsAreHidden()
{
    BandOverlay overlay;
    overlay.setSpan(2400e6, 2500e6);
    QVERIFY(countOfGroup(overlay.marks(), "wifi") == 14);
    overlay.setEnabled("wifi", false);
    QCOMPARE(countOfGroup(overlay.marks(), "wifi"), 0);
    QCOMPARE(countOfGroup(overlay.marks(), "ble"), 40);
    overlay.setEnabled("ble", false);
    overlay.setEnabled("zigbee", false);
    QVERIFY(overlay.marks().isEmpty());
}

void TstBandOverlay::marksOutsideTheSpanAreHidden()
{
    BandOverlay overlay;
    overlay.setSpan(2436e6, 2438e6);
    for (const QVariant &mark : overlay.marks())
        QVERIFY(mark.toMap().value("right").toDouble() > 0 && mark.toMap().value("left").toDouble() < 1);
    QCOMPARE(countOfGroup(overlay.marks(), "zigbee"), 0);   // nearest are 2435 and 2440 MHz, 1 MHz wide each side
}

void TstBandOverlay::changeIsEmittedOnlyOnARealChange()
{
    BandOverlay overlay;
    QSignalSpy spy(&overlay, &BandOverlay::changed);
    overlay.setSpan(2410e6, 2500e6);
    overlay.setSpan(2410e6, 2500e6);
    overlay.setEnabled("wifi", true);
    overlay.setEnabled("wifi", false);
    QCOMPARE(spy.count(), 2);
}

namespace {

// The first mark of the group in the span 1 MHz around `center_mhz`; wifi channels overlap, so a label can pick one.
QVariantMap markAt(BandOverlay &overlay, double center_mhz, const QString &group, const QString &label = QString())
{
    overlay.setSpan((center_mhz - 0.5) * 1e6, (center_mhz + 0.5) * 1e6);
    for (const QVariant &entry : overlay.marks()) {
        const QVariantMap mark = entry.toMap();
        if (mark.value("group") == group && (label.isEmpty() || mark.value("label") == label))
            return mark;
    }
    return {};
}

}   // namespace

void TstBandOverlay::bleDataChannelsAreNumberedFrom0()
{
    BandOverlay overlay;
    QCOMPARE(markAt(overlay, 2404, "ble").value("label").toString(), QString("0"));
    QCOMPARE(markAt(overlay, 2428, "ble").value("label").toString(), QString("11"));   // 38 sits at 2426 between 10, 11
    QCOMPARE(markAt(overlay, 2478, "ble").value("label").toString(), QString("36"));
}

void TstBandOverlay::labelsAreChannelNumbers()
{
    BandOverlay overlay;
    QCOMPARE(markAt(overlay, 2412, "wifi").value("label").toString(), QString("1"));
    QCOMPARE(markAt(overlay, 2484, "wifi").value("label").toString(), QString("14"));
    QCOMPARE(markAt(overlay, 2405, "zigbee").value("label").toString(), QString("11"));
    QCOMPARE(markAt(overlay, 2480, "zigbee").value("label").toString(), QString("26"));
    QCOMPARE(markAt(overlay, 2402, "ble").value("label").toString(), QString("37"));
}

void TstBandOverlay::groupsSitInTheirLanes()
{
    BandOverlay overlay;
    QCOMPARE(markAt(overlay, 2437, "wifi", "6").value("lane").toInt(), 0);
    QCOMPARE(markAt(overlay, 2440, "ble").value("lane").toInt(), 5);
    QCOMPARE(markAt(overlay, 2440, "zigbee").value("lane").toInt(), 6);
}

void TstBandOverlay::marksOfALaneDoNotOverlap()
{
    QMap<int, double> lane_end_hz;
    for (const BandOverlay::Channel &channel : BandOverlay::channels()) {   // of a group: by rising frequency
        QVERIFY2(channel.low_hz >= lane_end_hz.value(channel.lane, 0), qPrintable(QString::number(channel.number)));
        lane_end_hz[channel.lane] = channel.high_hz;
    }
    QCOMPARE(lane_end_hz.size(), 7);   // five of WiFi, BLE, 802.15.4
}

void TstBandOverlay::advertisingFlagMarksOnlyBle()
{
    BandOverlay overlay;
    QVERIFY(markAt(overlay, 2426, "ble").value("advertising").toBool());
    QVERIFY(!markAt(overlay, 2428, "ble").value("advertising").toBool());
    QVERIFY(!markAt(overlay, 2437, "wifi", "6").value("advertising").toBool());
    QVERIFY(!markAt(overlay, 2440, "zigbee").value("advertising").toBool());
}

void TstBandOverlay::titleNamesTheStandardTheChannelAndTheFrequency()
{
    BandOverlay overlay;
    QCOMPARE(markAt(overlay, 2437, "wifi", "6").value("title").toString(), QString("WiFi channel 6, 2437 MHz"));
    QCOMPARE(markAt(overlay, 2402, "ble").value("title").toString(), QString("BLE channel 37, 2402 MHz"));
    QCOMPARE(markAt(overlay, 2480, "zigbee").value("title").toString(), QString("802.15.4 channel 26, 2480 MHz"));
}

void TstBandOverlay::unknownGroupNamesDoNothing()
{
    BandOverlay overlay;
    overlay.setSpan(2400e6, 2500e6);
    QSignalSpy spy(&overlay, &BandOverlay::changed);
    QVERIFY(!overlay.isEnabled("lora"));
    overlay.setEnabled("lora", false);   // is not the zigbee group
    QCOMPARE(spy.count(), 0);
    QVERIFY(overlay.isEnabled("zigbee"));
    QCOMPARE(countOfGroup(overlay.marks(), "zigbee"), 16);
    QVERIFY(!BandGroups::fromName("lora").has_value());
    QCOMPARE(BandGroups::nameOf(*BandGroups::fromName("ble")), QString("ble"));
}

QTEST_APPLESS_MAIN(TstBandOverlay)
#include "tst_band_overlay.moc"
