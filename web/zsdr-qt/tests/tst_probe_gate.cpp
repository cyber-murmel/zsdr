// SPDX-License-Identifier: GPL-3.0-or-later
#include "probe_gate.h"

#include <QtTest>

class TstProbeGate : public QObject
{
    Q_OBJECT

private slots:
    void nothingWaitsBeforeAProbe();
    void theWindowOpenAtArrivalIsIgnored();
    void fewerThanTheMinimumFramesKeepTheProbePending();
    void aNewerProbeReplacesAnOlderOne();
    void clearDropsTheProbe();
    void aProbeIsJudgedOnce();
};

void TstProbeGate::nothingWaitsBeforeAProbe()
{
    ProbeGate gate;
    QCOMPARE(gate.noteWindow(60), 0.0);
    QCOMPARE(gate.noteWindow(60), 0.0);
}

void TstProbeGate::theWindowOpenAtArrivalIsIgnored()
{
    ProbeGate gate;
    gate.noteProbe(60);
    QCOMPARE(gate.noteWindow(60), 0.0);
    QCOMPARE(gate.noteWindow(60), 60.0);
}

void TstProbeGate::fewerThanTheMinimumFramesKeepTheProbePending()
{
    ProbeGate gate;
    gate.noteProbe(30);
    gate.noteWindow(60);
    QCOMPARE(gate.noteWindow(ProbeGate::MIN_FRAMES - 1), 0.0);
    QCOMPARE(gate.noteWindow(0), 0.0);
    QCOMPARE(gate.noteWindow(ProbeGate::MIN_FRAMES), 30.0);
}

void TstProbeGate::aNewerProbeReplacesAnOlderOne()
{
    ProbeGate gate;
    gate.noteProbe(30);
    gate.noteWindow(60);
    gate.noteProbe(60);
    QCOMPARE(gate.noteWindow(60), 0.0);   // the window after the older probe is the open one of the newer
    QCOMPARE(gate.noteWindow(60), 60.0);
}

void TstProbeGate::clearDropsTheProbe()
{
    ProbeGate gate;
    gate.noteProbe(60);
    gate.noteWindow(60);
    gate.clear();
    QCOMPARE(gate.noteWindow(60), 0.0);
    QCOMPARE(gate.noteWindow(60), 0.0);
}

void TstProbeGate::aProbeIsJudgedOnce()
{
    ProbeGate gate;
    gate.noteProbe(60);
    gate.noteWindow(60);
    QCOMPARE(gate.noteWindow(60), 60.0);
    QCOMPARE(gate.noteWindow(60), 0.0);
}

QTEST_APPLESS_MAIN(TstProbeGate)
#include "tst_probe_gate.moc"
