// SPDX-License-Identifier: GPL-3.0-or-later
#include "status_fields.h"

#include <QtTest>

class TstStatusFields : public QObject
{
    Q_OBJECT

private slots:
    void noStatsNoFields();
    void fieldsHaveTheTextsOfStatusJs();
    void lossTurnsFieldsRed();
    void failedContextAndAutoGain();
};

namespace {

QVariantMap healthyMessage()
{
    const QVariantMap stats{{"gaps", 0}, {"loss", 0}, {"epoch", 3}, {"frames_dropped", 0}, {"rows_lost", 0},
                            {"contexts", 1}, {"freq_hz", 2437e6}, {"rate_hz", 1.25e6}, {"gain_db", -1}};
    const QVariantMap thread{{"late_mean_ms", 0.04}, {"late_max_ms", 2.2}};
    return {{"stats", stats}, {"msps", 1.25}, {"busy", 0.13}, {"rx_busy", 0.05},
            {"batches_dropped", 0}, {"batches_oversize", 0}, {"rx_discarded_messages", 0}, {"rx_discarded_bytes", 0},
            {"load", QVariantMap{{"net", thread}, {"dsp", thread}}}};
}

QVariantMap mainLoad()
{
    return {{"late_mean_ms", 0.5}, {"late_max_ms", 7.0}, {"frame_mean_ms", 16.7}, {"frame_max_ms", 33.0},
            {"draw_mean_ms", 1.26}, {"draw_max_ms", 4.0}};
}

QString textOf(const QVariantList &fields, int index)
{
    return fields.at(index).toMap().value("text").toString();
}

bool errorOf(const QVariantList &fields, int index)
{
    return fields.at(index).toMap().value("error").toBool();
}

}   // namespace

void TstStatusFields::noStatsNoFields()
{
    QVERIFY(StatusFields::build("connecting", {}, {}).isEmpty());
}

void TstStatusFields::fieldsHaveTheTextsOfStatusJs()
{
    const QVariantList fields = StatusFields::build("open", healthyMessage(), mainLoad());
    QCOMPARE(fields.size(), 12);
    QCOMPARE(textOf(fields, 0), QString("link open"));
    QCOMPARE(textOf(fields, 1), QString("rx 1.250 MS/s"));
    QCOMPARE(textOf(fields, 2), QString("gaps 0 (loss 0)"));
    QCOMPARE(textOf(fields, 3), QString("epoch 3"));
    QCOMPARE(textOf(fields, 4), QString("net 5 % late 0.0/2 ms"));
    QCOMPARE(textOf(fields, 5), QString("DSP 13 % late 0.0/2 ms"));
    QCOMPARE(textOf(fields, 6), QString("main late 0.5/7 ms, frame 17/33 ms, draw 1.3/4.0 ms"));
    QCOMPARE(textOf(fields, 7), QString("dropped 0 frames, 0 batches"));
    QCOMPARE(textOf(fields, 11), QString("radio 2437.000 MHz, 1.250 MS/s, gain auto"));
    for (int index = 0; index < fields.size(); index++)
        QVERIFY2(!errorOf(fields, index), qPrintable(textOf(fields, index)));
}

void TstStatusFields::lossTurnsFieldsRed()
{
    QVariantMap message = healthyMessage();
    QVariantMap stats = message.value("stats").toMap();
    stats["gaps"] = 2;
    stats["frames_dropped"] = 1;
    stats["rows_lost"] = 4;
    message["stats"] = stats;
    message["batches_oversize"] = 1;
    message["rx_discarded_messages"] = 5;
    message["rx_discarded_bytes"] = 2500000;
    const QVariantList fields = StatusFields::build("open", message, mainLoad());
    for (const int index : {2, 7, 8, 9, 10})
        QVERIFY2(errorOf(fields, index), qPrintable(textOf(fields, index)));
    QCOMPARE(textOf(fields, 10), QString("discarded 5 msgs, 2.5 MB"));
    QVERIFY(!errorOf(fields, 0));
}

void TstStatusFields::failedContextAndAutoGain()
{
    QVariantMap message = healthyMessage();
    QVariantMap stats = message.value("stats").toMap();
    stats["gain_db"] = 30;
    stats["failed"] = true;
    message["stats"] = stats;
    QCOMPARE(textOf(StatusFields::build("open", message, mainLoad()), 11),
             QString("radio 2437.000 MHz, 1.250 MS/s, gain 30 dB (FAILED)"));
}

QTEST_APPLESS_MAIN(TstStatusFields)
#include "tst_status_fields.moc"
