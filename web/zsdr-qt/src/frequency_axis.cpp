// SPDX-License-Identifier: GPL-3.0-or-later
#include "frequency_axis.h"

#include <QVariantMap>

#include <algorithm>
#include <cmath>

namespace {

constexpr int TARGET_TICKS = 8;
constexpr int DB_TICK_STEP = 10;
constexpr int MAX_DECIMALS = 6;

QVariantMap tick(double fraction, const QString &text)
{
    return QVariantMap{{"fraction", fraction}, {"text", text}};
}

QString traceText(const QString &label, double trace_db)
{
    return std::isnan(trace_db) ? QString() : QStringLiteral("  %1 %2 dB").arg(label).arg(trace_db, 0, 'f', 1);
}

}   // namespace

double FrequencyAxis::pickTickStepHz(double span_hz)
{
    const double raw_hz = span_hz / TARGET_TICKS;
    const double decade_hz = std::pow(10.0, std::floor(std::log10(raw_hz)));
    for (const double multiple : {1.0, 2.0, 5.0, 10.0}) {
        if (multiple * decade_hz >= raw_hz)
            return multiple * decade_hz;
    }
    return 10 * decade_hz;
}

QString FrequencyAxis::formatMhz(double freq_hz, int decimals)
{
    return QString::number(freq_hz / 1e6, 'f', decimals);
}

double FrequencyAxis::hzAtFraction(double center_hz, double rate_hz, int bins, double fraction)
{
    return center_hz + (fraction * bins - bins / 2.0 - 0.5) * rate_hz / bins;
}

int FrequencyAxis::binAtFraction(double fraction, int bins)
{
    return std::clamp(int(std::floor(fraction * bins)), 0, bins - 1);
}

void FrequencyAxis::setSignal(double center_hz, double rate_hz)
{
    m_center_hz = center_hz;
    m_rate_hz = rate_hz;
    emit changed();
}

void FrequencyAxis::setBins(int bins)
{
    if (bins <= 0 || bins == m_bins)
        return;
    m_bins = bins;
    emit changed();
}

int FrequencyAxis::tickDecimals(double step_hz)
{
    return std::clamp(int(std::ceil(-std::log10(step_hz / 1e6))), 0, MAX_DECIMALS);
}

QVariantList FrequencyAxis::xTicks() const
{
    const double low_hz = lowHz();
    const double span_hz = highHz() - low_hz;
    QVariantList ticks;
    if (!(span_hz > 0))
        return ticks;
    const double step_hz = pickTickStepHz(span_hz);
    const int decimals = tickDecimals(step_hz);
    for (double tick_hz = std::ceil(low_hz / step_hz) * step_hz; tick_hz <= low_hz + span_hz; tick_hz += step_hz)
        ticks.append(tick((tick_hz - low_hz) / span_hz, formatMhz(tick_hz, decimals)));
    return ticks;
}

QVariantList FrequencyAxis::yTicks() const
{
    QVariantList ticks;
    if (!(m_db_max > m_db_min))
        return ticks;
    const double first_db = std::ceil(m_db_min / DB_TICK_STEP) * DB_TICK_STEP;
    for (double tick_db = first_db; tick_db <= m_db_max; tick_db += DB_TICK_STEP)
        ticks.append(tick((tick_db - m_db_min) / (m_db_max - m_db_min), QString::number(tick_db, 'f', 0)));
    return ticks;
}

QList<double> FrequencyAxis::gridX() const
{
    QList<double> fractions;
    for (const QVariant &entry : xTicks())
        fractions.append(entry.toMap().value("fraction").toDouble());
    return fractions;
}

QList<double> FrequencyAxis::gridY() const
{
    QList<double> fractions;
    for (const QVariant &entry : yTicks())
        fractions.append(entry.toMap().value("fraction").toDouble());
    return fractions;
}

double FrequencyAxis::hzAt(double fraction) const
{
    return lowHz() + fraction * (highHz() - lowHz());
}

double FrequencyAxis::dataFraction(double fraction) const
{
    return ViewSpan{m_view_start, m_view_end}.dataFraction(fraction);
}

void FrequencyAxis::applyView(const ViewSpan &view)
{
    if (!std::isfinite(view.start) || !std::isfinite(view.end) || view == ViewSpan{m_view_start, m_view_end})
        return;
    m_view_start = view.start;
    m_view_end = view.end;
    emit changed();
}

void FrequencyAxis::setView(double start, double end)
{
    if (std::isfinite(start) && std::isfinite(end))
        applyView(ViewSpan::clamped(start, end));
}

void FrequencyAxis::zoomAt(double fraction, bool zoom_in)
{
    applyView(ViewSpan{m_view_start, m_view_end}.zoomedAt(std::clamp(fraction, 0.0, 1.0), zoom_in));
}

void FrequencyAxis::dragView(double start_at_press, double delta_fraction)
{
    applyView(ViewSpan{m_view_start, m_view_end}.draggedFrom(start_at_press, delta_fraction));
}

QString FrequencyAxis::spectrumReadout(double fraction, double vertical, double trace_db) const
{
    const double cursor_db = m_db_max - vertical * (m_db_max - m_db_min);
    return QStringLiteral("%1 MHz  %2 dB").arg(formatMhz(hzAt(fraction), 4)).arg(cursor_db, 0, 'f', 1)
        + traceText(QStringLiteral("trace"), trace_db);
}

QString FrequencyAxis::waterfallReadout(double fraction, double age_rows, double row_period_s, double trace_db) const
{
    return QStringLiteral("%1 MHz  -%2 s").arg(formatMhz(hzAt(fraction), 4)).arg(age_rows * row_period_s, 0, 'f', 2)
        + traceText(QStringLiteral("now"), trace_db);
}
