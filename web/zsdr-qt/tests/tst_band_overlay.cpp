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
        wifi += channel.group == "wifi";
        ble += channel.group == "ble";
        zigbee += channel.group == "zigbee";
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
        if (channel.group != "ble")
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
        if (channel.group == "wifi" && channel.number == 14)
            QCOMPARE(channel.center_hz, 2484e6);
        if (channel.group == "wifi" && channel.number == 6)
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

QTEST_APPLESS_MAIN(TstBandOverlay)
#include "tst_band_overlay.moc"
