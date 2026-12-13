// SPDX-License-Identifier: GPL-3.0-or-later
#include "load_meter.h"

#include <QtTest>

class TstLoadMeter : public QObject
{
    Q_OBJECT

private slots:
    void emptyPeriodReportsZeros();
    void lateTimersGiveMeanAndMax();
    void earlyTimerCountsAsNotLate();
    void frameIntervalsStartWithTheSecondFrame();
    void drawTimesGiveMeanAndMax();
    void takeStartsANewPeriodButKeepsTheLastFrame();
    void aForgottenFrameMarkRecordsNoGap();
    void busyShareIsDrawPlusWorkOverThePeriod();
};

void TstLoadMeter::emptyPeriodReportsZeros()
{
    LoadMeter meter;
    const QVariantMap report = meter.take();
    for (const char *key : {"late_mean_ms", "late_max_ms", "frame_mean_ms", "frame_max_ms", "draw_mean_ms",
                            "draw_max_ms"})
        QCOMPARE(report.value(key).toDouble(), 0.0);
    QCOMPARE(report.value("ticks").toInt(), 0);
}

void TstLoadMeter::lateTimersGiveMeanAndMax()
{
    LoadMeter meter;
    meter.noteTimerTick(112, 110);
    meter.noteTimerTick(130, 120);
    const QVariantMap report = meter.take();
    QCOMPARE(report.value("late_mean_ms").toDouble(), 6.0);
    QCOMPARE(report.value("late_max_ms").toDouble(), 10.0);
    QCOMPARE(report.value("ticks").toInt(), 2);
}

void TstLoadMeter::earlyTimerCountsAsNotLate()
{
    LoadMeter meter;
    meter.noteTimerTick(99, 100);
    QCOMPARE(meter.take().value("late_max_ms").toDouble(), 0.0);
}

void TstLoadMeter::frameIntervalsStartWithTheSecondFrame()
{
    LoadMeter meter;
    meter.beginFrame(1000);
    meter.endDraw(1000, 1002);
    meter.beginFrame(1016);
    meter.endDraw(1016, 1018);
    meter.beginFrame(1050);
    meter.endDraw(1050, 1051);
    const QVariantMap report = meter.take();
    QCOMPARE(report.value("frame_max_ms").toDouble(), 34.0);
    QCOMPARE(report.value("frame_mean_ms").toDouble(), 50.0 / 3);   // two intervals over three frames, as the mean of the intervals
}

void TstLoadMeter::drawTimesGiveMeanAndMax()
{
    LoadMeter meter;
    meter.endDraw(10, 12);
    meter.endDraw(30, 36);
    const QVariantMap report = meter.take();
    QCOMPARE(report.value("draw_mean_ms").toDouble(), 4.0);
    QCOMPARE(report.value("draw_max_ms").toDouble(), 6.0);
}

void TstLoadMeter::takeStartsANewPeriodButKeepsTheLastFrame()
{
    LoadMeter meter;
    meter.beginFrame(100);
    meter.endDraw(100, 101);
    meter.take();
    meter.beginFrame(120);
    meter.endDraw(120, 121);
    const QVariantMap report = meter.take();
    QCOMPARE(report.value("frame_max_ms").toDouble(), 20.0);
    QCOMPARE(meter.take().value("frame_max_ms").toDouble(), 0.0);
}

void TstLoadMeter::aForgottenFrameMarkRecordsNoGap()
{
    LoadMeter meter;
    meter.beginFrame(100);
    meter.forgetFrameMark();
    meter.beginFrame(60000);   // the first frame after a hidden tab
    meter.beginFrame(60016);
    meter.endDraw(60000, 60001);
    meter.endDraw(60016, 60017);
    const QVariantMap report = meter.take();
    QCOMPARE(report.value("frame_max_ms").toDouble(), 16.0);
}

void TstLoadMeter::busyShareIsDrawPlusWorkOverThePeriod()
{
    LoadMeter meter;
    meter.endDraw(0, 6);
    meter.endDraw(10, 16);
    meter.noteWork(28);
    QCOMPARE(meter.take(100).value("busy_share").toDouble(), 0.4);
    QCOMPARE(meter.take(200).value("busy_share").toDouble(), 0.0);   // a new period
    meter.noteWork(500);
    QCOMPARE(meter.take(300).value("busy_share").toDouble(), 1.0);   // capped
}

QTEST_APPLESS_MAIN(TstLoadMeter)
#include "tst_load_meter.moc"
