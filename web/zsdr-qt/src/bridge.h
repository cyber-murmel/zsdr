// SPDX-License-Identifier: GPL-3.0-or-later
// The meeting point of the JS workers (www/loader.js) and QML. loader.js calls the zsdr_on_* functions of
// bridge.cpp for every worker message; the Bridge turns them into Qt signals and keeps the latest rows. Commands
// for the workers go out through the JS function zsdr_command(target, message) of loader.js.
#pragma once

#include "band_overlay.h"
#include "board_control.h"
#include "controls_model.h"
#include "display_rate.h"
#include "dock_layout.h"
#include "probe_gate.h"
#include "frequency_axis.h"
#include "load_meter.h"
#include "perf_warning.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QQmlEngine>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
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
    Q_PROPERTY(double rowPeriodS READ rowPeriodS NOTIFY rowPeriodChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(QString colormap READ colormap WRITE setColormap NOTIFY colormapChanged)
    Q_PROPERTY(QStringList colormaps READ colormaps CONSTANT)
    Q_PROPERTY(ControlsModel *controls READ controls CONSTANT)
    Q_PROPERTY(FrequencyAxis *axis READ axis CONSTANT)
    Q_PROPERTY(BandOverlay *bands READ bands CONSTANT)
    Q_PROPERTY(DockLayout *dock READ dock CONSTANT)
    // [{text, error}] of the status bar; empty until the first stats message.
    Q_PROPERTY(QVariantList statusFields READ statusFields NOTIFY statusFieldsChanged)
    // Empty, or what the chosen FFT size and Rows/s ask beyond this machine (window.zsdr.qt_perf_warning).
    Q_PROPERTY(QString perfWarning READ perfWarning NOTIFY perfWarningChanged)
    // The text under the cursor ("" when the cursor is not over a plot).
    Q_PROPERTY(QString readout READ readout WRITE setReadout NOTIFY readoutChanged)
    // The title of the band mark under the cursor, or empty (window.zsdr.qt_band_tip).
    Q_PROPERTY(QString bandTip MEMBER m_band_tip WRITE setBandTip NOTIFY bandTipChanged)

public:
    // The one instance; created on first use, which may be before QML or the first worker message.
    static Bridge *instance();
    static Bridge *create(QQmlEngine *, QJSEngine *);

    QString status() const { return m_status; }
    qint64 rows() const { return m_rows; }
    int bins() const { return m_bins; }
    qint64 drawnRows() const { return m_drawn_rows; }
    // Seconds per row, from the rows_per_s the core runs (the spectrum hold decays with it).
    double rowPeriodS() const { return m_row_period_s; }
    bool paused() const { return m_paused; }
    void setPaused(bool paused);
    QString colormap() const { return m_colormap; }
    void setColormap(const QString &name);
    QStringList colormaps() const;
    ControlsModel *controls() { return &m_controls; }
    FrequencyAxis *axis() { return &m_axis; }
    BandOverlay *bands() { return &m_bands; }
    DockLayout *dock() { return &m_dock; }
    QVariantList statusFields() const { return m_status_fields; }
    QString perfWarning() const { return m_perf.text(); }
    QString readout() const { return m_readout; }
    void setReadout(const QString &text);
    void setBandTip(const QString &text);
    // Measures frame interval and draw time of the window (QQuickWindow) from now on.
    Q_INVOKABLE void attachWindow(QObject *window);
    // App > Exit: stops the app of the board and goes back to the list of apps (zsdr_exit_app of loader.js); on the
    // standalone firmware, which has no list, the page starts again.
    Q_INVOKABLE void exitApp();
    // The named, visible items of the window as a JSON array of {name, x, y, width, height} in window pixels (the
    // test hook window.zsdr.qt_layout()).
    QString layoutJson() const;
    // The readouts under the cursor; fraction is from the left of the plot, vertical from its top.
    // Tune to the frequency under a fraction of the plot (rounded to Hz).
    Q_INVOKABLE void tuneAtFraction(double fraction);
    Q_INVOKABLE QString spectrumReadoutAt(double fraction, double vertical) const;
    Q_INVOKABLE QString waterfallReadoutAt(double fraction, double age_rows) const;
    // The waterfall has handed rows to the GPU (window.zsdr.qt_drawn_rows).
    void noteDrawnRows(int count);
    // Something the scene graph could not do (window.zsdr.qt_render_error); GUI thread only.
    void noteRenderError(const QString &message);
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
    // The whole stats message of the DSP worker: "stats" is the core's, the rest is the worker's and the rx worker's.
    void onStats(const QVariantMap &message);
    void onCtl(const QVariantMap &message);
    void onOpen();
    void onClosed(bool replaced);
    // The page came or went from the screen (document.hidden): no frames come while it is hidden.
    void onVisibility(bool hidden);
    // One measurement of the display refresh rate; the best of them counts, a busy loop only measures too slow.
    void onDisplayHz(double hertz);
    void judgePendingProbe();
    // The spectrum cleared its max-hold (window.zsdr.qt_hold_resets counts them).
    void countHoldReset();
    // The highest level of the max-hold (window.zsdr.qt_hold_peak, for the page tests).
    void publishHoldPeak(double peak_db);
    // Time spent in an entry point from JS, for the busy share of the load window.
    void noteWork(double duration_ms) { m_load.noteWork(duration_ms); }
    void onError(const QString &text);
    // /info of the board, and the sample rate loader.js started the workers with.
    void onInfo(const QVariantMap &info, int rate_hz);
    // location.hash changed under the page (a link followed, the address bar edited).
    void onHashChanged();

    // A command object for one worker: target "dsp" or "rx".
    void command(const QString &target, const QJsonObject &message);
    // An op for the board, through the rx worker's socket.
    void sendToBoard(const QJsonObject &message);

signals:
    void statusChanged();
    void rowsChanged();
    void binsChanged();
    void contextChanged();   // a new epoch of the board: frequency or rate changed
    void rowPeriodChanged();
    void pausedChanged();
    void colormapChanged();
    void drawnRowsChanged();
    void statusFieldsChanged();
    void perfWarningChanged();
    void readoutChanged();
    void bandTipChanged();
    void ready(const QVariantMap &settings);
    void configured(const QVariantMap &settings);
    void rowsReceived(int bins, int count);
    void statsReceived(const QVariantMap &stats);
    void ctlReceived(const QVariantMap &message);
    void opened();
    void closed(bool replaced);
    void errorReceived(const QString &text);

private:
    Bridge();
    void setStatus(const QString &text);
    void setBins(int bins);
    void setSettings(const QVariantMap &settings);
    void publishControls();
    HashSettings currentHash() const;
    void writeHash();
    void writeDock();
    void restoreDock();
    void flushHash();
    void sendDisplaySettings();
    bool displayDiffers(const QVariantMap &settings) const;
    void setConnection(const QString &connection);
    void refreshStatusFields();
    void publishMainLoad();
    void publishAxis();
    void updatePerfWarning(const QVariantMap &message);
    void resetPerfWarning();
    void publishPerfWarning(const QString &before);
    double drawnRowsIn(double period_s) const;
    void noteContext(const QVariantMap &stats);
    void syncBands();
    double traceDbAt(double data_fraction) const;

    QString m_status;
    qint64 m_rows = 0;
    qint64 m_drawn_rows = 0;
    int m_bins = 0;
    double m_row_period_s = 1.0 / 60;
    bool m_paused = false;
    bool m_core_ready = false;
    QString m_colormap = QStringLiteral("turbo");
    BoardControl m_board;
    ControlsModel m_controls{m_board};
    std::vector<float> m_max;    // all rows of the latest batch, count * bins
    std::vector<float> m_mean;
    size_t m_newest_row_offset = 0;   // of the newest row in m_max
    int m_newest_row_bins = 0;        // the bins per row of that batch
    bool m_hash_write_queued = false;
    FrequencyAxis m_axis;
    BandOverlay m_bands;
    DockLayout m_dock;
    LoadMeter m_load;
    PerfWarning m_perf;
    double m_last_stats_ms = 0;
    qint64 m_drawn_at_last_stats = 0;
    qint64 m_rows_at_last_stats = 0;
    DisplayRate m_display_rate;   // from the rAF probes
    ProbeGate m_probe_gate;
    bool m_hidden = false;
    std::atomic<double> m_draw_started_ms{0};
    QString m_connection = QStringLiteral("connecting");
    QVariantMap m_last_stats;
    QVariantMap m_main_load;
    QVariantList m_status_fields;
    QString m_readout;
    QString m_band_tip;
    qint64 m_last_epoch = -1;
    QPointer<QQuickWindow> m_window;
};
