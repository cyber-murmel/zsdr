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
    void drawsPlusOtherWorkOfAFrameMakeTheLoopBusy();
    void resetForgetsTheRate();
    void aDropFrom144To60WithLightDrawsIsFollowed();
    void aDropFrom60To30WithLightDrawsIsFollowed();
    void aBusyFirstProbeAtTheAssumedRateOrMoreIsTaken();
    void aBusyProbeAboveTheKnownRateIsTaken();
    void anOverloadedStartDoesNotLockInALowRate();
    void aSlowerDisplayIsFollowedOnceTheOldProbesAreGone();
    void probesThatAreNotPositiveAreIgnored();
};

void TstDisplayRate::isZeroBeforeTheFirstProbe()
{
    QCOMPARE(DisplayRate().hz(), 0.0);
}

// The busy share of a window at probed frames per second with this much work per frame.
static double share(double probe_hz, double work_ms)
{
    return work_ms * probe_hz / 1000.0;
}

void TstDisplayRate::aProbeOfAnIdleLoopLowersTheRate()
{
    DisplayRate rate;
    rate.note(60, share(60, 1));
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++)
        rate.note(30, share(30, 2));   // Energy Saver: 30 Hz with an idle loop
    QCOMPARE(rate.hz(), 30.0);
}

void TstDisplayRate::probesOfABusyLoopDoNotLowerTheRate()
{
    DisplayRate rate;
    rate.note(60, share(60, 1));
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, share(30, 25));   // 25 ms per frame: every probe reads 30 Hz, the display still is 60 Hz
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::drawsOfAFrameEachDoNotMakeTheSlowedProbeIdle()
{
    DisplayRate rate;
    rate.note(60, share(60, 1));
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, share(30, 12 + 5));   // 12 ms draws and 5 ms other work: judged at the slowed 30 Hz it looks idle
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::drawsPlusOtherWorkOfAFrameMakeTheLoopBusy()
{
    DisplayRate rate;
    rate.note(60, share(60, 1));
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(40, share(40, 6 + 14));   // 6 ms draws and 14 ms of row copies and messages: 40 Hz, not 60
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::anOverloadedStartDoesNotLockInALowRate()
{
    DisplayRate rate;
    rate.note(30, share(30, 30));   // the first probe of an overloaded page reads 30 Hz
    QCOMPARE(rate.hz(), 0.0);
    rate.note(60, share(60, 1));
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aSlowerDisplayIsFollowedOnceTheOldProbesAreGone()
{
    DisplayRate rate;
    rate.note(144, share(144, 1));
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++) {
        QCOMPARE(rate.hz(), 144.0);
        rate.note(60, share(60, 1));
    }
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::resetForgetsTheRate()
{
    DisplayRate rate;
    rate.note(144, share(144, 1));
    rate.reset();
    QCOMPARE(rate.hz(), 0.0);
    rate.note(60, share(60, 1));
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aDropFrom144To60WithLightDrawsIsFollowed()
{
    DisplayRate rate;
    rate.note(144, share(144, 1));
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++)
        rate.note(60, share(60, 4));   // Energy Saver: 4 ms draws are 0.58 of a 144 Hz frame, no overload
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aDropFrom60To30WithLightDrawsIsFollowed()
{
    DisplayRate rate;
    rate.note(60, share(60, 1));
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++)
        rate.note(30, share(30, 9));   // 9 ms draws are 0.54 of a 60 Hz frame
    QCOMPARE(rate.hz(), 30.0);
}

void TstDisplayRate::aBusyFirstProbeAtTheAssumedRateOrMoreIsTaken()
{
    DisplayRate rate;
    rate.note(144, share(144, 20));   // 20 ms of work per frame, yet the probe reads 144: the display is that fast
    QCOMPARE(rate.hz(), 144.0);
    DisplayRate at_assumed;
    at_assumed.note(PerfWarning::ASSUMED_DISPLAY_HZ, share(PerfWarning::ASSUMED_DISPLAY_HZ, 30));
    QCOMPARE(at_assumed.hz(), PerfWarning::ASSUMED_DISPLAY_HZ);
}

void TstDisplayRate::aBusyProbeAboveTheKnownRateIsTaken()
{
    DisplayRate rate;
    rate.note(30, share(30, 2));
    rate.note(60, share(60, 25));   // busy, but not lower than what is known: it can only raise
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::probesThatAreNotPositiveAreIgnored()
{
    DisplayRate rate;
    rate.note(0, 0.1);
    rate.note(-5, 0.1);
    QCOMPARE(rate.hz(), 0.0);
}

QTEST_APPLESS_MAIN(TstDisplayRate)
#include "tst_display_rate.moc"
