// SPDX-License-Identifier: GPL-3.0-or-later
#include "controls_model.h"

#include "board_control.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

constexpr double DEFAULT_FREQ_MHZ = 2437;   // Wi-Fi channel 6
constexpr int DEFAULT_RATE_SPS = 1250000;
constexpr double HZ_PER_MHZ = 1e6;
constexpr double AUTO_DB_HEADROOM_DB = 5;
constexpr double AUTO_DB_FLOOR_MARGIN_DB = 10;
constexpr double AUTO_DB_MIN_SPAN_DB = 30;
constexpr double AUTO_DB_ROUND_DB = 10;

struct Preset {
    const char *label;
    double center_mhz;
};

// The presets of bands.js.
constexpr Preset PRESETS[] = {
    {"WiFi 1", 2412}, {"WiFi 6", 2437}, {"WiFi 11", 2462}, {"BLE adv 37", 2402}, {"BLE adv 38", 2426},
    {"BLE adv 39", 2480}, {"802.15.4 ch 15", 2425}, {"802.15.4 ch 26", 2480}, {"Band middle", 2441},
};
constexpr double STEPS_MHZ[] = {1, 5, 20};

QVariantMap entry(const QVariant &value, const QString &text)
{
    return {{"value", value}, {"text", text}};
}

QString rateText(int sps)
{
    return QString::number(sps / 1e6) + " MS/s";
}

QString gainText(const QString &gain)
{
    return gain == "auto" ? gain : gain + " dB";
}

qint64 hzOf(double mhz)
{
    return qRound64(mhz * HZ_PER_MHZ);
}

}   // namespace

ControlsModel::ControlsModel(BoardControl &board, QObject *parent) : QObject(parent), m_board(board)
{
    connect(this, &ControlsModel::freqChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::rateChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::gainChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::runningChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::dbRangeChanged, this, &ControlsModel::stateChanged);
}

QVariantList ControlsModel::presets() const
{
    QVariantList list;
    for (const Preset &preset : PRESETS)
        list.append(entry(preset.center_mhz, preset.label));
    return list;
}

QVariantList ControlsModel::steps() const
{
    QVariantList list;
    for (double step : STEPS_MHZ)
        list.append(entry(step, QString::number(step) + " MHz"));
    return list;
}

void ControlsModel::setStepMhz(double mhz)
{
    if (mhz == m_step_mhz)
        return;
    m_step_mhz = mhz;
    emit stepChanged();
}

bool ControlsModel::offersRate(int sps) const
{
    return std::any_of(m_rates.begin(), m_rates.end(), [sps](const QVariant &rate) {
        return rate.toMap().value("value").toInt() == sps;
    });
}

// Only what the board has is offered; a start value it does not have falls back, as offer_only_what_the_board_has.
void ControlsModel::applyInfo(const QVariantMap &info, int initial_rate)
{
    m_board_name = info.value("board").toString() + " fw " + info.value("fw").toString();
    m_rates.clear();
    for (const QVariant &rate : info.value("rates").toList())
        m_rates.append(entry(rate.toInt(), rateText(rate.toInt())));
    m_gains.clear();
    QStringList gain_names;
    for (const QVariant &gain : info.value("gains").toList()) {
        gain_names.append(gain.toString());
        m_gains.append(entry(gain.toString(), gainText(gain.toString())));
    }
    m_freq_min_mhz = info.value("freq_min_hz").toDouble() / HZ_PER_MHZ;
    m_freq_max_mhz = info.value("freq_max_hz").toDouble() / HZ_PER_MHZ;
    if (!std::isfinite(m_freq_min_mhz) || !std::isfinite(m_freq_max_mhz) || m_freq_min_mhz > m_freq_max_mhz) {
        m_freq_min_mhz = DEFAULT_FREQ_MHZ;   // a bad /info must not make std::clamp undefined
        m_freq_max_mhz = DEFAULT_FREQ_MHZ;
    }
    m_rate = offersRate(initial_rate) ? initial_rate
        : (m_rates.isEmpty() ? DEFAULT_RATE_SPS : m_rates.first().toMap().value("value").toInt());
    m_gain = gain_names.contains("auto") || gain_names.isEmpty() ? QString("auto") : gain_names.first();
    m_freq_mhz = clampedMhz(DEFAULT_FREQ_MHZ);
    m_ready = true;
    emit infoChanged();
    emit freqChanged();
    emit rateChanged();
    emit gainChanged();
}

double ControlsModel::clampedMhz(double mhz) const
{
    return std::clamp(mhz, m_freq_min_mhz, m_freq_max_mhz);
}

void ControlsModel::showFreq(double mhz)
{
    if (mhz == m_freq_mhz)
        return;
    m_freq_mhz = mhz;
    emit freqChanged();
}

void ControlsModel::showRate(int sps)
{
    if (sps == m_rate)
        return;
    m_rate = sps;
    emit rateChanged();
}

void ControlsModel::showRunning(bool running)
{
    if (running == m_running)
        return;
    m_running = running;
    emit runningChanged();
}

// The field shows the clamped value even when it did not change, so that it never keeps a typed value out of range.
void ControlsModel::tuneTo(double mhz)
{
    if (!m_ready || !std::isfinite(mhz))
        return;
    m_freq_mhz = clampedMhz(mhz);
    emit freqChanged();
    m_board.tune(hzOf(m_freq_mhz));
}

void ControlsModel::stepTune(int direction)
{
    tuneTo(m_freq_mhz + direction * m_step_mhz);
}

void ControlsModel::tunePreset(int index)
{
    if (index >= 0 && index < int(std::size(PRESETS)))
        tuneTo(PRESETS[index].center_mhz);
}

void ControlsModel::selectRate(int sps)
{
    if (!m_ready || !offersRate(sps))
        return;
    showRate(sps);
    m_board.setRate(sps);
}

void ControlsModel::selectGain(const QString &gain_db)
{
    if (!m_ready)
        return;
    m_gain = gain_db;
    emit gainChanged();
    m_board.setGain(gain_db);
}

void ControlsModel::setRunning(bool running)
{
    showRunning(running);
    if (running)
        m_board.start();
    else
        m_board.stop();
}

void ControlsModel::toggleRunning()
{
    setRunning(!m_running);
}

void ControlsModel::setDbRange(double low, double high)
{
    if (!(low < high)) {
        emit dbRangeRejected();
        return;
    }
    if (low == m_db_min && high == m_db_max)
        return;
    m_db_min = low;
    m_db_max = high;
    emit dbRangeChanged();
}

void ControlsModel::noteRow(const float *max_row, const float *mean_row, int bins)
{
    m_last_max.assign(max_row, max_row + bins);
    m_last_mean.assign(mean_row, mean_row + bins);
}

namespace {

std::vector<float> finiteValues(const std::vector<float> &row)
{
    std::vector<float> finite;
    std::copy_if(row.begin(), row.end(), std::back_inserter(finite), [](float value) { return std::isfinite(value); });
    return finite;
}

}   // namespace

// A row without a finite value (NaN from a bad frame) gives NaN, which setDbRange() refuses.
std::pair<double, double> ControlsModel::autoDbRange(const std::vector<float> &max_row,
                                                     const std::vector<float> &mean_row)
{
    std::vector<float> sorted_mean = finiteValues(mean_row);
    const std::vector<float> finite_max = finiteValues(max_row);
    if (sorted_mean.empty() || finite_max.empty())
        return {std::nan(""), std::nan("")};
    std::sort(sorted_mean.begin(), sorted_mean.end());
    const double floor_db = sorted_mean[sorted_mean.size() >> 1] - AUTO_DB_FLOOR_MARGIN_DB;
    const double peak_db = *std::max_element(finite_max.begin(), finite_max.end()) + AUTO_DB_HEADROOM_DB;
    const double low = std::floor(floor_db / AUTO_DB_ROUND_DB) * AUTO_DB_ROUND_DB;
    const double high = std::max(std::ceil(peak_db / AUTO_DB_ROUND_DB) * AUTO_DB_ROUND_DB, low + AUTO_DB_MIN_SPAN_DB);
    return {low, high};
}

void ControlsModel::autoDb()
{
    if (m_last_max.empty() || m_last_max.size() != m_last_mean.size())
        return;
    const auto [low, high] = autoDbRange(m_last_max, m_last_mean);
    setDbRange(low, high);
}

void ControlsModel::connectionOpened()
{
    m_reconnect_visible = false;
    emit reconnectVisibleChanged();
    if (!m_ready)
        return;
    m_board.tune(hzOf(m_freq_mhz));
    m_board.setRate(m_rate);
    m_board.setGain(m_gain);
    if (m_running)
        m_board.start();
}

void ControlsModel::connectionClosed(bool replaced)
{
    m_last_epoch = -1;
    m_reconnect_visible = replaced;
    emit reconnectVisibleChanged();
}

void ControlsModel::reflectContext(const QVariantMap &stats)
{
    const int epoch = stats.value("epoch").toInt();
    if (stats.value("contexts").toInt() == 0 || epoch == m_last_epoch)
        return;
    m_last_epoch = epoch;
    showFreq(stats.value("freq_hz").toDouble() / HZ_PER_MHZ);
    const int rate = stats.value("rate_hz").toInt();
    if (offersRate(rate))
        showRate(rate);
}
