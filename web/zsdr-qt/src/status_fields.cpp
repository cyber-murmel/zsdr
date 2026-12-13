// SPDX-License-Identifier: GPL-3.0-or-later
#include "status_fields.h"

namespace {

constexpr double PERCENT = 100;
constexpr double MEGA = 1e6;

QVariantMap field(const QString &label, const QString &text, bool is_error = false)
{
    return QVariantMap{{"text", label + " " + text}, {"error", is_error}};
}

QString fixed(double value, int decimals)
{
    return QString::number(value, 'f', decimals);
}

// Mean and maximum lateness of the thread's 10 ms timer: near 0 when idle, grows as the event loop saturates.
QString lateText(const QVariantMap &load)
{
    return QStringLiteral("late %1/%2 ms").arg(fixed(load.value("late_mean_ms").toDouble(), 1))
        .arg(fixed(load.value("late_max_ms").toDouble(), 0));
}

QString busyText(double busy, const QVariantMap &load)
{
    return fixed(busy * PERCENT, 0) + " % " + lateText(load);
}

QString mainText(const QVariantMap &load)
{
    return QStringLiteral("%1, frame %2/%3 ms, draw %4/%5 ms").arg(lateText(load))
        .arg(fixed(load.value("frame_mean_ms").toDouble(), 0)).arg(fixed(load.value("frame_max_ms").toDouble(), 0))
        .arg(fixed(load.value("draw_mean_ms").toDouble(), 1)).arg(fixed(load.value("draw_max_ms").toDouble(), 1));
}

QString contextText(const QVariantMap &stats)
{
    const double gain_db = stats.value("gain_db").toDouble();
    const QString gain = gain_db < 0 ? QStringLiteral("auto") : QString::number(gain_db, 'g', 10) + " dB";
    return QStringLiteral("%1 MHz, %2 MS/s, gain %3%4").arg(fixed(stats.value("freq_hz").toDouble() / MEGA, 3))
        .arg(fixed(stats.value("rate_hz").toDouble() / MEGA, 3)).arg(gain)
        .arg(stats.value("failed").toBool() ? " (FAILED)" : "");
}

}   // namespace

QStringList StatusFields::texts(const QVariantList &entries)
{
    QStringList list;
    for (const QVariant &entry : entries)
        list.append(entry.toMap().value("text").toString());
    return list;
}

QVariantList StatusFields::build(const QString &connection, const QVariantMap &message, const QVariantMap &main_load)
{
    if (message.isEmpty())
        return {};
    const QVariantMap stats = message.value("stats").toMap();
    const QVariantMap load = message.value("load").toMap();
    const qlonglong frames_dropped = stats.value("frames_dropped").toLongLong();
    const qlonglong batches_dropped = message.value("batches_dropped").toLongLong();
    const qlonglong gaps = stats.value("gaps").toLongLong();
    const qlonglong rows_lost = stats.value("rows_lost").toLongLong();
    const qlonglong oversize = message.value("batches_oversize").toLongLong();
    const qlonglong discarded = message.value("rx_discarded_messages").toLongLong();
    const double discarded_mb = message.value("rx_discarded_bytes").toDouble() / MEGA;
    return {
        field("link", connection),
        field("rx", fixed(message.value("msps").toDouble(), 3) + " MS/s"),
        field("gaps", QStringLiteral("%1 (loss %2)").arg(gaps).arg(stats.value("loss").toLongLong()), gaps > 0),
        field("epoch", QString::number(stats.value("epoch").toLongLong())),
        field("net", busyText(message.value("rx_busy").toDouble(), load.value("net").toMap())),
        field("DSP", busyText(message.value("busy").toDouble(), load.value("dsp").toMap())),
        field("main", mainText(main_load)),
        field("dropped", QStringLiteral("%1 frames, %2 batches").arg(frames_dropped).arg(batches_dropped),
              frames_dropped > 0 || batches_dropped > 0),
        field("rows lost", QString::number(rows_lost), rows_lost > 0),
        field("oversize", QStringLiteral("%1 batches").arg(oversize), oversize > 0),
        field("discarded", QStringLiteral("%1 msgs, %2 MB").arg(discarded).arg(fixed(discarded_mb, 1)), discarded > 0),
        field("radio", contextText(stats)),
    };
}
