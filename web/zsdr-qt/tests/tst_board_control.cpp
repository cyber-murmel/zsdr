// SPDX-License-Identifier: GPL-3.0-or-later
#include "board_control.h"

#include <QSignalSpy>
#include <QtTest>

class TstBoardControl : public QObject
{
    Q_OBJECT

private slots:
    void opsGoOutOneAfterTheAckOfThePrevious();
    void gainIsAutoOrANumber();
    void refusedOpDoesNotHoldBackTheNext();
    void requestWithoutConnectionIsRefusedAtOnce();
    void closeRefusesEverythingThatWaits();
    void strayAckIsIgnored();
    void unansweredOpTimesOutAndTheNextGoesOut();
    void answerStopsTheTimer();
    void lateTimeoutWithoutOpIsIgnored();
};

namespace {

QVariantMap ack(int epoch) { return {{"op", "ack"}, {"epoch", epoch}}; }
QVariantMap err(const QString &msg) { return {{"op", "err"}, {"msg", msg}}; }

QString opName(const QSignalSpy &spy, int index)
{
    return spy.at(index).at(0).toJsonObject()["op"].toString();
}

}   // namespace

void TstBoardControl::opsGoOutOneAfterTheAckOfThePrevious()
{
    BoardControl board;
    QSignalSpy sent(&board, &BoardControl::send);
    QSignalSpy acked(&board, &BoardControl::acked);
    board.setOpen(true);
    board.tune(2437000000);
    board.setRate(1250000);
    board.start();
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent.at(0).at(0).toJsonObject()["hz"].toDouble(), 2437000000.0);
    QCOMPARE(board.waiting(), 3);
    board.handleMessage(ack(7));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(opName(sent, 1), QString("rate"));
    board.handleMessage(ack(8));
    QCOMPARE(opName(sent, 2), QString("start"));
    board.handleMessage(ack(9));
    QCOMPARE(board.waiting(), 0);
    QCOMPARE(acked.size(), 3);
    QCOMPARE(acked.at(0).at(1).toInt(), 7);
    QCOMPARE(acked.at(2).at(0).toString(), QString("start"));
}

void TstBoardControl::gainIsAutoOrANumber()
{
    BoardControl board;
    QSignalSpy sent(&board, &BoardControl::send);
    board.setOpen(true);
    board.setGain("auto");
    board.handleMessage(ack(1));
    board.setGain("30");
    QCOMPARE(sent.at(0).at(0).toJsonObject()["db"].toString(), QString("auto"));
    QCOMPARE(sent.at(1).at(0).toJsonObject()["db"].toDouble(), 30.0);
}

void TstBoardControl::refusedOpDoesNotHoldBackTheNext()
{
    BoardControl board;
    QSignalSpy sent(&board, &BoardControl::send);
    QSignalSpy refused(&board, &BoardControl::refused);
    board.setOpen(true);
    board.tune(1);
    board.start();
    board.handleMessage(err("frequency not reachable"));
    QCOMPARE(refused.size(), 1);
    QCOMPARE(refused.at(0).at(0).toString(), QString("tune"));
    QCOMPARE(refused.at(0).at(1).toString(), QString("frequency not reachable"));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(opName(sent, 1), QString("start"));
}

void TstBoardControl::requestWithoutConnectionIsRefusedAtOnce()
{
    BoardControl board;
    QSignalSpy sent(&board, &BoardControl::send);
    QSignalSpy refused(&board, &BoardControl::refused);
    board.start();
    QCOMPARE(sent.size(), 0);
    QCOMPARE(refused.size(), 1);
    QCOMPARE(board.waiting(), 0);
}

void TstBoardControl::closeRefusesEverythingThatWaits()
{
    BoardControl board;
    QSignalSpy refused(&board, &BoardControl::refused);
    board.setOpen(true);
    board.tune(1);
    board.setRate(2);
    board.start();
    board.setOpen(false);
    QCOMPARE(refused.size(), 3);
    QCOMPARE(refused.at(2).at(1).toString(), QString("connection closed"));
    QCOMPARE(board.waiting(), 0);
    board.setOpen(true);
    board.stop();   // nothing of the old connection is left to take its ack
    QSignalSpy acked(&board, &BoardControl::acked);
    board.handleMessage(ack(1));
    QCOMPARE(acked.at(0).at(0).toString(), QString("stop"));
}

void TstBoardControl::strayAckIsIgnored()
{
    BoardControl board;
    QSignalSpy acked(&board, &BoardControl::acked);
    board.setOpen(true);
    board.handleMessage(ack(1));
    board.handleMessage({{"op", "context"}});
    QCOMPARE(acked.size(), 0);
}


void TstBoardControl::unansweredOpTimesOutAndTheNextGoesOut()
{
    BoardControl board;
    QSignalSpy sent(&board, &BoardControl::send);
    QSignalSpy refused(&board, &BoardControl::refused);
    board.setOpen(true);
    board.tune(2437000000);
    board.setRate(1250000);
    QVERIFY(board.timerActive());
    board.handleTimeout();   // the timer of the op that got no ack
    QCOMPARE(refused.size(), 1);
    QCOMPARE(refused.at(0).at(0).toString(), QString("tune"));
    QCOMPARE(refused.at(0).at(1).toString(), QString("no answer from the board"));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(opName(sent, 1), QString("rate"));
    QVERIFY(board.timerActive());   // the next op has its own timeout
    board.handleMessage(ack(3));
    QCOMPARE(board.waiting(), 0);
}

void TstBoardControl::answerStopsTheTimer()
{
    BoardControl board;
    board.setOpen(true);
    board.setTimeoutMs(30000);
    board.start();
    QVERIFY(board.timerActive());
    board.handleMessage(ack(1));
    QVERIFY(!board.timerActive());
    board.stop();
    board.setOpen(false);
    QVERIFY(!board.timerActive());
}

void TstBoardControl::lateTimeoutWithoutOpIsIgnored()
{
    BoardControl board;
    QSignalSpy refused(&board, &BoardControl::refused);
    board.setOpen(true);
    board.handleTimeout();
    QCOMPARE(refused.size(), 0);
}

QTEST_GUILESS_MAIN(TstBoardControl)
#include "tst_board_control.moc"
