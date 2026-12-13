// SPDX-License-Identifier: GPL-3.0-or-later
#include "display_rate.h"

#include <QtTest>

class TstDisplayRate : public QObject
{
    Q_OBJECT

private slots:
    void isZeroBeforeTheFirstProbe();
    void aBusyProbeDoesNotLowerTheRate();
    void aSlowerDisplayIsFollowedOnceTheOldProbesAreGone();
    void probesThatAreNotPositiveAreIgnored();
};

void TstDisplayRate::isZeroBeforeTheFirstProbe()
{
    QCOMPARE(DisplayRate().hz(), 0.0);
}

void TstDisplayRate::aBusyProbeDoesNotLowerTheRate()
{
    DisplayRate rate;
    rate.note(59.8);
    rate.note(41);
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::aSlowerDisplayIsFollowedOnceTheOldProbesAreGone()
{
    DisplayRate rate;
    rate.note(144);
    for (int i = 0; i < DisplayRate::PROBES_KEPT; i++) {
        QCOMPARE(rate.hz(), 144.0);
        rate.note(60);
    }
    QCOMPARE(rate.hz(), 60.0);
}

void TstDisplayRate::probesThatAreNotPositiveAreIgnored()
{
    DisplayRate rate;
    rate.note(0);
    rate.note(-5);
    QCOMPARE(rate.hz(), 0.0);
}

QTEST_APPLESS_MAIN(TstDisplayRate)
#include "tst_display_rate.moc"
