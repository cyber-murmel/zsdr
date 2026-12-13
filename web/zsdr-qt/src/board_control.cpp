// SPDX-License-Identifier: GPL-3.0-or-later
#include "board_control.h"

namespace {

constexpr auto NOT_CONNECTED = "not connected to the board";
constexpr auto CONNECTION_CLOSED = "connection closed";

QJsonObject makeOp(const QString &name, const QString &key = {}, const QJsonValue &value = {})
{
    QJsonObject message{{"op", name}};
    if (!key.isEmpty())
        message[key] = value;
    return message;
}

}   // namespace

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
    m_queue.clear();
    for (const QJsonObject &op : abandoned)
        emit refused(op["op"].toString(), CONNECTION_CLOSED);
}

void BoardControl::tune(qint64 hz) { request(makeOp("tune", "hz", hz)); }
void BoardControl::setRate(int sps) { request(makeOp("rate", "sps", sps)); }
void BoardControl::start() { request(makeOp("start")); }
void BoardControl::stop() { request(makeOp("stop")); }

void BoardControl::setGain(const QString &db)
{
    const QJsonValue value = db == QLatin1String("auto") ? QJsonValue(db) : QJsonValue(db.toDouble());
    request(makeOp("gain", "db", value));
}

void BoardControl::request(const QJsonObject &op)
{
    if (!m_open) {
        emit refused(op["op"].toString(), NOT_CONNECTED);
        return;
    }
    m_queue.append(op);
    if (!m_in_flight)
        sendNext();
}

void BoardControl::sendNext()
{
    if (m_queue.isEmpty())
        return;
    m_current = m_queue.takeFirst();
    m_in_flight = true;
    emit send(m_current);
}

void BoardControl::handleMessage(const QVariantMap &message)
{
    const QString kind = message.value("op").toString();
    if ((kind != "ack" && kind != "err") || !m_in_flight)
        return;
    const QString op = m_current["op"].toString();
    m_in_flight = false;
    if (kind == "ack")
        emit acked(op, message.value("epoch").toInt());
    else
        emit refused(op, message.value("msg").toString());
    sendNext();
}
