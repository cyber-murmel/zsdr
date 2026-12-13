// SPDX-License-Identifier: GPL-3.0-or-later
// The state behind the control bars (controls.js of web/zsdr-web): presets, rates and gains from /info, the
// frequency and its step, start and stop, the dB range of the plots. A change the user makes goes to the board
// through BoardControl; what the board reports (the context of a stats message) is shown without being sent back.
// No emscripten here, so it builds natively.
#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <utility>
#include <vector>

class BoardControl;

class ControlsModel : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("owned by Bridge")
    Q_PROPERTY(bool ready READ isReady NOTIFY infoChanged)
    Q_PROPERTY(QString boardName READ boardName NOTIFY infoChanged)
    Q_PROPERTY(QVariantList presets READ presets CONSTANT)
    Q_PROPERTY(QVariantList steps READ steps CONSTANT)
    Q_PROPERTY(QVariantList rates READ rates NOTIFY infoChanged)
    Q_PROPERTY(QVariantList gains READ gains NOTIFY infoChanged)
    Q_PROPERTY(double freqMinMhz READ freqMinMhz NOTIFY infoChanged)
    Q_PROPERTY(double freqMaxMhz READ freqMaxMhz NOTIFY infoChanged)
    Q_PROPERTY(double freqMhz READ freqMhz NOTIFY freqChanged)
    Q_PROPERTY(double stepMhz READ stepMhz WRITE setStepMhz NOTIFY stepChanged)
    Q_PROPERTY(int rate READ rate NOTIFY rateChanged)
    Q_PROPERTY(QString gain READ gain NOTIFY gainChanged)
    Q_PROPERTY(bool running READ isRunning NOTIFY runningChanged)
    Q_PROPERTY(bool reconnectVisible READ reconnectVisible NOTIFY reconnectVisibleChanged)
    Q_PROPERTY(double dbMin READ dbMin NOTIFY dbRangeChanged)
    Q_PROPERTY(double dbMax READ dbMax NOTIFY dbRangeChanged)

public:
    explicit ControlsModel(BoardControl &board, QObject *parent = nullptr);

    bool isReady() const { return m_ready; }
    QString boardName() const { return m_board_name; }
    QVariantList presets() const;
    QVariantList steps() const;
    QVariantList rates() const { return m_rates; }
    QVariantList gains() const { return m_gains; }
    double freqMinMhz() const { return m_freq_min_mhz; }
    double freqMaxMhz() const { return m_freq_max_mhz; }
    double freqMhz() const { return m_freq_mhz; }
    double stepMhz() const { return m_step_mhz; }
    void setStepMhz(double mhz);
    int rate() const { return m_rate; }
    QString gain() const { return m_gain; }
    bool isRunning() const { return m_running; }
    bool reconnectVisible() const { return m_reconnect_visible; }
    double dbMin() const { return m_db_min; }
    double dbMax() const { return m_db_max; }

    // /info of the board, and the sample rate the workers were started with (it is a rate of the info).
    void applyInfo(const QVariantMap &info, int initial_rate);

    // What the user does. The board hears about it unless the control already shows the value.
    Q_INVOKABLE void tuneTo(double mhz);
    Q_INVOKABLE void stepTune(int direction);
    Q_INVOKABLE void tunePreset(int index);
    Q_INVOKABLE void selectRate(int sps);
    Q_INVOKABLE void selectGain(const QString &gain_db);
    Q_INVOKABLE void toggleRunning();
    Q_INVOKABLE void setRunning(bool running);
    Q_INVOKABLE void reconnect() { emit reconnectRequested(); }
    // The range is ignored when low is not below high.
    Q_INVOKABLE void setDbRange(double low, double high);
    // The range that fits the latest row (see noteRow).
    Q_INVOKABLE void autoDb();

    // The newest max and mean row, for autoDb().
    void noteRow(const float *max_row, const float *mean_row, int bins);
    // Low and high of the dB range for a row: 10 dB steps, room for the peak and for the noise floor.
    static std::pair<double, double> autoDbRange(const std::vector<float> &max_row, const std::vector<float> &mean_row);

    // The socket opened: the settings go out, as a page that has just connected sends them: tune, rate, gain, start.
    void connectionOpened();
    void connectionClosed(bool replaced);
    // The stats of the DSP worker. A new context epoch is the board's own state: frequency and rate show it.
    void reflectContext(const QVariantMap &stats);

signals:
    void infoChanged();
    void freqChanged();
    void stepChanged();
    void rateChanged();
    void gainChanged();
    void runningChanged();
    void reconnectVisibleChanged();
    void dbRangeChanged();
    // setDbRange() got a range with low not below high (or NaN): a text field must show the range again.
    void dbRangeRejected();
    // Any of the above, for a mirror of the whole state.
    void stateChanged();
    void reconnectRequested();

private:
    double clampedMhz(double mhz) const;
    void showFreq(double mhz);
    void showRate(int sps);
    void showRunning(bool running);
    bool offersRate(int sps) const;

    BoardControl &m_board;
    bool m_ready = false;
    QString m_board_name;
    QVariantList m_rates;
    QVariantList m_gains;
    double m_freq_min_mhz = 0;
    double m_freq_max_mhz = 0;
    double m_freq_mhz = 0;
    double m_step_mhz = 20;
    int m_rate = 0;
    QString m_gain = "auto";
    bool m_running = true;
    bool m_reconnect_visible = false;
    double m_db_min = -110;
    double m_db_max = -10;
    int m_last_epoch = -1;
    std::vector<float> m_last_max;
    std::vector<float> m_last_mean;
};
