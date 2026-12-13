// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_warning.h"

#include <QtTest>

class TstPerfWarning : public QObject
{
    Q_OBJECT

private slots:
    void keepsQuietWhileTheRateIsReached();
    void warnsWithTheAchievedRowRate();
    void warnsWithTheFrameRateWhenRowsArriveButFramesAreSlow();
    void needsAFullWindowBeforeItJudges();
    void hysteresisKeepsTheWarningUntilTheRateIsNearlyBack();
    void pausedOrStoppedNeverWarnsAndClearsTheWarning();
    void aChangeOfSettingsStartsAgain();
};

namespace {

const PerfWarning::Settings RUNNING{8192, 60, true};

void feed(PerfWarning &perf, const PerfWarning::Settings &settings, int periods, int rows, double frame_ms)
{
    for (int i = 0; i < periods; i++)
        perf.note(settings, 1.0, rows, frame_ms);
}

}   // namespace

void TstPerfWarning::keepsQuietWhileTheRateIsReached()
{
    PerfWarning perf;
    feed(perf, RUNNING, 6, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
}

void TstPerfWarning::warnsWithTheAchievedRowRate()
{
    PerfWarning perf;
    feed(perf, RUNNING, 3, 41, 16.7);
    QCOMPARE(perf.text(), QString("60 rows/s set, 41 drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::warnsWithTheFrameRateWhenRowsArriveButFramesAreSlow()
{
    PerfWarning perf;
    feed(perf, RUNNING, 3, 60, 25.0);
    QCOMPARE(perf.text(), QString("60 rows/s set, 40 frames/s drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::needsAFullWindowBeforeItJudges()
{
    PerfWarning perf;
    feed(perf, RUNNING, PerfWarning::WINDOW_PERIODS - 1, 10, 40);
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 1, 10, 40);
    QVERIFY(!perf.text().isEmpty());
}

void TstPerfWarning::hysteresisKeepsTheWarningUntilTheRateIsNearlyBack()
{
    PerfWarning perf;
    feed(perf, RUNNING, 3, 40, 16.7);
    QVERIFY(!perf.text().isEmpty());
    feed(perf, RUNNING, 3, 54, 16.7);   // 0.90: above the warn ratio, below the clear ratio
    QVERIFY(!perf.text().isEmpty());
    feed(perf, RUNNING, 3, 58, 16.7);   // 0.97
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 3, 54, 16.7);   // 0.90 again: it does not come back on
    QVERIFY(perf.text().isEmpty());
}

void TstPerfWarning::pausedOrStoppedNeverWarnsAndClearsTheWarning()
{
    PerfWarning perf;
    feed(perf, RUNNING, 3, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());
    PerfWarning::Settings paused = RUNNING;
    paused.active = false;
    feed(perf, paused, 5, 0, 16.7);
    QVERIFY(perf.text().isEmpty());
}

void TstPerfWarning::aChangeOfSettingsStartsAgain()
{
    PerfWarning perf;
    feed(perf, RUNNING, 3, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());
    const PerfWarning::Settings lowered{1024, 60, true};
    feed(perf, lowered, 2, 10, 16.7);
    QVERIFY(perf.text().isEmpty());
    feed(perf, lowered, 1, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());   // judged afresh after a full window
}

QTEST_APPLESS_MAIN(TstPerfWarning)
#include "tst_perf_warning.moc"
