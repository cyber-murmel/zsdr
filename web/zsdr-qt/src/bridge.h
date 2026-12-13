// SPDX-License-Identifier: GPL-3.0-or-later
// The meeting point of the JS workers (www/loader.js) and QML. loader.js calls the zsdr_on_* functions of
// bridge.cpp for every worker message; the Bridge turns them into Qt signals and keeps the latest rows. Commands
// for the workers go out through the JS function zsdr_command(target, message) of loader.js.
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QQmlEngine>
#include <QList>
#include <QString>
#include <QVariantMap>
#include <vector>

class Bridge : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(qint64 rows READ rows NOTIFY rowsChanged)
    Q_PROPERTY(int bins READ bins NOTIFY binsChanged)
    Q_PROPERTY(qint64 drawnRows READ drawnRows NOTIFY drawnRowsChanged)

public:
    // The one instance; created on first use, which may be before QML or the first worker message.
    static Bridge *instance();
    static Bridge *create(QQmlEngine *, QJSEngine *);

    QString status() const { return m_status; }
    qint64 rows() const { return m_rows; }
    int bins() const { return m_bins; }
    qint64 drawnRows() const { return m_drawn_rows; }
    // The waterfall has handed rows to the GPU (window.zsdr.qt_drawn_rows).
    void noteDrawnRows(int count);
    // The row buffers of the latest batch (count * bins floats), to be filled before onRows().
    std::vector<float> &maxBuffer() { return m_max; }
    std::vector<float> &meanBuffer() { return m_mean; }
    const std::vector<float> &maxBuffer() const { return m_max; }
    const std::vector<float> &meanBuffer() const { return m_mean; }

    // Called for the worker messages of the same name.
    void onReady(const QVariantMap &settings);
    void onConfigured(const QVariantMap &settings);
    // The buffers hold the latest batch, already checked against the settings.
    void onRows(int bins, int count);
    void onStats(const QVariantMap &stats);
    void onCtl(const QVariantMap &message);
    void onOpen();
    void onClosed(bool replaced);
    void onError(const QString &text);
    // The sample rate the stream is started with, chosen by loader.js.
    void onRate(int rate_hz);

    // A command object for one worker: target "dsp" or "rx".
    void command(const QString &target, const QJsonObject &message);
    // An op for the board, through the rx worker's socket.
    void sendToBoard(const QJsonObject &message);

signals:
    void statusChanged();
    void rowsChanged();
    void binsChanged();
    void drawnRowsChanged();
    void ready(const QVariantMap &settings);
    void configured(const QVariantMap &settings);
    void rowsReceived(int bins, int count);
    void statsReceived(const QVariantMap &stats);
    void ctlReceived(const QVariantMap &message);
    void opened();
    void closed(bool replaced);
    void errorReceived(const QString &text);

private:
    Bridge() = default;
    void setStatus(const QString &text);
    void setBins(int bins);
    void startStream();
    void sendNextOp();
    void stopStream(const QString &reason);

    QString m_status = QStringLiteral("starting");
    qint64 m_rows = 0;
    qint64 m_drawn_rows = 0;
    int m_bins = 0;
    int m_rate_hz = 0;
    QList<QJsonObject> m_ops_waiting;   // board ops not sent yet; each goes out after the ack of the one before
    std::vector<float> m_max;    // all rows of the latest batch, count * bins
    std::vector<float> m_mean;
};
