// SPDX-License-Identifier: GPL-3.0-or-later
#include "number_step.h"

#include <QtTest>

#include <limits>

using namespace NumberStep;

namespace {

QString shortestText(double value)
{
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

}   // namespace

class TstNumberStep : public QObject
{
    Q_OBJECT

private slots:
    void aValueOnTheGridMovesByOneStep();
    void aValueBetweenGridPointsMovesToTheNextOne();
    void theTypedFrequencyDoesNotDrift();
    void everyStepNearTheTopOfTheRangeMoves();
    void theResultStaysWithinTheLimits();
    void aValueThatIsNoNumberStepsFromZero();
};

void TstNumberStep::aValueOnTheGridMovesByOneStep()
{
    QCOMPARE(stepped(-110, 1, DB_STEP_DB, -1000, 1000), -105.0);
    QCOMPARE(stepped(-110, -1, DB_STEP_DB, -1000, 1000), -115.0);
}

void TstNumberStep::aValueBetweenGridPointsMovesToTheNextOne()
{
    QCOMPARE(stepped(-107, 1, DB_STEP_DB, -1000, 1000), -105.0);
    QCOMPARE(stepped(-107, -1, DB_STEP_DB, -1000, 1000), -110.0);
}

void TstNumberStep::theTypedFrequencyDoesNotDrift()
{
    QCOMPARE(stepped(2437.001, 1, FREQ_STEP_MHZ, 70, 6000), 2437.002);
    QCOMPARE(shortestText(stepped(2437.001, 1, FREQ_STEP_MHZ, 70, 6000)), QString("2437.002"));   // as in the hash
    QCOMPARE(stepped(2437, -1, FREQ_STEP_MHZ, 70, 6000), 2436.999);
}

void TstNumberStep::everyStepNearTheTopOfTheRangeMoves()
{
    double value = 5999.99;
    for (int i = 1; i <= 8; i++) {   // up to 5999.998 and back down: no step stalls on a grid error
        value = stepped(value, 1, FREQ_STEP_MHZ, 70, 6000);
        QCOMPARE(shortestText(value), QString::number(5999.99 + i * 0.001, 'f', 3));
    }
    for (int i = 1; i <= 8; i++)
        value = stepped(value, -1, FREQ_STEP_MHZ, 70, 6000);
    QCOMPARE(shortestText(value), QString("5999.99"));
}

void TstNumberStep::theResultStaysWithinTheLimits()
{
    QCOMPARE(stepped(2899.9999, 1, FREQ_STEP_MHZ, 70, 2900), 2900.0);
    QCOMPARE(stepped(70, -1, FREQ_STEP_MHZ, 70, 2900), 70.0);
    QCOMPARE(stepped(5000, -1, FREQ_STEP_MHZ, 70, 2900), 2900.0);   // a value beyond the range comes back into it
}

void TstNumberStep::aValueThatIsNoNumberStepsFromZero()
{
    QCOMPARE(stepped(std::numeric_limits<double>::quiet_NaN(), 1, DB_STEP_DB, -1000, 1000), 5.0);
    QCOMPARE(stepped(std::numeric_limits<double>::infinity(), -1, DB_STEP_DB, -1000, 1000), -5.0);
}

QTEST_APPLESS_MAIN(TstNumberStep)
#include "tst_number_step.moc"
