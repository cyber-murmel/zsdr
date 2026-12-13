// SPDX-License-Identifier: GPL-3.0-or-later
#include "board_control.h"

namespace {

constexpr auto NOT_CONNECTED = "not connected to the board";
constexpr auto CONNECTION_CLOSED = "connection closed";
constexpr auto NO_ANSWER = "no answer from the board";

QJsonObject makeOp(const QString &name, const QString &key = {}, const QJsonValue &value = {})
{
    QJsonObject message{{"op", name}};
    if (!key.isEmpty())
        message[key] = value;
    return message;
}

}   // namespace

BoardControl::BoardControl(QObject *parent) : QObject(parent)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(DEFAULT_TIMEOUT_MS);
    connect(&m_timer, &QTimer::timeout, this, &BoardControl::handleTimeout);
}

void BoardControl::setOpen(bool open)
{
    m_open = open;
    if (open)
        return;
    QList<QJsonObject> abandoned;
    if (m_in_flight)
        abandoned.append(m_current);
    abandoned += m_queue;
    m_in_flight = false;
    m_timer.stop();
    m_queue.clear();
    for (const QJsonObject &op : abandoned)
        emit refused(op["op"].toString(), CONNECTION_CLOSED);
}

void BoardControl::tune(qint64 frequency_hz) { request(makeOp("tune", "hz", frequency_hz)); }
void BoardControl::setRate(int sps) { request(makeOp("rate", "sps", sps)); }
void BoardControl::start() { request(makeOp("start")); }
void BoardControl::stop() { request(makeOp("stop")); }

void BoardControl::setGain(const QString &gain_db)
{
    const QJsonValue value = gain_db == QLatin1String("auto") ? QJsonValue(gain_db) : QJsonValue(gain_db.toDouble());
    request(makeOp("gain", "db", value));
}

void BoardControl::request(const QJsonObject &message)
{
    if (!m_open) {
        emit refused(message["op"].toString(), NOT_CONNECTED);
        return;
    }
    m_queue.append(message);
    if (!m_in_flight)
        sendNext();
}

void BoardControl::sendNext()
{
    if (m_queue.isEmpty())
        return;
    m_current = m_queue.takeFirst();
    m_in_flight = true;
    m_timer.start();
    emit send(m_current);
}

void BoardControl::handleMessage(const QVariantMap &message)
{
    const QString kind = message.value("op").toString();
    if ((kind != "ack" && kind != "err") || !m_in_flight)
        return;
    const QString op = m_current["op"].toString();
    m_in_flight = false;
    m_timer.stop();
    if (kind == "ack")
        emit acked(op, message.value("epoch").toInt());
    else
        emit refused(op, message.value("msg").toString());
    sendNext();
}

void BoardControl::handleTimeout()
{
    if (!m_in_flight)
        return;
    m_in_flight = false;
    emit refused(m_current["op"].toString(), NO_ANSWER);
    sendNext();
}
