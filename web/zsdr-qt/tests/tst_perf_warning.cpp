// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_warning.h"

#include <QtTest>

class TstPerfWarning : public QObject
{
    Q_OBJECT

private slots:
    void keepsQuietWhileTheRateIsReached();
    void warnsWithTheDrawnRowRateAndNamesTheLimit();
    void warnsWithTheFrameRateWhenRowsArriveButFramesAreSlow();
    void namesTheBoardWhenTheRowsDoNotArrive();
    void judgesAfterAWindowOfSecondsWhateverThePeriodLength();
    void theFirstPeriodAfterAStartIsDropped();
    void waitsForTheFirstRowsOfTheNewState();
    void aLongFirstPeriodNeitherEndsNorCountsIntoTheWait();
    void rowsOfTheOldStateInThePeriodOfAChangeDoNotEndTheWait();
    void aBoardThatSendsNothingIsJudgedAfterTheWait();
    void namesTheStageThatLosesMoreWhenBothFallShort();
    void hysteresisKeepsTheWarningUntilTheRateIsNearlyBack();
    void pausedOrStoppedNeverWarnsAndClearsTheWarning();
    void aChangeOfSettingsStartsAgainAndDropsTheStraddlingPeriod();
    void aSlowerRowRateIsJudgedAgainstItself();
    void theDisplayRateLimitsTheWantedFrames();
    void noDisplayRateYetStillJudgesTheRowsAndAssumes60();
    void aPeriodWithoutFramesCountsAsNone();
    void resetClearsTheWarningAndDropsTheNextPeriod();
};

namespace {

const PerfWarning::Settings RUNNING{8192, 60, true, 60};

// The periods of 1 s at the wanted rate, except for the arguments. The first one after a start is dropped.
void feed(PerfWarning &perf, const PerfWarning::Settings &settings, int periods, double drawn, double frame_ms,
          double received = -1, double period_s = 1.0)
{
    for (int i = 0; i < periods; i++)
        perf.note(settings, {period_s, received < 0 ? double(settings.rows_per_s) * period_s : received, drawn,
                             frame_ms});
}

// Past the dropped period of the start, the dropped period of the first rows and the window.
void settle(PerfWarning &perf, const PerfWarning::Settings &settings, double drawn, double frame_ms,
            double received = -1)
{
    feed(perf, settings, 2 + int(PerfWarning::WINDOW_S), drawn, frame_ms, received);
}

// Periods that must not raise a warning, checked after every one of them: a warning that comes and goes between two
// checks of the end state is no better.
void feedQuiet(PerfWarning &perf, const PerfWarning::Settings &settings, int periods, double drawn, double frame_ms,
               double received = -1, double period_s = 1.0)
{
    for (int i = 0; i < periods; i++) {
        feed(perf, settings, 1, drawn, frame_ms, received, period_s);
        QVERIFY2(perf.text().isEmpty(), qPrintable(perf.text()));
    }
}

}   // namespace

void TstPerfWarning::keepsQuietWhileTheRateIsReached()
{
    PerfWarning perf;
    settle(perf, RUNNING, 60, 16.7);
    feed(perf, RUNNING, 6, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
}

void TstPerfWarning::warnsWithTheDrawnRowRateAndNamesTheLimit()
{
    PerfWarning perf;
    settle(perf, RUNNING, 41, 16.7);
    QCOMPARE(perf.text(), QString("60 rows/s set, 41 of 60 rows/s drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::warnsWithTheFrameRateWhenRowsArriveButFramesAreSlow()
{
    PerfWarning perf;
    settle(perf, RUNNING, 60, 25.0);
    QCOMPARE(perf.text(), QString("60 rows/s set, 40 of 60 frames/s drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::namesTheBoardWhenTheRowsDoNotArrive()
{
    PerfWarning perf;
    settle(perf, RUNNING, 30, 16.7, 30);   // nothing more was there to draw
    QCOMPARE(perf.text(), QString("60 rows/s set, 30 of 60 rows/s received: the board, link or DSP is the limit"));
}

void TstPerfWarning::judgesAfterAWindowOfSecondsWhateverThePeriodLength()
{
    PerfWarning perf;
    feed(perf, RUNNING, 2, 5, 16.7, 5, 0.5);   // dropped: the start, the first rows
    feed(perf, RUNNING, 5, 5, 16.7, 5, 0.5);   // 2.5 s: not yet
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 1, 5, 16.7, 5, 0.5);   // 3 s of 10 rows/s
    QVERIFY(!perf.text().isEmpty());
}

void TstPerfWarning::theFirstPeriodAfterAStartIsDropped()
{
    PerfWarning perf;
    feed(perf, RUNNING, 1, 0, 0, 0, 30.0);   // the wasm load and the connect: nothing drawn
    feed(perf, RUNNING, 3, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
}

// A real board answers a change or a reconnect after 0.5 s and more: the periods before its first rows are no
// judgement, however long they are.
void TstPerfWarning::waitsForTheFirstRowsOfTheNewState()
{
    PerfWarning perf;
    feedQuiet(perf, RUNNING, 4, 0, 16.7, 0);   // the start, then nothing arrives yet
    feedQuiet(perf, RUNNING, 1, 60, 16.7, 20, 0.5);   // the first rows of a partial period: dropped
    feedQuiet(perf, RUNNING, 3, 60, 16.7);
    const PerfWarning::Settings lowered{1024, 60, true, 60};
    feedQuiet(perf, lowered, 1, 0, 16.7, 0);   // a change: the wait starts again
    feedQuiet(perf, lowered, 2, 0, 16.7, 0);
    feedQuiet(perf, lowered, 5, 60, 16.7);
}

void TstPerfWarning::aLongFirstPeriodNeitherEndsNorCountsIntoTheWait()
{
    PerfWarning perf;
    feedQuiet(perf, RUNNING, 1, 0, 0, 0, 30.0);   // the wasm load: 30 s without rows
    feedQuiet(perf, RUNNING, 2, 0, 16.7, 0);   // the board is still silent: the wait has only begun
    feedQuiet(perf, RUNNING, 6, 60, 16.7);
}

void TstPerfWarning::rowsOfTheOldStateInThePeriodOfAChangeDoNotEndTheWait()
{
    PerfWarning perf;
    feedQuiet(perf, RUNNING, 5, 60, 16.7);
    const PerfWarning::Settings lowered{1024, 60, true, 60};
    feedQuiet(perf, lowered, 1, 0, 16.7);   // the old rows still arriving in the period of the change
    feedQuiet(perf, lowered, 2, 0, 16.7, 0);   // the new state is not there yet
    feedQuiet(perf, lowered, 5, 60, 16.7);
}

void TstPerfWarning::aBoardThatSendsNothingIsJudgedAfterTheWait()
{
    PerfWarning perf;
    feedQuiet(perf, RUNNING, 1 + int(PerfWarning::MAX_WAIT_FOR_ROWS_S), 0, 16.7, 0);
    feed(perf, RUNNING, int(PerfWarning::WINDOW_S), 0, 16.7, 0);
    QCOMPARE(perf.text(), QString("60 rows/s set, 0 of 60 rows/s received: the board, link or DSP is the limit"));
}

void TstPerfWarning::namesTheStageThatLosesMoreWhenBothFallShort()
{
    PerfWarning perf;
    settle(perf, RUNNING, 30, 16.7, 52);   // 52 of 60 arrive, 30 of those 52 are drawn
    QCOMPARE(perf.text(), QString("60 rows/s set, 30 of 60 rows/s drawn: lower FFT size or Rows/s"));
    PerfWarning board;
    settle(board, RUNNING, 30, 16.7, 36);   // 36 of 60 arrive, 30 of those 36 are drawn
    QCOMPARE(board.text(), QString("60 rows/s set, 36 of 60 rows/s received: the board, link or DSP is the limit"));
}

void TstPerfWarning::hysteresisKeepsTheWarningUntilTheRateIsNearlyBack()
{
    PerfWarning perf;
    settle(perf, RUNNING, 40, 16.7);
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
    settle(perf, RUNNING, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());
    PerfWarning::Settings paused = RUNNING;
    paused.active = false;
    feed(perf, paused, 5, 0, 16.7);
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 1, 0, 0);   // the first period of the resume is dropped, with its gap
    feed(perf, RUNNING, 2, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 3, 10, 16.7);   // judging is back: a shortfall of a full window warns
    QVERIFY(!perf.text().isEmpty());
}

void TstPerfWarning::aChangeOfSettingsStartsAgainAndDropsTheStraddlingPeriod()
{
    PerfWarning perf;
    settle(perf, RUNNING, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());
    const PerfWarning::Settings lowered{1024, 60, true, 60};
    feed(perf, lowered, 1, 0, 16.7);   // old rows thrown away undrawn: dropped
    feed(perf, lowered, 3, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
    feed(perf, lowered, 3, 10, 16.7);   // judged afresh after a full window
    QVERIFY(!perf.text().isEmpty());
}

void TstPerfWarning::aSlowerRowRateIsJudgedAgainstItself()
{
    PerfWarning perf;
    const PerfWarning::Settings thirty{8192, 30, true, 60};
    settle(perf, thirty, 30, 33.3);   // 30 frames a second are what 30 rows/s want
    QVERIFY(perf.text().isEmpty());
    settle(perf, {8192, 24, true, 60}, 12, 33.3, 24);
    QCOMPARE(perf.text(), QString("24 rows/s set, 12 of 24 rows/s drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::theDisplayRateLimitsTheWantedFrames()
{
    PerfWarning perf;
    const PerfWarning::Settings fifty{8192, 240, true, 50};
    settle(perf, fifty, 240, 20.0);   // 50 frames/s of a 50 Hz display are all there is
    QVERIFY(perf.text().isEmpty());
    PerfWarning fast;
    const PerfWarning::Settings hz144{8192, 240, true, 144};
    settle(fast, hz144, 240, 16.7);   // 60 frames/s of a 144 Hz display are short
    QCOMPARE(fast.text(), QString("240 rows/s set, 60 of 144 frames/s drawn: lower FFT size or Rows/s"));
}

void TstPerfWarning::noDisplayRateYetStillJudgesTheRowsAndAssumes60()
{
    PerfWarning::Settings unknown = RUNNING;
    unknown.display_hz = 0;
    PerfWarning overloaded;
    settle(overloaded, unknown, 20, 50);   // a page that stays busy never gets a rate: 20 of 60 rows/s drawn
    QVERIFY(!overloaded.text().isEmpty());
    PerfWarning fine;
    feedQuiet(fine, unknown, 6, 60, 1000.0 / 60);
    PerfWarning slow_frames;
    settle(slow_frames, unknown, 60, 50);   // 20 frames/s of the assumed 60
    QVERIFY(slow_frames.text().contains("frames/s"));
}

void TstPerfWarning::aPeriodWithoutFramesCountsAsNone()
{
    PerfWarning perf;
    settle(perf, RUNNING, 60, 0);
    QVERIFY(!perf.text().isEmpty());
}

void TstPerfWarning::resetClearsTheWarningAndDropsTheNextPeriod()
{
    PerfWarning perf;
    settle(perf, RUNNING, 10, 16.7);
    QVERIFY(!perf.text().isEmpty());
    perf.reset();
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 1, 0, 0);
    feed(perf, RUNNING, 2, 60, 16.7);
    QVERIFY(perf.text().isEmpty());
    feed(perf, RUNNING, 3, 10, 16.7);   // judging is back: a shortfall of a full window warns
    QVERIFY(!perf.text().isEmpty());
}

QTEST_APPLESS_MAIN(TstPerfWarning)
#include "tst_perf_warning.moc"
