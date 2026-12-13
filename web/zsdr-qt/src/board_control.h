// SPDX-License-Identifier: GPL-3.0-or-later
// The JSON ops of /iq: tune, rate, gain, start, stop (control.js of web/zsdr-web). The board acknowledges every op
// and echoes no id, so acks come in the order of the requests: the ops go out one after the other, each after the
// ack (or the err) of the one before. A refused op does not hold back the ones behind it, as in main.js: a board
// that cannot reach a frequency must still get the rate, the gain and the start. Without an open connection a
// request is refused at once, and a close refuses everything that waits. An op the board does not answer within
// the timeout is refused with "no answer" and the next one goes out (a lost ack must not block the board control
// until the socket closes); a late ack of the dropped op would then be read as the answer of the next one, which
// the board's next ack corrects. No emscripten here, so it builds natively.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

class BoardControl : public QObject
{
    Q_OBJECT

public:
    static constexpr int DEFAULT_TIMEOUT_MS = 5000;

    explicit BoardControl(QObject *parent = nullptr);

    bool isOpen() const { return m_open; }
    // Ops that are sent but not answered, plus those that wait for their turn.
    int waiting() const { return m_queue.size() + (m_in_flight ? 1 : 0); }

    // The socket opened or closed. A close refuses every waiting op with "connection closed".
    void setOpen(bool open);

    void tune(qint64 frequency_hz);
    void setRate(int sps);
    // "auto" or a number of dB as text.
    void setGain(const QString &gain_db);
    void start();
    void stop();

    // How long the board may take to answer one op.
    void setTimeoutMs(int ms) { m_timer.setInterval(ms); }
    // A timer that runs while an op waits for its answer; handleTimeout() is what it triggers.
    bool timerActive() const { return m_timer.isActive(); }
    void handleTimeout();

    // The ctl messages of the worker; everything but an ack or an err is ignored.
    void handleMessage(const QVariantMap &message);

signals:
    // An op for the socket.
    void send(const QJsonObject &op);
    void acked(const QString &op, int epoch);
    void refused(const QString &op, const QString &reason);

private:
    void request(const QJsonObject &message);
    void sendNext();

    QTimer m_timer;   // single shot, runs while m_in_flight
    bool m_open = false;
    bool m_in_flight = false;
    QJsonObject m_current;       // the op that was sent last
    QList<QJsonObject> m_queue;   // ops that wait for the ack of the one before
};
