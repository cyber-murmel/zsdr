// SPDX-License-Identifier: GPL-3.0-or-later
// The axes of the plots and the readout under the cursor, from axis.js and bins.js of web/zsdr-web: the one mapping
// between display bins, fractions of the span and frequency, the tick placement of both axes and the readout texts.
// Bin s of n spans the fractions [s / n, (s + 1) / n) and its centre is the frequency of that bin. No emscripten
// here, so it builds natively and has unit tests.
#pragma once

#include <QList>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantList>

#include "view_span.h"

class FrequencyAxis : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(double centerHz MEMBER m_center_hz NOTIFY changed)
    Q_PROPERTY(double rateHz MEMBER m_rate_hz NOTIFY changed)
    Q_PROPERTY(int bins MEMBER m_bins NOTIFY changed)
    Q_PROPERTY(double viewStart MEMBER m_view_start NOTIFY changed)
    Q_PROPERTY(double viewEnd MEMBER m_view_end NOTIFY changed)
    Q_PROPERTY(double dbMin MEMBER m_db_min NOTIFY changed)
    Q_PROPERTY(double dbMax MEMBER m_db_max NOTIFY changed)
    // Ticks as {fraction, text}: fraction from the left (x) or from the bottom (y) of the plot.
    Q_PROPERTY(QVariantList xTicks READ xTicks NOTIFY changed)
    Q_PROPERTY(QVariantList yTicks READ yTicks NOTIFY changed)
    Q_PROPERTY(QList<double> gridX READ gridX NOTIFY changed)
    Q_PROPERTY(QList<double> gridY READ gridY NOTIFY changed)
    Q_PROPERTY(double lowHz READ lowHz NOTIFY changed)
    Q_PROPERTY(double highHz READ highHz NOTIFY changed)

public:
    explicit FrequencyAxis(QObject *parent = nullptr) : QObject(parent) {}

    // The largest 1, 2 or 5 times a power of ten that gives at least 4 ticks over the span.
    static double pickTickStepHz(double span_hz);
    static QString formatMhz(double freq_hz, int decimals = 3);
    // Frequency at a fraction [0, 1] of the whole display (all bins), and the bin under it.
    static double hzAtFraction(double center_hz, double rate_hz, int bins, double fraction);
    static int binAtFraction(double fraction, int bins);

    double viewStart() const { return m_view_start; }
    double viewEnd() const { return m_view_end; }
    double lowHz() const { return hzAtFraction(m_center_hz, m_rate_hz, m_bins, m_view_start); }
    double highHz() const { return hzAtFraction(m_center_hz, m_rate_hz, m_bins, m_view_end); }
    QVariantList xTicks() const;
    QVariantList yTicks() const;
    QList<double> gridX() const;
    QList<double> gridY() const;

    void setSignal(double center_hz, double rate_hz);
    void setBins(int bins);

    // Frequency under a fraction of the plot, which shows the view; and the same position as a fraction of all bins.
    Q_INVOKABLE double hzAt(double fraction) const;
    Q_INVOKABLE double dataFraction(double fraction) const;
    // The view as the wheel, a drag or a test hook change it (see ViewSpan); fractions of the plot, 0 at the left.
    Q_INVOKABLE void setView(double start, double end);
    Q_INVOKABLE void zoomAt(double fraction, bool zoom_in);
    Q_INVOKABLE void dragView(double start_at_press, double delta_fraction);
    // "<MHz> MHz  <dB> dB  trace <dB> dB" for the spectrum; vertical is 0 at the top. NaN trace: no trace part.
    Q_INVOKABLE QString spectrumReadout(double fraction, double vertical, double trace_db) const;
    // "<MHz> MHz  -<s> s  now <dB> dB" for the waterfall; one row per canvas pixel, age_rows from the top.
    Q_INVOKABLE QString waterfallReadout(double fraction, double age_rows, double row_period_s,
                                         double trace_db) const;

signals:
    void changed();

private:
    void applyView(const ViewSpan &view);
    static int tickDecimals(double step_hz);

    double m_center_hz = 2437e6;
    double m_rate_hz = 1e6;
    int m_bins = 1024;
    double m_view_start = 0;
    double m_view_end = 1;
    double m_db_min = -110;
    double m_db_max = -10;
};
