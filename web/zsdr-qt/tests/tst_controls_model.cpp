// SPDX-License-Identifier: GPL-3.0-or-later
#include "board_control.h"
#include "controls_model.h"

#include <QSignalSpy>
#include <QtTest>

class TstControlsModel : public QObject
{
    Q_OBJECT

private slots:
    void infoOffersWhatTheBoardHas();
    void startRateNotOfferedFallsBack();
    void tuningClampsAndSends();
    void stepAndPresetTune();
    void connectionOpenedSendsTheSettings();
    void stopAndStartGoToTheBoard();
    void contextIsShownNotSentBack();
    void dbRangeNeedsLowBelowHigh();
    void autoDbRangeRoundsToTenDb();
    void autoDbUsesTheLatestRow();
};

namespace {

QVariantMap info()
{
    return {{"board", "mock"}, {"fw", "1"}, {"rates", QVariantList{640000, 1250000, 2500000}},
            {"gains", QVariantList{"auto", 0, 30}}, {"freq_min_hz", 2200000000.0}, {"freq_max_hz", 2900000000.0}};
}

struct Fixture {
    BoardControl board;
    ControlsModel model{board};
    QStringList sent;
    Fixture(int rate = 1250000)
    {
        QObject::connect(&board, &BoardControl::send, [this](const QJsonObject &op) {
            sent.append(op["op"].toString());
            board.handleMessage({{"op", "ack"}, {"epoch", 1}});   // the board answers at once
        });
        board.setOpen(true);
        model.applyInfo(info(), rate);
    }
};

}   // namespace

void TstControlsModel::infoOffersWhatTheBoardHas()
{
    Fixture f;
    QCOMPARE(f.model.boardName(), QString("mock fw 1"));
    QCOMPARE(f.model.rates().size(), 3);
    QCOMPARE(f.model.rates().at(1).toMap()["text"].toString(), QString("1.25 MS/s"));
    QCOMPARE(f.model.gains().at(0).toMap()["text"].toString(), QString("auto"));
    QCOMPARE(f.model.gains().at(2).toMap()["text"].toString(), QString("30 dB"));
    QCOMPARE(f.model.freqMhz(), 2437.0);
    QCOMPARE(f.model.gain(), QString("auto"));
    QCOMPARE(f.model.rate(), 1250000);
    QVERIFY(f.model.isReady());
}

void TstControlsModel::startRateNotOfferedFallsBack()
{
    Fixture f(999);
    QCOMPARE(f.model.rate(), 640000);
}

void TstControlsModel::tuningClampsAndSends()
{
    Fixture f;
    f.model.tuneTo(3000);
    QCOMPARE(f.model.freqMhz(), 2900.0);
    f.model.tuneTo(2450.5);
    QCOMPARE(f.model.freqMhz(), 2450.5);
    QCOMPARE(f.sent, (QStringList{"tune", "tune"}));
    f.model.selectRate(2500000);
    f.model.selectRate(12345);   // not offered: ignored
    f.model.selectGain("30");
    QCOMPARE(f.sent, (QStringList{"tune", "tune", "rate", "gain"}));
    QCOMPARE(f.model.rate(), 2500000);
    QCOMPARE(f.model.gain(), QString("30"));
}

void TstControlsModel::stepAndPresetTune()
{
    Fixture f;
    f.model.setStepMhz(5);
    f.model.stepTune(1);
    QCOMPARE(f.model.freqMhz(), 2442.0);
    f.model.stepTune(-1);
    f.model.stepTune(-1);
    QCOMPARE(f.model.freqMhz(), 2432.0);
    f.model.tunePreset(0);
    QCOMPARE(f.model.freqMhz(), 2412.0);
    f.model.tunePreset(99);   // no such preset
    QCOMPARE(f.model.freqMhz(), 2412.0);
}

void TstControlsModel::connectionOpenedSendsTheSettings()
{
    Fixture f;
    f.model.connectionOpened();
    QCOMPARE(f.sent, (QStringList{"tune", "rate", "gain", "start"}));
    f.sent.clear();
    f.model.setRunning(false);
    f.model.connectionOpened();
    QCOMPARE(f.sent, (QStringList{"stop", "tune", "rate", "gain"}));
}

void TstControlsModel::stopAndStartGoToTheBoard()
{
    Fixture f;
    f.model.toggleRunning();
    QVERIFY(!f.model.isRunning());
    f.model.toggleRunning();
    QVERIFY(f.model.isRunning());
    QCOMPARE(f.sent, (QStringList{"stop", "start"}));
}

void TstControlsModel::contextIsShownNotSentBack()
{
    Fixture f;
    f.model.reflectContext({{"contexts", 0}, {"epoch", 3}, {"freq_hz", 2412e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2437.0);
    f.model.reflectContext({{"contexts", 1}, {"epoch", 3}, {"freq_hz", 2412e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2412.0);
    QCOMPARE(f.model.rate(), 640000);
    f.model.reflectContext({{"contexts", 1}, {"epoch", 3}, {"freq_hz", 2480e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2412.0);   // the same epoch
    f.model.connectionClosed(true);
    QVERIFY(f.model.reconnectVisible());
    f.model.reflectContext({{"contexts", 1}, {"epoch", 3}, {"freq_hz", 2480e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2480.0);   // a close forgets the epoch
    QVERIFY(f.sent.isEmpty());
}

void TstControlsModel::dbRangeNeedsLowBelowHigh()
{
    Fixture f;
    QSignalSpy changed(&f.model, &ControlsModel::dbRangeChanged);
    f.model.setDbRange(-50, -40);
    f.model.setDbRange(-40, -50);
    f.model.setDbRange(-50, -50);
    QCOMPARE(f.model.dbMin(), -50.0);
    QCOMPARE(f.model.dbMax(), -40.0);
    QCOMPARE(changed.size(), 1);
}

void TstControlsModel::autoDbRangeRoundsToTenDb()
{
    // Median of the mean row -92 gives a floor of -102 -> -110; peak -37 + 5 = -32 -> -30.
    const std::vector<float> mean(11, -92.0f);
    std::vector<float> max(11, -80.0f);
    max[4] = -37.0f;
    auto [low, high] = ControlsModel::autoDbRange(max, mean);
    QCOMPARE(low, -110.0);
    QCOMPARE(high, -30.0);
    // A flat quiet row: the span is at least 30 dB.
    std::tie(low, high) = ControlsModel::autoDbRange(std::vector<float>(11, -100.0f), std::vector<float>(11, -100.0f));
    QCOMPARE(low, -110.0);
    QCOMPARE(high, -80.0);
}

void TstControlsModel::autoDbUsesTheLatestRow()
{
    Fixture f;
    f.model.autoDb();   // no row yet
    QCOMPARE(f.model.dbMin(), -110.0);
    const std::vector<float> mean(8, -60.0f);
    std::vector<float> max(8, -50.0f);
    max[2] = -20.0f;
    f.model.noteRow(max.data(), mean.data(), 8);
    f.model.autoDb();
    QCOMPARE(f.model.dbMin(), -70.0);
    QCOMPARE(f.model.dbMax(), -10.0);
}

QTEST_APPLESS_MAIN(TstControlsModel)
#include "tst_controls_model.moc"
