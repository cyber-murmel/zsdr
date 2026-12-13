// SPDX-License-Identifier: GPL-3.0-or-later
// The JSON ops of /iq: tune, rate, gain, start, stop (control.js of web/zsdr-web). The board acknowledges every op
// and echoes no id, so acks come in the order of the requests: the ops go out one after the other, each after the
// ack (or the err) of the one before. A refused op does not hold back the ones behind it, as in main.js: a board
// that cannot reach a frequency must still get the rate, the gain and the start. Without an open connection a
// request is refused at once, and a close refuses everything that waits. No emscripten here, so it builds natively.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

class BoardControl : public QObject
{
    Q_OBJECT

public:
    explicit BoardControl(QObject *parent = nullptr) : QObject(parent) {}

    bool isOpen() const { return m_open; }
    // Ops that are sent but not answered, plus those that wait for their turn.
    int waiting() const { return m_queue.size() + (m_in_flight ? 1 : 0); }

    // The socket opened or closed. A close refuses every waiting op with "connection closed".
    void setOpen(bool open);

    void tune(qint64 hz);
    void setRate(int sps);
    // "auto" or a number of dB as text.
    void setGain(const QString &db);
    void start();
    void stop();

    // The ctl messages of the worker; everything but an ack or an err is ignored.
    void handleMessage(const QVariantMap &message);

signals:
    // An op for the socket.
    void send(const QJsonObject &op);
    void acked(const QString &op, int epoch);
    void refused(const QString &op, const QString &reason);

private:
    void request(const QJsonObject &op);
    void sendNext();

    bool m_open = false;
    bool m_in_flight = false;
    QJsonObject m_current;       // the op that was sent last
    QList<QJsonObject> m_queue;   // ops that wait for the ack of the one before
};
