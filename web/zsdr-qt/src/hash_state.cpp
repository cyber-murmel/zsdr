// SPDX-License-Identifier: GPL-3.0-or-later
#include "hash_state.h"

#include "colormaps.h"

#include <QList>
#include <QLocale>
#include <QPair>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>
#include <optional>

namespace DisplayLimits {

namespace {
constexpr int FFT_SIZES[] = {256, 512, 1024, 2048, 4096, 8192};
constexpr int WINDOW_COUNT = 4;   // rectangular, Hann, Hamming, Blackman-Harris
}   // namespace

bool isFftSize(int size)
{
    for (int allowed : FFT_SIZES) {
        if (allowed == size)
            return true;
    }
    return false;
}

bool isWindow(int window)
{
    return window >= 0 && window < WINDOW_COUNT;
}

bool isRowsPerS(int rows)
{
    return rows >= 1 && rows <= MAX_ROWS_PER_S;
}

bool isReduction(const QString &name)
{
    return name == "max" || name == "mean";
}

}   // namespace DisplayLimits

namespace {

// is_number of controls.js: not empty, a finite number.
std::optional<double> numberOf(const QString &text)
{
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(value))
        return std::nullopt;
    return value;
}

std::optional<int> integerOf(const QString &text)
{
    const std::optional<double> value = numberOf(text);
    if (!value || *value != std::floor(*value) || std::abs(*value) > 1e9)
        return std::nullopt;
    return int(*value);
}

std::optional<bool> flagOf(const QString &text)
{
    if (text == "0" || text == "1")
        return text == "1";
    return std::nullopt;
}

QString numberText(double value)
{
    return QString::number(value, 'f', QLocale::FloatingPointShortest);
}

struct Reader
{
    QUrlQuery query;

    // The first value of the key, like URLSearchParams.get; empty optional when the key is missing.
    std::optional<QString> text(const char *key) const
    {
        if (!query.hasQueryItem(key))
            return std::nullopt;
        return query.queryItemValue(key, QUrl::FullyDecoded);
    }

    void number(const char *key, double &target) const
    {
        const auto value = text(key) ? numberOf(*text(key)) : std::nullopt;
        if (value)
            target = *value;
    }

    void integer(const char *key, int &target, bool (*valid)(int)) const
    {
        const auto value = text(key) ? integerOf(*text(key)) : std::nullopt;
        if (value && valid(*value))
            target = *value;
    }

    void flag(const char *key, bool &target) const
    {
        const auto value = text(key) ? flagOf(*text(key)) : std::nullopt;
        if (value)
            target = *value;
    }
};

}   // namespace

HashSettings HashSettings::parse(const QString &hash)
{
    const Reader reader{QUrlQuery(hash.startsWith('#') ? hash.mid(1) : hash)};
    HashSettings settings;
    reader.number("freq", settings.freq_mhz);
    reader.integer("rate", settings.rate_sps, [](int sps) { return sps > 0; });
    const std::optional<QString> gain = reader.text("gain");
    if (gain && (*gain == "auto" || numberOf(*gain)))
        settings.gain = *gain;
    reader.integer("fft", settings.fft_size, DisplayLimits::isFftSize);
    reader.integer("window", settings.window, DisplayLimits::isWindow);
    reader.integer("rps", settings.rows_per_s, DisplayLimits::isRowsPerS);
    const std::optional<QString> reduction = reader.text("reduction");
    if (reduction && DisplayLimits::isReduction(*reduction))
        settings.reduction = *reduction;
    reader.number("dbmin", settings.db_min);
    reader.number("dbmax", settings.db_max);
    if (!(settings.db_min < settings.db_max)) {
        settings.db_min = HashSettings().db_min;
        settings.db_max = HashSettings().db_max;
    }
    const std::optional<QString> colormap = reader.text("colormap");
    if (colormap && Colormaps::names().contains(*colormap))
        settings.colormap = *colormap;
    reader.flag("wifi", settings.wifi);
    reader.flag("ble", settings.ble);
    reader.flag("zigbee", settings.zigbee);
    reader.flag("running", settings.running);
    return settings;
}

QString HashSettings::format() const
{
    const auto flag = [](bool on) { return QString(on ? "1" : "0"); };
    const QList<QPair<QString, QString>> items = {
        {"freq", numberText(freq_mhz)}, {"rate", rate_sps > 0 ? QString::number(rate_sps) : QString()},
        {"gain", gain}, {"fft", QString::number(fft_size)}, {"window", QString::number(window)},
        {"reduction", reduction}, {"rps", QString::number(rows_per_s)}, {"dbmin", numberText(db_min)},
        {"dbmax", numberText(db_max)}, {"colormap", colormap}, {"wifi", flag(wifi)}, {"ble", flag(ble)},
        {"zigbee", flag(zigbee)}, {"running", flag(running)},
    };
    QStringList parts;
    for (const auto &[key, value] : items)
        parts.append(key + "=" + QString::fromLatin1(QUrl::toPercentEncoding(value)));
    return parts.join('&');
}
