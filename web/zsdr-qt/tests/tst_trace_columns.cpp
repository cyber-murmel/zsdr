// SPDX-License-Identifier: GPL-3.0-or-later
#include "trace_columns.h"

#include <QtTest>

class TstTraceColumns : public QObject
{
    Q_OBJECT

private slots:
    void aOneBinSpikeSurvivesAtTheLargestFftSize();
    void aOneBinSpikeSurvivesInAZoomedRange();
    void eachColumnHasItsSmallestAndLargestBinInBinOrder();
    void theColumnsCoverTheRangeAndReachBothEdges();
    void aFallingRunGivesTheLargestFirst();
};

namespace {

constexpr float FLOOR_DB = -90;

std::vector<float> floorWithSpike(int bins, int spike_bin, float spike_db)
{
    std::vector<float> db(bins, FLOOR_DB);
    db[spike_bin] = spike_db;
    return db;
}

float largest(const std::vector<TracePoint> &points)
{
    float top = -1e9f;
    for (const TracePoint &point : points)
        top = std::max(top, point.db);
    return top;
}

}   // namespace

void TstTraceColumns::aOneBinSpikeSurvivesAtTheLargestFftSize()
{
    const std::vector<float> db = floorWithSpike(8192, 4097, -20);
    const std::vector<TracePoint> points = splitIntoColumns(db, 0, 8192, 400);
    QCOMPARE(points.size(), size_t(800));
    QCOMPARE(largest(points), -20.0f);
}

void TstTraceColumns::aOneBinSpikeSurvivesInAZoomedRange()
{
    const std::vector<float> db = floorWithSpike(8192, 1234, -35);
    const std::vector<TracePoint> points = splitIntoColumns(db, 1000, 1700, 120);   // zoomed: 700 bins, 120 columns
    QCOMPARE(largest(points), -35.0f);
    bool at_spike = false;
    for (const TracePoint &point : points)
        at_spike = at_spike || (point.db == -35.0f && qAbs(point.bin_position - 1234) < 700.0 / 120);
    QVERIFY(at_spike);
}

void TstTraceColumns::eachColumnHasItsSmallestAndLargestBinInBinOrder()
{
    // Two columns of four bins: rising 1 2 3 4 then a dip and a peak 9 0 5 7.
    const std::vector<float> db{1, 2, 3, 4, 9, 0, 5, 7};
    const std::vector<TracePoint> points = splitIntoColumns(db, 0, 8, 2);
    QCOMPARE(points.size(), size_t(4));
    QCOMPARE(points[0].db, 1.0f);   // the smallest bin comes first: it is the smaller bin number
    QCOMPARE(points[1].db, 4.0f);
    QCOMPARE(points[2].db, 9.0f);   // the largest, bin 4, is before the smallest, bin 5
    QCOMPARE(points[3].db, 0.0f);
}

void TstTraceColumns::theColumnsCoverTheRangeAndReachBothEdges()
{
    const std::vector<float> db(1000, FLOOR_DB);
    const std::vector<TracePoint> points = splitIntoColumns(db, 100, 900, 10);
    QCOMPARE(points.front().bin_position, 100.0);
    QCOMPARE(points.back().bin_position, 900.0);
    for (size_t i = 2; i < points.size(); i += 2)
        QVERIFY(points[i].bin_position > points[i - 2].bin_position);
    QCOMPARE(points[2].bin_position, 180 + 40.0);   // the middle of the second run of 80 bins
}

void TstTraceColumns::aFallingRunGivesTheLargestFirst()
{
    const std::vector<float> db{8, 6, 4, 2};
    const std::vector<TracePoint> points = splitIntoColumns(db, 0, 4, 1);
    QCOMPARE(points[0].db, 8.0f);
    QCOMPARE(points[1].db, 2.0f);
}

QTEST_APPLESS_MAIN(TstTraceColumns)
#include "tst_trace_columns.moc"
