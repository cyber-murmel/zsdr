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
    void aLateContextDoesNotUndoAStep();
    void epochsAreComparedAcrossTheirWrap();
    void aRefusedTuneShowsTheBoardsFrequency();
    void dbRangeNeedsLowBelowHigh();
    void autoDbRangeRoundsToTenDb();
    void autoDbUsesTheLatestRow();
    void autoDbMedianOfAMeanRowThatVaries();
    void autoDbIgnoresNanBins();
    void rejectedDbRangeIsAnnounced();
    void opsCarryTheirValues();
    void queuedOpsKeepTheirOrderAndValues();
    void badFrequencyLimitsDoNotBreakTuning();
    void displaySettingsAreCheckedAndAnnounced();
    void bandTogglesKeepTheirState();
    void hashSettingsAreShownNotSent();
    void hashValuesTheBoardDoesNotOfferFallBack();
    void hashSettingsOfTheModelRoundTrip();
    void reloadFromHashAppliesWhatDiffers();
    void gainFallbackIsTheFirstGainOfTheBoard();
    void reloadFromHashFallsBackLikeTheJsPage();
    void settersBeforeTheInfoAreIgnored();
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
    QList<QJsonObject> ops;   // every op with its values
    // answer_at_once false: the acks come from the test, so the later ops wait in the queue.
    Fixture(int rate = 1250000, bool answer_at_once = true)
    {
        QObject::connect(&board, &BoardControl::send, [this, answer_at_once](const QJsonObject &op) {
            sent.append(op["op"].toString());
            ops.append(op);
            if (answer_at_once)
                board.handleMessage({{"op", "ack"}, {"epoch", 1}});
        });
        board.setOpen(true);
        model.applyInfo(info(), rate);
    }
};

QVariantMap context(int epoch, double freq_mhz)
{
    return {{"contexts", 1}, {"epoch", epoch}, {"freq_hz", freq_mhz * 1e6}, {"rate_hz", 1250000}};
}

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
    f.model.tuneTo(2450);   // chosen while the board is away
    f.model.reflectContext({{"contexts", 1}, {"epoch", 3}, {"freq_hz", 2412e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2450.0);   // the stale context of the old connection does not overwrite it
    f.model.connectionOpened();
    f.sent.clear();
    // the core reports no context until the new connection's own: the stats of the old one are told apart by that
    f.model.reflectContext({{"contexts", 0}, {"epoch", 3}, {"freq_hz", 2412e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2450.0);
    f.model.reflectContext({{"contexts", 1}, {"epoch", 3}, {"freq_hz", 2480e6}, {"rate_hz", 640000}});
    QCOMPARE(f.model.freqMhz(), 2480.0);   // an open forgets the epoch
    QVERIFY(f.sent.isEmpty());
}

void TstControlsModel::aLateContextDoesNotUndoAStep()
{
    Fixture f(1250000, false);
    f.model.tuneTo(2438);
    f.board.handleMessage({{"op", "ack"}, {"epoch", 1}});
    f.model.tuneTo(2439);
    f.model.reflectContext(context(1, 2438));   // of the first step, while the second waits for its ack
    QCOMPARE(f.model.freqMhz(), 2439.0);
    f.board.handleMessage({{"op", "ack"}, {"epoch", 2}});
    f.model.reflectContext(context(1, 2438));   // the ack can overtake it too
    QCOMPARE(f.model.freqMhz(), 2439.0);
    f.model.reflectContext(context(2, 2439));
    f.model.reflectContext(context(3, 2480));   // a change the page did not ask for
    QCOMPARE(f.model.freqMhz(), 2480.0);
}

void TstControlsModel::epochsAreComparedAcrossTheirWrap()
{
    Fixture f(1250000, false);
    f.model.tuneTo(2439);
    f.board.handleMessage({{"op", "ack"}, {"epoch", 0}});
    f.model.reflectContext(context(255, 2438));   // the epoch before 0
    QCOMPARE(f.model.freqMhz(), 2439.0);
    f.model.reflectContext(context(1, 2480));
    QCOMPARE(f.model.freqMhz(), 2480.0);
}

void TstControlsModel::aRefusedTuneShowsTheBoardsFrequency()
{
    Fixture f(1250000, false);
    f.model.tuneTo(2439);
    f.model.reflectContext(context(5, 2412));
    QCOMPARE(f.model.freqMhz(), 2439.0);
    f.board.handleMessage({{"op", "err"}, {"msg", "no"}});
    f.model.reflectContext(context(5, 2412));   // held back, not forgotten
    QCOMPARE(f.model.freqMhz(), 2412.0);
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

void TstControlsModel::autoDbMedianOfAMeanRowThatVaries()
{
    // Sorted mean: -100 -90 -80 -70 -60, median -80 -> floor -90 -> -90; a constant row could not tell the median
    // from the minimum or the maximum.
    const std::vector<float> mean{-60.0f, -100.0f, -80.0f, -70.0f, -90.0f};
    const auto [low, high] = ControlsModel::autoDbRange(std::vector<float>(5, -50.0f), mean);
    QCOMPARE(low, -90.0);
    QCOMPARE(high, -40.0);
}

void TstControlsModel::autoDbIgnoresNanBins()
{
    const float nan = std::nanf("");
    const std::vector<float> mean{nan, -80.0f, -80.0f};
    const std::vector<float> max{-50.0f, nan, -50.0f};
    const auto [low, high] = ControlsModel::autoDbRange(max, mean);
    QCOMPARE(low, -90.0);
    QCOMPARE(high, -40.0);
    const auto [nan_low, nan_high] = ControlsModel::autoDbRange(std::vector<float>(3, nan), mean);
    QVERIFY(std::isnan(nan_low) && std::isnan(nan_high));
}

void TstControlsModel::rejectedDbRangeIsAnnounced()
{
    Fixture f;
    QSignalSpy rejected(&f.model, &ControlsModel::dbRangeRejected);
    f.model.setDbRange(-40, -50);
    f.model.setDbRange(std::nan(""), -50);
    QCOMPARE(rejected.size(), 2);
    f.model.setDbRange(-60, -50);
    QCOMPARE(rejected.size(), 2);
}

void TstControlsModel::opsCarryTheirValues()
{
    Fixture f;
    f.model.tuneTo(2412.0004);
    f.model.selectRate(2500000);
    f.model.selectGain("30");
    f.model.selectGain("auto");
    QCOMPARE(f.ops.at(0)["hz"].toDouble(), 2412000400.0);
    QCOMPARE(f.ops.at(1)["sps"].toInt(), 2500000);
    QCOMPARE(f.ops.at(2)["db"].toDouble(), 30.0);
    QCOMPARE(f.ops.at(3)["db"].toString(), QString("auto"));
    f.ops.clear();
    f.model.connectionOpened();
    QCOMPARE(f.ops.size(), 4);
    QCOMPARE(f.ops.at(0)["hz"].toDouble(), 2412000400.0);
    QCOMPARE(f.ops.at(1)["sps"].toInt(), 2500000);
    QCOMPARE(f.ops.at(2)["db"].toString(), QString("auto"));
}

void TstControlsModel::queuedOpsKeepTheirOrderAndValues()
{
    Fixture f(1250000, false);
    f.model.tuneTo(2450);
    f.model.selectRate(640000);
    f.model.selectGain("0");
    QCOMPARE(f.sent, (QStringList{"tune"}));   // the others wait for the ack
    f.board.handleMessage({{"op", "ack"}, {"epoch", 1}});
    f.board.handleMessage({{"op", "err"}, {"msg", "no"}});
    QCOMPARE(f.sent, (QStringList{"tune", "rate", "gain"}));
    QCOMPARE(f.ops.at(0)["hz"].toDouble(), 2450e6);
    QCOMPARE(f.ops.at(1)["sps"].toInt(), 640000);
    QCOMPARE(f.ops.at(2)["db"].toDouble(), 0.0);
}

void TstControlsModel::badFrequencyLimitsDoNotBreakTuning()
{
    BoardControl board;
    ControlsModel model(board);
    QVariantMap bad = info();
    bad["freq_min_hz"] = 2900e6;
    bad["freq_max_hz"] = 2200e6;   // min above max: std::clamp would be undefined
    model.applyInfo(bad, 1250000);
    model.tuneTo(2500);
    QVERIFY(std::isfinite(model.freqMhz()));
    bad["freq_min_hz"] = std::nan("");
    model.applyInfo(bad, 1250000);
    QVERIFY(std::isfinite(model.freqMhz()));
}

void TstControlsModel::displaySettingsAreCheckedAndAnnounced()
{
    Fixture f;
    QSignalSpy changed(&f.model, &ControlsModel::displayChanged);
    QSignalSpy rejected(&f.model, &ControlsModel::displayRejected);
    QVERIFY(f.model.selectFftSize(2048));
    QVERIFY(f.model.selectWindow(3));
    QVERIFY(f.model.selectRowsPerS(120));
    QCOMPARE(changed.count(), 3);
    QVERIFY(f.model.selectFftSize(2048));   // the same value again changes nothing
    QCOMPARE(changed.count(), 3);
    QVERIFY(!f.model.selectFftSize(3000));
    QVERIFY(!f.model.selectWindow(4));
    QVERIFY(!f.model.selectRowsPerS(0));
    QVERIFY(!f.model.selectRowsPerS(241));
    QVERIFY(!f.model.selectReduction("median"));
    QCOMPARE(rejected.count(), 5);
    QCOMPARE(changed.count(), 3);
    QCOMPARE(f.model.fftSize(), 2048);
    QCOMPARE(f.model.window(), 3);
    QCOMPARE(f.model.rowsPerS(), 120);
    QCOMPARE(f.model.reduction(), QString("max"));
    QSignalSpy reduction(&f.model, &ControlsModel::reductionChanged);
    QVERIFY(f.model.selectReduction("mean"));
    QCOMPARE(reduction.count(), 1);
    QCOMPARE(f.model.reduction(), QString("mean"));
}

void TstControlsModel::bandTogglesKeepTheirState()
{
    Fixture f;
    QSignalSpy changed(&f.model, &ControlsModel::bandsChanged);
    QSignalSpy rejected(&f.model, &ControlsModel::displayRejected);
    QVERIFY(f.model.bandWifi() && f.model.bandBle() && f.model.bandZigbee());
    QVERIFY(f.model.setBand("ble", false));
    QVERIFY(f.model.setBand("ble", false));
    QCOMPARE(changed.count(), 1);
    QVERIFY(f.model.bandWifi() && !f.model.bandBle() && f.model.bandZigbee());
    QVERIFY(!f.model.setBand("lora", true));
    QCOMPARE(rejected.count(), 1);
}

void TstControlsModel::hashSettingsAreShownNotSent()
{
    BoardControl board;
    ControlsModel model(board);
    QStringList sent;
    QObject::connect(&board, &BoardControl::send, [&sent, &board](const QJsonObject &op) {
        sent.append(op["op"].toString());
        board.handleMessage({{"op", "ack"}, {"epoch", 1}});
    });
    board.setOpen(true);
    model.applyInfo(info(), 1250000, HashSettings::parse("#freq=2450&rate=2500000&gain=30&fft=4096&window=0"
                                                         "&reduction=mean&rps=30&dbmin=-90&dbmax=-20&ble=0&running=0"));
    QVERIFY(sent.isEmpty());   // connectionOpened() sends them
    QCOMPARE(model.freqMhz(), 2450.0);
    QCOMPARE(model.rate(), 2500000);
    QCOMPARE(model.gain(), QString("30"));
    QCOMPARE(model.fftSize(), 4096);
    QCOMPARE(model.window(), 0);
    QCOMPARE(model.reduction(), QString("mean"));
    QCOMPARE(model.rowsPerS(), 30);
    QCOMPARE(model.dbMin(), -90.0);
    QCOMPARE(model.dbMax(), -20.0);
    QVERIFY(!model.bandBle() && model.bandWifi());
    QVERIFY(!model.isRunning());
    model.connectionOpened();
    QCOMPARE(sent, (QStringList{"tune", "rate", "gain"}));   // stopped: no start
}

void TstControlsModel::hashValuesTheBoardDoesNotOfferFallBack()
{
    BoardControl board;
    ControlsModel model(board);
    model.applyInfo(info(), 1250000, HashSettings::parse("#freq=3500&rate=12345&gain=99"));
    QCOMPARE(model.freqMhz(), 2900.0);   // clamped to the board's range
    QCOMPARE(model.rate(), 1250000);
    QCOMPARE(model.gain(), QString("auto"));
}

void TstControlsModel::gainFallbackIsTheFirstGainOfTheBoard()
{
    BoardControl board;
    ControlsModel model(board);
    QVariantMap other_gains = info();
    other_gains["gains"] = QVariantList{0, 15, 30};   // no "auto"
    model.applyInfo(other_gains, 1250000, HashSettings::parse("#gain=99"));
    QCOMPARE(model.gain(), QString("0"));   // the first gain of /info
}

void TstControlsModel::reloadFromHashFallsBackLikeTheJsPage()
{
    Fixture f;
    f.model.reloadFromHash(HashSettings::parse("#rate=640000&gain=30"));
    f.sent.clear();
    f.model.reloadFromHash(HashSettings::parse("#gain=30"));   // no rate in the hash: the default rate, not the current
    QCOMPARE(f.model.rate(), 1250000);
    QCOMPARE(f.sent, (QStringList{"rate"}));
    f.sent.clear();
    f.model.reloadFromHash(HashSettings::parse("#gain=99"));   // a gain the board lacks: its first gain
    QCOMPARE(f.model.gain(), QString("auto"));
    QCOMPARE(f.sent, (QStringList{"gain"}));
    f.sent.clear();
    f.model.reloadFromHash(HashSettings::parse("#freq=2437"));   // the frequency is already the one of the model
    f.model.reloadFromHash(HashSettings::parse("#freq=9000"));   // 2900 MHz after the clamp
    f.sent.clear();
    f.model.reloadFromHash(HashSettings::parse("#freq=9500"));   // the same 2900 MHz: no second tune
    QVERIFY(f.sent.isEmpty());
}

void TstControlsModel::settersBeforeTheInfoAreIgnored()
{
    BoardControl board;
    ControlsModel model(board);
    QStringList sent;
    QObject::connect(&board, &BoardControl::send, [&sent](const QJsonObject &op) { sent.append(op["op"].toString()); });
    board.setOpen(true);
    model.setRunning(false);
    model.setDbRange(-50, -40);
    QVERIFY(!model.selectFftSize(2048));
    QVERIFY(!model.selectWindow(2));
    QVERIFY(!model.selectRowsPerS(30));
    QVERIFY(!model.selectReduction("mean"));
    QVERIFY(!model.setBand("ble", false));
    QVERIFY(sent.isEmpty());   // nothing reached the closed board
    model.applyInfo(info(), 1250000);
    QVERIFY(model.isRunning());   // the defaults were not overwritten by the early calls
    QCOMPARE(model.dbMin(), -110.0);
    QCOMPARE(model.fftSize(), 1024);
    QVERIFY(model.bandBle());
}

void TstControlsModel::hashSettingsOfTheModelRoundTrip()
{
    Fixture f;
    f.model.tuneTo(2450);
    f.model.selectFftSize(512);
    f.model.setBand("zigbee", false);
    f.model.setRunning(false);
    const HashSettings hash = f.model.hashSettings();
    QCOMPARE(hash.freq_mhz, 2450.0);
    QCOMPARE(hash.rate_sps, 1250000);
    QCOMPARE(hash.fft_size, 512);
    QVERIFY(!hash.zigbee && !hash.running);
    QCOMPARE(HashSettings::parse(hash.format()).fft_size, 512);
}

void TstControlsModel::reloadFromHashAppliesWhatDiffers()
{
    Fixture f;
    f.sent.clear();
    QSignalSpy display(&f.model, &ControlsModel::displayChanged);
    f.model.reloadFromHash(HashSettings::parse("#freq=2450&rate=640000&fft=2048&ble=0&running=0&dbmin=-80&dbmax=-30"));
    QCOMPARE(f.sent, (QStringList{"tune", "rate", "stop"}));
    QCOMPARE(display.count(), 1);
    QCOMPARE(f.model.fftSize(), 2048);
    QVERIFY(!f.model.bandBle());
    QCOMPARE(f.model.dbMin(), -80.0);
    f.sent.clear();
    f.model.reloadFromHash(f.model.hashSettings());   // the same again: nothing goes out
    QVERIFY(f.sent.isEmpty());
}

QTEST_GUILESS_MAIN(TstControlsModel)
#include "tst_controls_model.moc"
