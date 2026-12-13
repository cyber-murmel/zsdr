// SPDX-License-Identifier: GPL-3.0-or-later
#include "hash_state.h"

#include <QtTest>

class TstHashState : public QObject
{
    Q_OBJECT

private slots:
    void emptyHashGivesTheDefaults();
    void formatOfTheDefaultsIsTheHashOfControlsJs();
    void aFullHashRoundTrips();
    void leadingHashSignIsOptional();
    void partialHashKeepsTheOtherDefaults();
    void badValuesFallBackOneByOne();
    void fftSizeMustBeOneOfTheList();
    void rowsPerSecondMustBeAnIntegerFromOneTo240();
    void dbRangeNeedsLowBelowHigh();
    void unknownColormapAndGarbageAreIgnored();
    void numbersAreWrittenWithoutExponent();
    void limitsMatchTheValidTableOfControlsJs();
    void everyFftSizeCombinesWithEveryRowsPerSecond();
};

void TstHashState::emptyHashGivesTheDefaults()
{
    for (const QString &hash : {QString(), QString("#"), QString("#&&=&")}) {
        const HashSettings settings = HashSettings::parse(hash);
        QCOMPARE(settings.freq_mhz, 2437.0);
        QCOMPARE(settings.rate_sps, 0);
        QCOMPARE(settings.gain, QString("auto"));
        QCOMPARE(settings.fft_size, 1024);
        QCOMPARE(settings.window, 1);
        QCOMPARE(settings.reduction, QString("max"));
        QCOMPARE(settings.rows_per_s, 60);
        QCOMPARE(settings.db_min, -110.0);
        QCOMPARE(settings.db_max, -10.0);
        QCOMPARE(settings.colormap, QString("turbo"));
        QVERIFY(settings.wifi && settings.ble && settings.zigbee && settings.running);
    }
}

void TstHashState::formatOfTheDefaultsIsTheHashOfControlsJs()
{
    // what URLSearchParams(DEFAULTS).toString() gives of the URL parameters
    QCOMPARE(HashSettings().format(),
             QString("freq=2437&rate=&gain=auto&fft=1024&window=1&reduction=max&rps=60&dbmin=-110&dbmax=-10"
                     "&colormap=turbo&wifi=1&ble=1&zigbee=1&running=1"));
}

void TstHashState::aFullHashRoundTrips()
{
    const QString hash = "freq=2450.5&rate=2500000&gain=30&fft=4096&window=3&reduction=mean&rps=120&dbmin=-90"
                         "&dbmax=-20&colormap=gray&wifi=0&ble=1&zigbee=0&running=0";
    const HashSettings settings = HashSettings::parse("#" + hash);
    QCOMPARE(settings.freq_mhz, 2450.5);
    QCOMPARE(settings.rate_sps, 2500000);
    QCOMPARE(settings.gain, QString("30"));
    QCOMPARE(settings.fft_size, 4096);
    QCOMPARE(settings.window, 3);
    QCOMPARE(settings.reduction, QString("mean"));
    QCOMPARE(settings.rows_per_s, 120);
    QCOMPARE(settings.db_min, -90.0);
    QCOMPARE(settings.db_max, -20.0);
    QCOMPARE(settings.colormap, QString("gray"));
    QVERIFY(!settings.wifi && settings.ble && !settings.zigbee && !settings.running);
    QCOMPARE(settings.format(), hash);
}

void TstHashState::leadingHashSignIsOptional()
{
    QCOMPARE(HashSettings::parse("fft=2048").fft_size, 2048);
    QCOMPARE(HashSettings::parse("#fft=2048").fft_size, 2048);
}

void TstHashState::partialHashKeepsTheOtherDefaults()
{
    const HashSettings settings = HashSettings::parse("#window=2&ble=0");
    QCOMPARE(settings.window, 2);
    QVERIFY(!settings.ble);
    QCOMPARE(settings.fft_size, 1024);
    QCOMPARE(settings.freq_mhz, 2437.0);
    QVERIFY(settings.wifi);
}

void TstHashState::badValuesFallBackOneByOne()
{
    const HashSettings settings = HashSettings::parse(
        "#freq=abc&rate=-5&gain=loud&fft=1000&window=4&reduction=median&rps=0&wifi=2&ble=yes&running=&fft");
    const HashSettings defaults;
    QCOMPARE(settings.freq_mhz, defaults.freq_mhz);
    QCOMPARE(settings.rate_sps, 0);
    QCOMPARE(settings.gain, defaults.gain);
    QCOMPARE(settings.fft_size, defaults.fft_size);
    QCOMPARE(settings.window, defaults.window);
    QCOMPARE(settings.reduction, defaults.reduction);
    QCOMPARE(settings.rows_per_s, defaults.rows_per_s);
    QVERIFY(settings.wifi && settings.ble && settings.running);
    // a good value next to bad ones stays
    QCOMPARE(HashSettings::parse("#freq=2412&fft=oops").freq_mhz, 2412.0);
    QCOMPARE(HashSettings::parse("#freq=inf").freq_mhz, defaults.freq_mhz);
    QCOMPARE(HashSettings::parse("#freq=").freq_mhz, defaults.freq_mhz);
}

void TstHashState::fftSizeMustBeOneOfTheList()
{
    for (int size : {256, 512, 1024, 2048, 4096, 8192})
        QCOMPARE(HashSettings::parse(QString("#fft=%1").arg(size)).fft_size, size);
    for (const QString &bad : {"128", "3000", "16384", "0", "-1", "1024.5"})
        QCOMPARE(HashSettings::parse("#fft=" + bad).fft_size, 1024);
}

void TstHashState::rowsPerSecondMustBeAnIntegerFromOneTo240()
{
    QCOMPARE(HashSettings::parse("#rps=1").rows_per_s, 1);
    QCOMPARE(HashSettings::parse("#rps=240").rows_per_s, 240);
    QCOMPARE(HashSettings::parse("#rps=60.0").rows_per_s, 60);
    for (const QString &bad : {"0", "241", "-3", "12.5", "x"})
        QCOMPARE(HashSettings::parse("#rps=" + bad).rows_per_s, 60);
}

void TstHashState::dbRangeNeedsLowBelowHigh()
{
    HashSettings settings = HashSettings::parse("#dbmin=-50&dbmax=-60");
    QCOMPARE(settings.db_min, -110.0);
    QCOMPARE(settings.db_max, -10.0);
    settings = HashSettings::parse("#dbmin=-40&dbmax=-40");
    QCOMPARE(settings.db_min, -110.0);
    // one valid and one bad value: the bad one is the default, and the pair is checked again
    settings = HashSettings::parse("#dbmin=0&dbmax=zz");
    QCOMPARE(settings.db_min, -110.0);
    QCOMPARE(settings.db_max, -10.0);
    settings = HashSettings::parse("#dbmin=-80&dbmax=-30");
    QCOMPARE(settings.db_min, -80.0);
    QCOMPARE(settings.db_max, -30.0);
}

void TstHashState::unknownColormapAndGarbageAreIgnored()
{
    QCOMPARE(HashSettings::parse("#colormap=rainbow").colormap, QString("turbo"));
    QCOMPARE(HashSettings::parse("#colormap=gray").colormap, QString("gray"));
    QCOMPARE(HashSettings::parse("%%%&=&==&colormap").colormap, QString("turbo"));
}

void TstHashState::numbersAreWrittenWithoutExponent()
{
    HashSettings settings;
    settings.freq_mhz = 1e6;
    settings.db_min = -0.5;
    QVERIFY(settings.format().startsWith("freq=1000000&"));
    QVERIFY(settings.format().contains("dbmin=-0.5&"));
    settings.rate_sps = 1250000;
    QVERIFY(settings.format().contains("rate=1250000&"));
}

void TstHashState::limitsMatchTheValidTableOfControlsJs()
{
    QVERIFY(DisplayLimits::isFftSize(8192) && !DisplayLimits::isFftSize(8193));
    QVERIFY(DisplayLimits::isWindow(0) && DisplayLimits::isWindow(3) && !DisplayLimits::isWindow(4));
    QVERIFY(!DisplayLimits::isWindow(-1));
    QVERIFY(DisplayLimits::isRowsPerS(1) && DisplayLimits::isRowsPerS(240) && !DisplayLimits::isRowsPerS(241));
    QVERIFY(DisplayLimits::isReduction("max") && DisplayLimits::isReduction("mean") && !DisplayLimits::isReduction(""));
}

void TstHashState::everyFftSizeCombinesWithEveryRowsPerSecond()
{
    for (int fft : {256, 512, 1024, 2048, 4096, 8192}) {
        for (int rows = 1; rows <= DisplayLimits::MAX_ROWS_PER_S; rows++) {
            HashSettings settings;
            settings.fft_size = fft;
            settings.rows_per_s = rows;
            const HashSettings back = HashSettings::parse(settings.format());
            QCOMPARE(back.fft_size, fft);
            QCOMPARE(back.rows_per_s, rows);
        }
    }
}

QTEST_APPLESS_MAIN(TstHashState)
#include "tst_hash_state.moc"
