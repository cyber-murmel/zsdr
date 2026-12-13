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
    void aBusyFirstProbeIsTakenAndLaterProbesRaiseIt();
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
    rate.note(60, 1);
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 2);   // Energy Saver: 30 Hz with an idle loop
    QCOMPARE(rate.hz(), 30.0);
}

void TstDisplayRate::probesOfABusyLoopDoNotLowerTheRate()
{
    DisplayRate rate;
    rate.note(60, 1);
    for (int i = 0; i < 2 * DisplayRate::PROBES_KEPT; i++)
        rate.note(30, 25);   // 25 ms draws: every probe reads 30 Hz, the display still is 60 Hz
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aBusyFirstProbeIsTakenAndLaterProbesRaiseIt()
{
    DisplayRate rate;
    rate.note(30, 25);
    QCOMPARE(rate.hz(), 30.0);
    rate.note(60, 1);
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aSlowerDisplayIsFollowedOnceTheOldProbesAreGone()
{
    DisplayRate rate;
    rate.note(144, 1);
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++) {
        QCOMPARE(rate.hz(), 144.0);
        rate.note(60, 1);
    }
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::probesThatAreNotPositiveAreIgnored()
{
    DisplayRate rate;
    rate.note(0, 1);
    rate.note(-5, 1);
    QCOMPARE(rate.hz(), 0.0);
}

QTEST_APPLESS_MAIN(TstDisplayRate)
#include "tst_display_rate.moc"
