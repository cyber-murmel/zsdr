// SPDX-License-Identifier: GPL-3.0-or-later
#include "controls_model.h"

#include "board_control.h"
#include "number_step.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

constexpr double DEFAULT_FREQ_MHZ = 2437;   // Wi-Fi channel 6
constexpr int DEFAULT_RATE_SPS = 1250000;
constexpr double HZ_PER_MHZ = 1e6;
// The dB boxes have no limit of their own; the clamp only keeps a step from an absurd typed value finite.
constexpr double DB_LIMIT_DB = 1e6;
constexpr double AUTO_DB_HEADROOM_DB = 5;
constexpr double AUTO_DB_FLOOR_MARGIN_DB = 10;
constexpr double AUTO_DB_MIN_SPAN_DB = 30;
constexpr double AUTO_DB_ROUND_DB = 10;

struct Preset {
    const char *label;
    double center_mhz;
};

// The frequency presets.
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

// Epochs are 8 bit counters: half of their range behind the other one counts as before it.
bool isEpochBefore(qint64 epoch, qint64 other)
{
    return static_cast<qint8>(static_cast<quint8>(epoch - other)) < 0;
}

}   // namespace

ControlsModel::ControlsModel(BoardControl &board, QObject *parent) : QObject(parent), m_board(board)
{
    connect(&m_board, &BoardControl::acked, this, [this](const QString &, int epoch) { m_acked_epoch = epoch; });
    connect(this, &ControlsModel::freqChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::rateChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::gainChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::runningChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::dbRangeChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::displayChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::reductionChanged, this, &ControlsModel::stateChanged);
    connect(this, &ControlsModel::bandsChanged, this, &ControlsModel::stateChanged);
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

QVariantList ControlsModel::fftSizes() const
{
    QVariantList list;
    for (int size : {256, 512, 1024, 2048, 4096, 8192})
        list.append(entry(size, QString::number(size)));
    return list;
}

QVariantList ControlsModel::windows() const
{
    return {entry(0, "rectangular"), entry(1, "Hann"), entry(2, "Hamming"), entry(3, "Blackman-Harris")};
}

QVariantList ControlsModel::rowsPerSOptions() const
{
    QVariantList list;
    for (int rows : {10, 30, 60, 120})
        list.append(entry(rows, QString::number(rows)));
    return list;
}

QVariantList ControlsModel::reductions() const
{
    return {entry("max", "max"), entry("mean", "mean")};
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
void ControlsModel::applyInfo(const QVariantMap &info, int initial_rate, const HashSettings &hash)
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
    m_default_rate = offersRate(DEFAULT_RATE_SPS) || m_rates.isEmpty()
        ? DEFAULT_RATE_SPS : m_rates.first().toMap().value("value").toInt();
    m_first_gain = gain_names.isEmpty() ? QString("auto") : gain_names.first();
    const int first_rate = m_rates.isEmpty() ? DEFAULT_RATE_SPS : m_rates.first().toMap().value("value").toInt();
    m_rate = offersRate(hash.rate_sps) ? hash.rate_sps : (offersRate(initial_rate) ? initial_rate : first_rate);
    m_gain = offersGain(hash.gain) ? hash.gain : m_first_gain;
    m_freq_mhz = clampedMhz(hash.freq_mhz);
    m_running = hash.running;
    m_db_min = hash.db_min;
    m_db_max = hash.db_max;
    adoptDisplay(hash);
    m_ready = true;
    emit infoChanged();
    emit freqChanged();
    emit rateChanged();
    emit gainChanged();
    emit runningChanged();
    emit dbRangeChanged();
    emit displayChanged();
    emit reductionChanged();
    emit bandsChanged();
}

void ControlsModel::adoptDisplay(const HashSettings &hash)
{
    m_fft_size = hash.fft_size;
    m_window = hash.window;
    m_rows_per_s = hash.rows_per_s;
    m_reduction = hash.reduction;
    m_bands = {hash.wifi, hash.ble, hash.zigbee};
}

HashSettings ControlsModel::hashSettings() const
{
    HashSettings hash;
    hash.freq_mhz = m_freq_mhz;
    hash.rate_sps = m_rate;
    hash.gain = m_gain;
    hash.fft_size = m_fft_size;
    hash.window = m_window;
    hash.reduction = m_reduction;
    hash.rows_per_s = m_rows_per_s;
    hash.db_min = m_db_min;
    hash.db_max = m_db_max;
    hash.wifi = m_bands.wifi;
    hash.ble = m_bands.ble;
    hash.zigbee = m_bands.zigbee;
    hash.running = m_running;
    return hash;
}

bool ControlsModel::offersGain(const QString &gain) const
{
    return m_gains.contains(entry(gain, gainText(gain)));
}

// Each difference goes through the user's path (tune, rate, gain, start or stop, display), as reload_from_hash does:
// the new hash is first made to fit the board (offer_only_what_the_board_has: a rate or gain the board lacks, or none
// in the hash, becomes the default or the first one, a frequency is clamped) and then compared with the state.
void ControlsModel::reloadFromHash(const HashSettings &hash)
{
    if (!m_ready)
        return;
    const double freq_mhz = clampedMhz(hash.freq_mhz);
    const int rate_sps = offersRate(hash.rate_sps) ? hash.rate_sps : m_default_rate;
    const QString gain = offersGain(hash.gain) ? hash.gain : m_first_gain;
    if (freq_mhz != m_freq_mhz)
        tuneTo(freq_mhz);
    if (rate_sps != m_rate)
        selectRate(rate_sps);
    if (gain != m_gain)
        selectGain(gain);
    applyDisplayDifferences(hash);
    setDbRange(hash.db_min, hash.db_max);
    if (hash.running != m_running)
        setRunning(hash.running);
}

void ControlsModel::applyDisplayDifferences(const HashSettings &hash)
{
    selectFftSize(hash.fft_size);
    selectWindow(hash.window);
    selectRowsPerS(hash.rows_per_s);
    selectReduction(hash.reduction);
    setBand("wifi", hash.wifi);
    setBand("ble", hash.ble);
    setBand("zigbee", hash.zigbee);
}

bool ControlsModel::refuse(const QString &what)
{
    emit displayRejected(what);
    return false;
}

bool ControlsModel::selectFftSize(int size)
{
    if (!m_ready)
        return false;   // the hash and the board have not been read: adoptDisplay() would overwrite it
    if (!DisplayLimits::isFftSize(size))
        return refuse(QString("FFT size %1 is not supported").arg(size));
    if (size != m_fft_size) {
        m_fft_size = size;
        emit displayChanged();
    }
    return true;
}

bool ControlsModel::selectWindow(int window)
{
    if (!m_ready)
        return false;
    if (!DisplayLimits::isWindow(window))
        return refuse(QString("window %1 is not supported").arg(window));
    if (window != m_window) {
        m_window = window;
        emit displayChanged();
    }
    return true;
}

bool ControlsModel::selectRowsPerS(int rows)
{
    if (!m_ready)
        return false;
    if (!DisplayLimits::isRowsPerS(rows))
        return refuse(QString("%1 rows per second is not supported").arg(rows));
    if (rows != m_rows_per_s) {
        m_rows_per_s = rows;
        emit displayChanged();
    }
    return true;
}

bool ControlsModel::selectReduction(const QString &name)
{
    if (!m_ready)
        return false;
    if (!DisplayLimits::isReduction(name))
        return refuse(QString("row reduction %1 is not supported").arg(name));
    if (name != m_reduction) {
        m_reduction = name;
        emit reductionChanged();
    }
    return true;
}

bool ControlsModel::setBand(const QString &group, bool enabled)
{
    if (!m_ready)
        return false;
    const std::optional<BandGroup> known = BandGroups::fromName(group);
    if (!known)
        return refuse(QString("band group %1 is not known").arg(group));
    bool &flag = m_bands.of(*known);
    if (flag != enabled) {
        flag = enabled;
        emit bandsChanged();
    }
    return true;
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

double ControlsModel::steppedFreqMhz(double shown_mhz, int direction) const
{
    return NumberStep::stepped(shown_mhz, direction, NumberStep::FREQ_STEP_MHZ, m_freq_min_mhz, m_freq_max_mhz);
}

double ControlsModel::steppedDb(double shown_db, int direction) const
{
    return NumberStep::stepped(shown_db, direction, NumberStep::DB_STEP_DB, -DB_LIMIT_DB, DB_LIMIT_DB);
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
    if (!m_ready)
        return;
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
    if (!m_ready)
        return;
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
    m_last_epoch = -1;   // the new connection numbers its epochs again, and its first context is shown
    m_acked_epoch.reset();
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
    m_reconnect_visible = replaced;
    emit reconnectVisibleChanged();
}

void ControlsModel::reflectContext(const QVariantMap &stats)
{
    const qint64 epoch = stats.value("epoch").toLongLong();
    if (stats.value("contexts").toInt() == 0 || epoch == m_last_epoch)
        return;
    // The context of an earlier step must not undo the later one: the next step would start from it.
    if (m_board.waiting() > 0 || (m_acked_epoch && isEpochBefore(epoch, *m_acked_epoch)))
        return;
    m_last_epoch = epoch;
    showFreq(stats.value("freq_hz").toDouble() / HZ_PER_MHZ);
    const int rate = stats.value("rate_hz").toInt();
    if (offersRate(rate))
        showRate(rate);
}
