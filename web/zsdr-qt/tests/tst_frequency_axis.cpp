// SPDX-License-Identifier: GPL-3.0-or-later
#include "frequency_axis.h"
#include "status_fields.h"

#include <QtTest>

#include <cmath>
#include <limits>

class TstFrequencyAxis : public QObject
{
    Q_OBJECT

private slots:
    void tickStepIsOneTwoOrFiveTimesAPowerOfTen();
    void binCentresAreOffsetFromTheTunedFrequency();
    void binAtFractionClamps();
    void ticksOfTheDefaultViewHaveTheLabelsOfAxisJs();
    void tickLabelsGainDecimalsWithTheZoom();
    void dbTicksStepTenAndFollowTheRange();
    void gridFollowsTheTicks();
    void spectrumReadoutShowsFrequencyCursorDbAndTrace();
    void spectrumReadoutWithoutTraceHasNoTracePart();
    void waterfallReadoutShowsTheAgeOfTheRow();
    void viewMapsPlotFractionsToDataFractions();
    void aViewOfNaNOrInfinityIsRefused();
    void theViewCannotBeSetAroundTheClamp();
    void zoomAtKeepsTheFrequencyUnderTheCursorAndChangesTheTicks();
    void dragViewMovesTheTicksAndTheLimitsHold();
    void setViewClampsAndIgnoresNonNumbers();
    void changeIsEmittedWhenTheSignalChanges();
    void bogusBinCountsAreIgnored();
};

void TstFrequencyAxis::tickStepIsOneTwoOrFiveTimesAPowerOfTen()
{
    QCOMPARE(FrequencyAxis::pickTickStepHz(1.25e6), 2e5);   // raw 156 kHz: the next of 1, 2, 5, 10 times 100 kHz
    QCOMPARE(FrequencyAxis::pickTickStepHz(80e6), 1e7);
    QCOMPARE(FrequencyAxis::pickTickStepHz(100e6), 2e7);   // raw 12.5 MHz
    QCOMPARE(FrequencyAxis::pickTickStepHz(40e6), 5e6);    // raw 5 MHz is exact
}

void TstFrequencyAxis::binCentresAreOffsetFromTheTunedFrequency()
{
    // bins.js: the centre of bin s is (s - n / 2) * rate / n from the tuned frequency
    const double hz_of_bin0 = FrequencyAxis::hzAtFraction(2437e6, 1e6, 1024, 0.5 / 1024);
    QCOMPARE(hz_of_bin0, 2437e6 - 512 * 1e6 / 1024);
    const double hz_of_middle = FrequencyAxis::hzAtFraction(2437e6, 1e6, 1024, 512.5 / 1024);
    QCOMPARE(hz_of_middle, 2437e6);
}

void TstFrequencyAxis::binAtFractionClamps()
{
    QCOMPARE(FrequencyAxis::binAtFraction(-0.5, 1024), 0);
    QCOMPARE(FrequencyAxis::binAtFraction(0.5, 1024), 512);
    QCOMPARE(FrequencyAxis::binAtFraction(1.0, 1024), 1023);
    QCOMPARE(FrequencyAxis::binAtFraction(7, 1024), 1023);
}

void TstFrequencyAxis::ticksOfTheDefaultViewHaveTheLabelsOfAxisJs()
{
    FrequencyAxis axis;
    axis.setSignal(2437e6, 1.25e6);   // 1024 bins: the span is [2436.3745, 2437.6245] MHz
    QCOMPARE(StatusFields::texts(axis.xTicks()),
             (QStringList{"2436.4", "2436.6", "2436.8", "2437.0", "2437.2", "2437.4", "2437.6"}));
    QCOMPARE(axis.xTicks().first().toMap().value("fraction").toDouble() > 0, true);
    QVERIFY(axis.xTicks().last().toMap().value("fraction").toDouble() <= 1);
}

void TstFrequencyAxis::tickLabelsGainDecimalsWithTheZoom()
{
    FrequencyAxis axis;
    axis.setSignal(2437e6, 20e6);
    QCOMPARE(StatusFields::texts(axis.xTicks()).first(), QString("2430"));   // 5 MHz steps need no decimals
    axis.setSignal(2437e6, 1e5);
    QCOMPARE(StatusFields::texts(axis.xTicks()).first().section('.', 1).size(), 2);   // 20 kHz steps
}

void TstFrequencyAxis::dbTicksStepTenAndFollowTheRange()
{
    FrequencyAxis axis;
    axis.setProperty("dbMin", -105);
    axis.setProperty("dbMax", -15);
    QCOMPARE(StatusFields::texts(axis.yTicks()),
             (QStringList{"-100", "-90", "-80", "-70", "-60", "-50", "-40", "-30", "-20"}));
    QCOMPARE(axis.yTicks().first().toMap().value("fraction").toDouble(), 5.0 / 90);
}

void TstFrequencyAxis::gridFollowsTheTicks()
{
    FrequencyAxis axis;
    QCOMPARE(axis.gridY().size(), axis.yTicks().size());
    QCOMPARE(axis.gridX().size(), axis.xTicks().size());
    QCOMPARE(axis.gridY().first(), axis.yTicks().first().toMap().value("fraction").toDouble());
}

void TstFrequencyAxis::spectrumReadoutShowsFrequencyCursorDbAndTrace()
{
    FrequencyAxis axis;
    axis.setSignal(2437e6, 1e6);   // 1024 bins
    // the middle bin centre, a quarter down the -110 to -10 dB plot (-35 dB)
    QCOMPARE(axis.spectrumReadout(512.5 / 1024, 0.25, -61.04),
             QString("2437.0000 MHz  -35.0 dB  trace -61.0 dB"));
}

void TstFrequencyAxis::spectrumReadoutWithoutTraceHasNoTracePart()
{
    FrequencyAxis axis;
    axis.setSignal(2437e6, 1e6);
    QCOMPARE(axis.spectrumReadout(512.5 / 1024, 0.0, std::nan("")), QString("2437.0000 MHz  -10.0 dB"));
}

void TstFrequencyAxis::waterfallReadoutShowsTheAgeOfTheRow()
{
    FrequencyAxis axis;
    axis.setSignal(2437e6, 1e6);
    QCOMPARE(axis.waterfallReadout(512.5 / 1024, 30, 1.0 / 60, -70.0), QString("2437.0000 MHz  -0.50 s  now -70.0 dB"));
}

void TstFrequencyAxis::viewMapsPlotFractionsToDataFractions()
{
    FrequencyAxis axis;
    axis.setView(0.25, 0.75);
    QCOMPARE(axis.dataFraction(0.5), 0.5);
    QCOMPARE(axis.dataFraction(0.0), 0.25);
    QCOMPARE(axis.dataFraction(1.0), 0.75);
    QCOMPARE(axis.hzAt(0.0), axis.lowHz());
}

void TstFrequencyAxis::aViewOfNaNOrInfinityIsRefused()
{
    FrequencyAxis axis;
    axis.setView(0.25, 0.75);
    axis.zoomAt(std::nan(""), true);
    axis.dragView(std::nan(""), 0.1);
    axis.dragView(0.25, std::numeric_limits<double>::infinity());
    QCOMPARE(axis.viewStart(), 0.25);
    QCOMPARE(axis.viewEnd(), 0.75);
}

void TstFrequencyAxis::theViewCannotBeSetAroundTheClamp()
{
    FrequencyAxis axis;
    QVERIFY(!axis.setProperty("viewStart", 0.4));   // read only: setView() keeps the span and the range
    QCOMPARE(axis.viewStart(), 0.0);
}

void TstFrequencyAxis::zoomAtKeepsTheFrequencyUnderTheCursorAndChangesTheTicks()
{
    FrequencyAxis axis;
    const double hz_before = axis.hzAt(0.25);
    const QVariantList ticks_before = axis.xTicks();
    QSignalSpy spy(&axis, &FrequencyAxis::changed);
    axis.zoomAt(0.25, true);
    QCOMPARE(spy.count(), 1);
    QVERIFY(qAbs(axis.hzAt(0.25) - hz_before) < 1e-3);
    QVERIFY(axis.property("viewEnd").toDouble() - axis.property("viewStart").toDouble() < 1);
    QVERIFY(axis.xTicks() != ticks_before);
    axis.zoomAt(2.0, false);   // a position outside the plot counts as its edge
    QVERIFY(axis.property("viewEnd").toDouble() <= 1);
}

void TstFrequencyAxis::dragViewMovesTheTicksAndTheLimitsHold()
{
    FrequencyAxis axis;
    axis.setView(0.25, 0.5);
    axis.dragView(0.25, -0.4);   // the pointer moved left: the view moves right by 0.4 of its span
    QVERIFY(qAbs(axis.property("viewStart").toDouble() - 0.35) < 1e-12);
    axis.dragView(0.25, -100);
    QCOMPARE(axis.property("viewEnd").toDouble(), 1.0);
}

void TstFrequencyAxis::setViewClampsAndIgnoresNonNumbers()
{
    FrequencyAxis axis;
    axis.setView(0, 0.001);
    QCOMPARE(axis.property("viewStart").toDouble(), 0.0);
    QCOMPARE(axis.property("viewEnd").toDouble(), 1.0 / 256);
    axis.setView(std::nan(""), 0.5);
    QCOMPARE(axis.property("viewEnd").toDouble(), 1.0 / 256);
}

void TstFrequencyAxis::changeIsEmittedWhenTheSignalChanges()
{
    FrequencyAxis axis;
    QSignalSpy spy(&axis, &FrequencyAxis::changed);
    axis.setSignal(2440e6, 1e6);
    axis.setBins(2048);
    axis.setBins(2048);
    QCOMPARE(spy.count(), 2);
}

void TstFrequencyAxis::bogusBinCountsAreIgnored()
{
    FrequencyAxis axis;
    axis.setBins(2048);
    QSignalSpy spy(&axis, &FrequencyAxis::changed);
    axis.setBins(0);
    axis.setBins(-4);
    QCOMPARE(spy.count(), 0);
    QCOMPARE(axis.property("bins").toInt(), 2048);
}

QTEST_APPLESS_MAIN(TstFrequencyAxis)
#include "tst_frequency_axis.moc"
