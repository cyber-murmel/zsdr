// SPDX-License-Identifier: GPL-3.0-or-later
#include "display_rate.h"

#include <QtTest>

class TstDisplayRate : public QObject
{
    Q_OBJECT

private slots:
    void isZeroBeforeTheFirstProbe();
    void aProbeOfAnIdleLoopLowersTheRate();
    void probesOfABusyLoopDoNotLowerTheRate();
    void drawsOfAFrameEachDoNotMakeTheSlowedProbeIdle();
    void aLateTimerMakesTheLoopBusyToo();
    void anOverloadedStartDoesNotLockInALowRate();
    void aSlowerDisplayIsFollowedOnceTheOldProbesAreGone();
    void probesThatAreNotPositiveAreIgnored();
};

void TstDisplayRate::isZeroBeforeTheFirstProbe()
{
    QCOMPARE(DisplayRate().hz(), 0.0);
}

void TstDisplayRate::aProbeOfAnIdleLoopLowersTheRate()
{
    DisplayRate rate;
    rate.note(60, 1, 0);
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 2, 0);   // Energy Saver: 30 Hz with an idle loop
    QCOMPARE(rate.hz(), 30.0);
}

void TstDisplayRate::probesOfABusyLoopDoNotLowerTheRate()
{
    DisplayRate rate;
    rate.note(60, 1, 0);
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 25, 0);   // 25 ms draws: every probe reads 30 Hz, the display still is 60 Hz
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::drawsOfAFrameEachDoNotMakeTheSlowedProbeIdle()
{
    DisplayRate rate;
    rate.note(60, 1, 0);
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 10 + i % 6, 0);   // 10-15 ms draws: 12 * 2 * 30 Hz looks idle, but 12 * 2 * 60 Hz does not
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aLateTimerMakesTheLoopBusyToo()
{
    DisplayRate rate;
    rate.note(60, 1, 0);
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 2, 20);   // short draws, but the main thread did other work: timers come 20 ms late
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::anOverloadedStartDoesNotLockInALowRate()
{
    DisplayRate rate;
    rate.note(30, 25, 0);   // the first probe of an overloaded page reads 30 Hz
    QCOMPARE(rate.hz(), 0.0);
    rate.note(60, 1, 0);
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aSlowerDisplayIsFollowedOnceTheOldProbesAreGone()
{
    DisplayRate rate;
    rate.note(144, 1, 0);
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++) {
        QCOMPARE(rate.hz(), 144.0);
        rate.note(60, 1, 0);
    }
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::probesThatAreNotPositiveAreIgnored()
{
    DisplayRate rate;
    rate.note(0, 1, 0);
    rate.note(-5, 1, 0);
    QCOMPARE(rate.hz(), 0.0);
}

QTEST_APPLESS_MAIN(TstDisplayRate)
#include "tst_display_rate.moc"
