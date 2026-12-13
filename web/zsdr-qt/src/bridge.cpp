// SPDX-License-Identifier: GPL-3.0-or-later
#include "bridge.h"

#include <emscripten.h>
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include "colormaps.h"
#include "hash_state.h"
#include "status_fields.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using emscripten::val;

namespace {

QVariantMap toVariantMap(const val &object)
{
    const std::string json = val::global("JSON").call<std::string>("stringify", object);
    return QJsonDocument::fromJson(QByteArray::fromStdString(json)).object().toVariantMap();
}

// window.zsdr is the page's test hook; the qt_* fields say what arrived in C++.
val hook()
{
    return val::global("zsdr");
}

HashSettings hashOfLocation()
{
    return HashSettings::parse(QString::fromStdString(val::global("location")["hash"].as<std::string>()));
}

// Copy a Float32Array into C++ memory with one typed-array set() (a memcpy in the engine), into a buffer that is
// reused as long as the batch size does not change, so there is no allocation and no JS-side element loop.
void copyFloats(const val &source, std::vector<float> &target)
{
    const size_t count = source["length"].as<size_t>();
    target.resize(count);
    val(emscripten::typed_memory_view(count, target.data())).call<void>("set", source);
}

val toVal(const QVariantMap &map)
{
    val object = val::object();
    for (auto entry = map.constBegin(); entry != map.constEnd(); ++entry)
        object.set(entry.key().toStdString(), entry.value().toDouble());
    return object;
}

constexpr int DISPLAY_PROBE_GAPS = 30;
constexpr int DISPLAY_PROBE_MIN_GAPS = 5;
constexpr int DISPLAY_PROBE_MAX_MS = 4000;
constexpr int DISPLAY_PROBE_EVERY_MS = 20000;
constexpr int DISPLAY_PROBE_RETRY_MS = 2000;

}   // namespace

// The display refresh rate: the median gap of requestAnimationFrame callbacks (the hook of the page has no other
// source). A busy main loop only makes the gaps longer, so DisplayRate keeps the best of the last probes. Probes are
// repeated when the page is shown again and every DISPLAY_PROBE_EVERY_MS; one runs at a time and ends after
// max_ms at the latest (a stalled loop or a hidden tab gives too few gaps: no report, the rate stays as it was).
// Visibility changes go to the bridge from here too. The first probe is started by zsdr_probe_display_now().
EM_JS(void, zsdr_install_display_probe, (int gaps_wanted, int min_gaps, int max_ms, int every_ms), {
    let probing = false;
    const probe = () => {
        if (probing)
            return;
        probing = true;
        const gaps = [];
        let last = 0;
        let finished = false;
        const finish = () => {
            if (finished)
                return;
            finished = true;
            probing = false;
            clearTimeout(deadline);
            if (gaps.length >= min_gaps)
                Module.zsdr_on_display_hz(1000 / gaps.sort((a, b) => a - b)[gaps.length >> 1]);
        };
        const deadline = setTimeout(finish, max_ms);
        const step = (now) => {
            if (finished)
                return;
            if (last && now - last < 200)
                gaps.push(now - last);
            last = now;
            if (gaps.length < gaps_wanted)
                requestAnimationFrame(step);
            else
                finish();
        };
        requestAnimationFrame(step);
    };
    document.addEventListener("visibilitychange", () => {
        Module.zsdr_on_visibility(document.hidden);
        if (!document.hidden)
            probe();
    });
    setInterval(() => { if (!document.hidden) probe(); }, every_ms);
    Module.zsdr_probe_display = probe;
});

// The first probe runs once the window has swapped a frame, not while QML loads.
EM_JS(void, zsdr_probe_display_now, (), { Module.zsdr_probe_display(); });

Bridge::Bridge()
{
    connect(&m_axis, &FrequencyAxis::changed, this, [this] { m_bands.setSpan(m_axis.lowHz(), m_axis.highHz()); });
    connect(&m_axis, &FrequencyAxis::changed, this, &Bridge::publishAxis);
    connect(&m_controls, &ControlsModel::bandsChanged, this, &Bridge::syncBands);
    m_load.startTimer();
    m_hidden = val::global("document")["hidden"].as<bool>();
    zsdr_install_display_probe(DISPLAY_PROBE_GAPS, DISPLAY_PROBE_MIN_GAPS, DISPLAY_PROBE_MAX_MS,
                               DISPLAY_PROBE_EVERY_MS);
    connect(&m_board, &BoardControl::send, this, &Bridge::sendToBoard);
    connect(&m_board, &BoardControl::refused, this,
            [this](const QString &, const QString &reason) { onError(QStringLiteral("board: ") + reason); });
    connect(&m_controls, &ControlsModel::reconnectRequested, this,
            [this] { command("rx", QJsonObject{{"cmd", "connect"}}); });
    connect(&m_controls, &ControlsModel::stateChanged, this, &Bridge::publishControls);
    connect(&m_controls, &ControlsModel::infoChanged, this, &Bridge::publishControls);
    connect(&m_controls, &ControlsModel::reconnectVisibleChanged, this, &Bridge::publishControls);
    connect(&m_controls, &ControlsModel::stateChanged, this, &Bridge::writeHash);
    connect(&m_controls, &ControlsModel::displayChanged, this, &Bridge::sendDisplaySettings);
    connect(&m_controls, &ControlsModel::displayRejected, this,
            [this](const QString &what) { onError(QStringLiteral("refused: ") + what); });
    connect(this, &Bridge::colormapChanged, this, &Bridge::writeHash);
    connect(&m_dock, &DockLayout::layoutChanged, this, &Bridge::writeDock);
}

QStringList Bridge::colormaps() const
{
    return Colormaps::names();
}

// The hash is read and written here, through emscripten::val, and not in loader.js: the checks of the values are
// C++ (HashSettings), so loader.js stays a relay of messages. history.replaceState does not fire hashchange.
HashSettings Bridge::currentHash() const
{
    HashSettings hash = m_controls.hashSettings();
    hash.colormap = m_colormap;
    return hash;
}

// One write per event: applyInfo() or a followed hash changes many controls, and a browser limits history.replaceState
// (Firefox 200 and Safari 100 calls per 10 s, then a SecurityError), so the writes of one event are merged into one.
void Bridge::writeHash()
{
    if (m_hash_write_queued)
        return;
    m_hash_write_queued = true;
    QTimer::singleShot(0, this, &Bridge::flushHash);
}

void Bridge::flushHash()
{
    m_hash_write_queued = false;
    if (!m_controls.isReady())
        return;   // the hash of the link must reach applyInfo() unchanged
    // zsdr_replace_hash of loader.js catches the refusal of a browser that limits the calls.
    val::global("zsdr_replace_hash")("#" + currentHash().format().toStdString());
}

// The dock layout is kept in the localStorage of the browser, apart from the hash: it is a personal preference, not
// part of a link. loader.js does the access: a browser that refuses the storage must not throw into the Qt event loop.
void Bridge::writeDock()
{
    val::global("zsdr_dock_save")(m_dock.format().toStdString());
}

void Bridge::restoreDock()
{
    m_dock.restore(QString::fromStdString(val::global("zsdr_dock_load")().as<std::string>()));
}

// The core runs what the settings of the page say. Before its "ready" it has not been initialised: a configure
// would arrive ahead of the init, and onReady() sends what differs.
void Bridge::sendDisplaySettings()
{
    if (!m_core_ready)
        return;
    command("dsp", QJsonObject{{"cmd", "configure"}, {"settings", QJsonObject{
        {"fft_size", m_controls.fftSize()}, {"window", m_controls.window()},
        {"rows_per_s", m_controls.rowsPerS()}}}});
}

bool Bridge::displayDiffers(const QVariantMap &settings) const
{
    return settings.value("fft_size").toInt() != m_controls.fftSize()
        || settings.value("window").toInt() != m_controls.window()
        || settings.value("rows_per_s").toInt() != m_controls.rowsPerS();
}

namespace {

// The "value" of every {value, text} option of a control, as a JS array.
template <typename T, typename Convert>
val optionValues(const QVariantList &options, Convert convert)
{
    std::vector<T> values;
    for (const QVariant &option : options)
        values.push_back(convert(option.toMap().value("value")));
    return val::array(values);
}

}   // namespace

// The controls as window.zsdr.qt_* fields, for the browser tests.
void Bridge::publishControls()
{
    val zsdr = hook();
    zsdr.set("qt_freq_mhz", m_controls.freqMhz());
    zsdr.set("qt_rate", m_controls.rate());
    zsdr.set("qt_gain", m_controls.gain().toStdString());
    zsdr.set("qt_running", m_controls.isRunning());
    zsdr.set("qt_db_min", m_controls.dbMin());
    zsdr.set("qt_db_max", m_controls.dbMax());
    zsdr.set("qt_fft_size", m_controls.fftSize());
    zsdr.set("qt_window", m_controls.window());
    zsdr.set("qt_rows_per_s", m_controls.rowsPerS());
    zsdr.set("qt_reduction", m_controls.reduction().toStdString());
    zsdr.set("qt_band_wifi", m_controls.bandWifi());
    zsdr.set("qt_band_ble", m_controls.bandBle());
    zsdr.set("qt_band_zigbee", m_controls.bandZigbee());
    zsdr.set("qt_reconnect_visible", m_controls.reconnectVisible());
    zsdr.set("qt_board_name", m_controls.boardName().toStdString());
    zsdr.set("qt_rates", optionValues<int>(m_controls.rates(), [](const QVariant &v) { return v.toInt(); }));
    zsdr.set("qt_gains", optionValues<std::string>(m_controls.gains(),
                                                   [](const QVariant &v) { return v.toString().toStdString(); }));
}

Bridge *Bridge::instance()
{
    static Bridge bridge;
    return &bridge;
}

Bridge *Bridge::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

void Bridge::setStatus(const QString &text)
{
    if (text == m_status)
        return;
    m_status = text;
    hook().set("qt_status", text.toStdString());
    emit statusChanged();
}

void Bridge::command(const QString &target, const QJsonObject &message)
{
    const QByteArray json = QJsonDocument(message).toJson(QJsonDocument::Compact);
    val parsed = val::global("JSON").call<val>("parse", std::string(json.constData(), json.size()));
    val::global("zsdr_command")(target.toStdString(), parsed);
}

void Bridge::exitApp()
{
    val::global("zsdr_exit_app")();
}

void Bridge::sendToBoard(const QJsonObject &message)
{
    command("rx", QJsonObject{{"cmd", "send"}, {"message", message}});
}

void Bridge::onReady(const QVariantMap &settings)
{
    setSettings(settings);
    m_core_ready = true;
    emit ready(settings);   // loader.js has asked the rx worker to connect
    if (displayDiffers(settings))   // the worker started with the defaults, the hash names other settings
        sendDisplaySettings();
}

void Bridge::onConfigured(const QVariantMap &settings)
{
    setSettings(settings);
    emit configured(settings);
}

void Bridge::setSettings(const QVariantMap &settings)
{
    setBins(settings.value("fft_size").toInt());
    const double rows_per_s = settings.value("rows_per_s").toDouble();
    if (rows_per_s > 0 && 1 / rows_per_s != m_row_period_s) {
        m_row_period_s = 1 / rows_per_s;
        emit rowPeriodChanged();
    }
}

void Bridge::setBins(int bins)
{
    if (bins <= 0 || bins == m_bins)
        return;
    m_bins = bins;
    m_axis.setBins(bins);
    emit binsChanged();
}

void Bridge::onInfo(const QVariantMap &info, int rate_hz)
{
    const HashSettings hash = hashOfLocation();
    setColormap(hash.colormap);
    m_controls.applyInfo(info, rate_hz, hash);
    m_axis.setSignal(m_controls.freqMhz() * 1e6, m_controls.rate());
    writeHash();
}

void Bridge::onHashChanged()
{
    const HashSettings hash = hashOfLocation();
    setColormap(hash.colormap);
    m_controls.reloadFromHash(hash);
}

void Bridge::onRows(int bins, int count)
{
    m_rows += count;
    val zsdr = hook();
    zsdr.set("qt_rows", double(m_rows));
    zsdr.set("qt_bins", bins);
    const size_t newest_first = size_t(count - 1) * bins;
    m_newest_row_offset = newest_first;
    m_newest_row_bins = bins;
    const float *newest = m_max.data() + newest_first;
    m_controls.noteRow(newest, m_mean.data() + newest_first, bins);
    zsdr.set("qt_peak_bin", int(std::max_element(newest, newest + bins) - newest));
    emit rowsReceived(bins, count);
    emit rowsChanged();
}

void Bridge::noteDrawnRows(int count)
{
    if (count == 0)
        return;
    m_drawn_rows += count;
    hook().set("qt_drawn_rows", double(m_drawn_rows));
    emit drawnRowsChanged();
}

// The display freezes (the plots take no rows) while the stream goes on.
void Bridge::setPaused(bool paused)
{
    if (paused == m_paused)
        return;
    m_paused = paused;
    hook().set("qt_paused", paused);
    emit pausedChanged();
}

void Bridge::setColormap(const QString &name)
{
    if (name == m_colormap)
        return;
    m_colormap = name;
    hook().set("qt_colormap", name.toStdString());
    emit colormapChanged();
}

void Bridge::noteRenderError(const QString &message)
{
    hook().set("qt_render_error", message.toStdString());
}

void Bridge::onStats(const QVariantMap &message)
{
    m_last_stats = message;
    m_main_load = m_load.take();
    judgePendingProbe();
    publishMainLoad();
    updatePerfWarning(message);
    refreshStatusFields();
    noteContext(message.value("stats").toMap());
    emit statsReceived(message);
    m_controls.reflectContext(message.value("stats").toMap());
}

void Bridge::onCtl(const QVariantMap &message)
{
    emit ctlReceived(message);
    m_board.handleMessage(message);
}

// The board's own context is the truth: a new epoch updates the axis.
void Bridge::noteContext(const QVariantMap &stats)
{
    const qint64 epoch = stats.value("epoch").toLongLong();
    if (stats.value("contexts").toInt() == 0 || epoch == m_last_epoch)
        return;
    m_last_epoch = epoch;
    m_axis.setSignal(stats.value("freq_hz").toDouble(), stats.value("rate_hz").toDouble());
    emit contextChanged();
}

void Bridge::countHoldReset()
{
    hook().set("qt_hold_resets", hook()["qt_hold_resets"].as<int>() + 1);
}

void Bridge::publishHoldPeak(double peak_db)
{
    hook().set("qt_hold_peak", peak_db);
}

void Bridge::setConnection(const QString &connection)
{
    m_connection = connection;
    refreshStatusFields();
}

void Bridge::refreshStatusFields()
{
    m_status_fields = StatusFields::build(m_connection, m_last_stats, m_main_load);
    hook().set("qt_status_fields", StatusFields::texts(m_status_fields).join("|").toStdString());
    emit statusFieldsChanged();
}

// The rows drawn in the period; window.zsdr.perf_draw_cap (rows/s, a test hook) caps them, as a machine that draws
// that many rows at most would.
double Bridge::drawnRowsIn(double period_s) const
{
    const double drawn = double(m_drawn_rows - m_drawn_at_last_stats);
    const val cap = hook()["perf_draw_cap"];
    if (cap.isNumber() && cap.as<double>() > 0)
        return std::min(drawn, cap.as<double>() * period_s);
    return drawn;
}

void Bridge::updatePerfWarning(const QVariantMap &message)
{
    const double now_ms = m_load.nowMs();
    const double period_s = (now_ms - m_last_stats_ms) / 1e3;
    const bool active = message.value("open").toBool() && m_controls.isRunning() && !m_paused && !m_hidden;
    const PerfWarning::Settings settings{m_controls.fftSize(), m_controls.rowsPerS(), active, m_display_rate.hz()};
    const PerfWarning::Period period{period_s, double(m_rows - m_rows_at_last_stats), drawnRowsIn(period_s),
                                     m_main_load.value("frame_mean_ms").toDouble()};
    const QString before = m_perf.text();
    m_perf.note(settings, period);
    m_last_stats_ms = now_ms;
    m_rows_at_last_stats = m_rows;
    m_drawn_at_last_stats = m_drawn_rows;
    publishPerfWarning(before);
}

void Bridge::resetPerfWarning()
{
    const QString before = m_perf.text();
    m_perf.reset();
    publishPerfWarning(before);
}

void Bridge::publishPerfWarning(const QString &before)
{
    hook().set("qt_perf_warning", m_perf.text().toStdString());
    if (m_perf.text() != before)
        emit perfWarningChanged();
}

void Bridge::onVisibility(bool hidden)
{
    m_hidden = hidden;
    m_load.forgetFrameMark();
    m_load.take();   // the window up to now is the other state's: a hidden tab has no draws and throttled timers
    m_probe_gate.clear();
    resetPerfWarning();
}

// A probe is judged on a load window after it, see ProbeGate.
void Bridge::onDisplayHz(double hertz)
{
    m_probe_gate.noteProbe(hertz);
}

void Bridge::judgePendingProbe()
{
    const double probe_hz = m_probe_gate.noteWindow(m_main_load.value("frames").toInt());
    if (probe_hz <= 0)
        return;
    m_display_rate.note(probe_hz, m_main_load.value("busy_share").toDouble());
    hook().set("qt_display_hz", m_display_rate.hz());
    // A busy probe is not taken while no rate is known (the start of the page is busy): measure again soon, not
    // only at the next DISPLAY_PROBE_EVERY_MS, as the warning assumes a rate until then.
    if (m_display_rate.hz() <= 0)
        QTimer::singleShot(DISPLAY_PROBE_RETRY_MS, this, [] { zsdr_probe_display_now(); });
}

// window.zsdr.load.main: timer lateness, frame interval and draw time, one report per stats message.
void Bridge::publishMainLoad()
{
    val load = hook()["load"];
    if (load.isNull() || load.isUndefined()) {
        load = val::object();
        hook().set("load", load);
    }
    load.set("main", toVal(m_main_load));
}

void Bridge::publishAxis()
{
    val zsdr = hook();
    zsdr.set("qt_x_ticks", StatusFields::texts(m_axis.xTicks()).join(",").toStdString());
    zsdr.set("qt_y_ticks", StatusFields::texts(m_axis.yTicks()).join(",").toStdString());
    zsdr.set("qt_view", QStringLiteral("%1,%2").arg(m_axis.viewStart(), 0, 'g', 10).arg(m_axis.viewEnd(), 0, 'g', 10)
                            .toStdString());
}

void Bridge::syncBands()
{
    m_bands.setEnabled("wifi", m_controls.bandWifi());
    m_bands.setEnabled("ble", m_controls.bandBle());
    m_bands.setEnabled("zigbee", m_controls.bandZigbee());
}

// The items of the scene by their visual parent: QObject children do not follow it in QML.
static void collectNamedItems(const QQuickItem *parent, QJsonArray &items)
{
    for (const QQuickItem *item : parent->childItems()) {
        if (!item->objectName().isEmpty() && item->isVisible()) {
            const QRectF box = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
            items.append(QJsonObject{{"name", item->objectName()}, {"x", box.x()}, {"y", box.y()},
                                     {"width", box.width()}, {"height", box.height()}});
        }
        collectNamedItems(item, items);
    }
}

QString Bridge::layoutJson() const
{
    QJsonArray items;
    if (m_window)
        collectNamedItems(m_window->contentItem(), items);
    return QString::fromUtf8(QJsonDocument(items).toJson(QJsonDocument::Compact));
}

void Bridge::attachWindow(QObject *window)
{
    QQuickWindow *quick_window = qobject_cast<QQuickWindow *>(window);
    if (!quick_window)
        return;
    m_window = quick_window;
    restoreDock();
    connect(quick_window, &QQuickWindow::beforeSynchronizing, this,
            [this] { m_draw_started_ms = m_load.nowMs(); }, Qt::DirectConnection);
    connect(quick_window, &QQuickWindow::afterRendering, this,
            [this] { m_load.endDraw(m_draw_started_ms, m_load.nowMs()); }, Qt::DirectConnection);
    connect(quick_window, &QQuickWindow::frameSwapped, this, [this] { m_load.beginFrame(m_load.nowMs()); },
            Qt::DirectConnection);
    // The page draws on every requestAnimationFrame, so load.main.frame_* is the display interval. The scene graph
    // renders only what an item has changed; asking for the next frame after each swap keeps that interval the
    // same also while paused or stopped (at the price of rendering at the display rate all the time).
    connect(quick_window, &QQuickWindow::frameSwapped, quick_window, &QQuickWindow::update);
    connect(quick_window, &QQuickWindow::frameSwapped, this, [] { zsdr_probe_display_now(); },
            Qt::SingleShotConnection);
    // A window that moves to another monitor may have another refresh rate: measure again. Qt for wasm has one
    // canvas and may never emit this; then a reload measures again (see DisplayRate).
    connect(quick_window, &QWindow::screenChanged, this, [this] {
        m_display_rate.reset();
        m_probe_gate.clear();
        hook().set("qt_display_hz", 0);
        zsdr_probe_display_now();
    });
}

double Bridge::traceDbAt(double data_fraction) const
{
    // After an FFT size change the last batch still has the old size, until the first rows of the new size arrive.
    if (m_bins <= 0 || m_newest_row_bins != m_bins || m_max.size() < m_newest_row_offset + size_t(m_bins))
        return std::nan("");
    return m_max[m_newest_row_offset + FrequencyAxis::binAtFraction(data_fraction, m_bins)];
}

void Bridge::tuneAtFraction(double fraction)
{
    m_controls.tuneTo(std::round(m_axis.hzAt(fraction)) / 1e6);
}

QString Bridge::spectrumReadoutAt(double fraction, double vertical) const
{
    return m_axis.spectrumReadout(fraction, vertical, traceDbAt(m_axis.dataFraction(fraction)));
}

QString Bridge::waterfallReadoutAt(double fraction, double age_rows) const
{
    return m_axis.waterfallReadout(fraction, age_rows, m_row_period_s, traceDbAt(m_axis.dataFraction(fraction)));
}

void Bridge::setReadout(const QString &text)
{
    if (text == m_readout)
        return;
    m_readout = text;
    hook().set("qt_readout", text.toStdString());
    emit readoutChanged();
}

void Bridge::setBandTip(const QString &text)
{
    if (text == m_band_tip)
        return;
    m_band_tip = text;
    hook().set("qt_band_tip", text.toStdString());
    emit bandTipChanged();
}

void Bridge::onOpen()
{
    setConnection("open");
    setStatus("");   // an open socket clears the message of the last error
    m_board.setOpen(true);
    resetPerfWarning();
    // The worker keeps posting the stats of the old connection while the socket is closed: only an open forgets
    // their epoch, the new connection's first context is shown even when it carries the same number.
    m_last_epoch = -1;
    emit opened();
    m_controls.connectionOpened();
}

void Bridge::onClosed(bool replaced)
{
    m_board.setOpen(false);
    resetPerfWarning();
    setConnection(replaced ? "replaced by another client" : "closed, retrying");
    m_controls.connectionClosed(replaced);
    emit closed(replaced);
}

void Bridge::onError(const QString &text)
{
    setStatus(text);
    emit errorReceived(text);
}

namespace {

// The max and mean Float32Arrays are copied once each, per batch: 2 * count * bins * 4 bytes, for example 480 KB
// per second at 1024 bins and 60 rows/s. The structured clone of postMessage has copied them once already when
// they crossed from the DSP worker, so this is the second and last copy before Qt owns them. The time of the
// copies adds up in window.zsdr.qt_copy_ms. A batch of another size than the settings (rows of the old size still
// in flight) or of inconsistent arrays is dropped before it can touch the buffers.
bool rowsFitSettings(const Bridge &bridge, const val &max, const val &mean, int bins, int count)
{
    if (bins <= 0 || count <= 0 || bins != bridge.bins())
        return false;
    const size_t expected_floats = size_t(count) * size_t(bins);
    return max["length"].as<size_t>() == expected_floats && mean["length"].as<size_t>() == expected_floats;
}

// Adds the time of the entry point to the work of the main loop, see LoadMeter::noteWork.
class WorkTimer
{
public:
    WorkTimer() : m_start_ms(emscripten_get_now()) {}
    ~WorkTimer() { Bridge::instance()->noteWork(emscripten_get_now() - m_start_ms); }

private:
    double m_start_ms;
};

void zsdr_on_rows(const val &max, const val &mean, int bins, int count)
{
    const WorkTimer work;
    Bridge *bridge = Bridge::instance();
    if (!rowsFitSettings(*bridge, max, mean, bins, count))
        return;
    const double start_ms = emscripten_get_now();
    copyFloats(max, bridge->maxBuffer());
    copyFloats(mean, bridge->meanBuffer());
    hook().set("qt_copy_ms", hook()["qt_copy_ms"].as<double>() + emscripten_get_now() - start_ms);
    bridge->onRows(bins, count);
}

void zsdr_on_ready(const val &settings)
{
    const WorkTimer work;
    Bridge::instance()->onReady(toVariantMap(settings));
}

void zsdr_on_configured(const val &settings)
{
    const WorkTimer work;
    Bridge::instance()->onConfigured(toVariantMap(settings));
}

void zsdr_on_info(const val &info, int rate_hz)
{
    const WorkTimer work;
    Bridge::instance()->onInfo(toVariantMap(info), rate_hz);
}

void zsdr_on_stats(const val &message)
{
    const WorkTimer work;
    Bridge::instance()->onStats(toVariantMap(message));
}

void zsdr_on_ctl(const val &message)
{
    const WorkTimer work;
    Bridge::instance()->onCtl(toVariantMap(message));
}

void zsdr_on_open()
{
    const WorkTimer work;
    Bridge::instance()->onOpen();
}

void zsdr_on_closed(bool replaced)
{
    const WorkTimer work;
    Bridge::instance()->onClosed(replaced);
}

std::string zsdr_layout() { return Bridge::instance()->layoutJson().toStdString(); }
void zsdr_on_visibility(bool hidden) { Bridge::instance()->onVisibility(hidden); }
void zsdr_on_display_hz(double hertz) { Bridge::instance()->onDisplayHz(hertz); }
void zsdr_on_error(const std::string &text) { Bridge::instance()->onError(QString::fromStdString(text)); }

// The test hooks of window.zsdr that set a control, as the control would.
void zsdr_set_freq_mhz(double mhz) { Bridge::instance()->controls()->tuneTo(mhz); }
void zsdr_select_rate(int sps) { Bridge::instance()->controls()->selectRate(sps); }
void zsdr_select_gain(const std::string &db) { Bridge::instance()->controls()->selectGain(QString::fromStdString(db)); }
void zsdr_reconnect() { Bridge::instance()->controls()->reconnect(); }
void zsdr_set_running(bool running) { Bridge::instance()->controls()->setRunning(running); }
void zsdr_set_view(double start, double end) { Bridge::instance()->axis()->setView(start, end); }
void zsdr_set_db(double low, double high) { Bridge::instance()->controls()->setDbRange(low, high); }
void zsdr_on_hash_changed() { Bridge::instance()->onHashChanged(); }
void zsdr_select_fft_size(int size) { Bridge::instance()->controls()->selectFftSize(size); }
void zsdr_select_window(int window) { Bridge::instance()->controls()->selectWindow(window); }
void zsdr_select_rows_per_s(int rows) { Bridge::instance()->controls()->selectRowsPerS(rows); }
void zsdr_select_reduction(const std::string &name)
{
    Bridge::instance()->controls()->selectReduction(QString::fromStdString(name));
}
void zsdr_set_band(const std::string &group, bool enabled)
{
    Bridge::instance()->controls()->setBand(QString::fromStdString(group), enabled);
}
void zsdr_set_paused(bool paused) { Bridge::instance()->setPaused(paused); }
void zsdr_set_colormap(const std::string &name) { Bridge::instance()->setColormap(QString::fromStdString(name)); }
void zsdr_auto_db() { Bridge::instance()->controls()->autoDb(); }

}   // namespace

EMSCRIPTEN_BINDINGS(zsdr_bridge)
{
    emscripten::function("zsdr_on_rows", &zsdr_on_rows);
    emscripten::function("zsdr_on_ready", &zsdr_on_ready);
    emscripten::function("zsdr_on_configured", &zsdr_on_configured);
    emscripten::function("zsdr_on_info", &zsdr_on_info);
    emscripten::function("zsdr_on_stats", &zsdr_on_stats);
    emscripten::function("zsdr_on_ctl", &zsdr_on_ctl);
    emscripten::function("zsdr_on_open", &zsdr_on_open);
    emscripten::function("zsdr_on_closed", &zsdr_on_closed);
    emscripten::function("zsdr_on_error", &zsdr_on_error);
    emscripten::function("zsdr_on_visibility", &zsdr_on_visibility);
    emscripten::function("zsdr_on_display_hz", &zsdr_on_display_hz);
    emscripten::function("zsdr_set_freq_mhz", &zsdr_set_freq_mhz);
    emscripten::function("zsdr_select_rate", &zsdr_select_rate);
    emscripten::function("zsdr_select_gain", &zsdr_select_gain);
    emscripten::function("zsdr_set_running", &zsdr_set_running);
    emscripten::function("zsdr_reconnect", &zsdr_reconnect);
    emscripten::function("zsdr_set_db", &zsdr_set_db);
    emscripten::function("zsdr_on_hash_changed", &zsdr_on_hash_changed);
    emscripten::function("zsdr_select_fft_size", &zsdr_select_fft_size);
    emscripten::function("zsdr_select_window", &zsdr_select_window);
    emscripten::function("zsdr_select_rows_per_s", &zsdr_select_rows_per_s);
    emscripten::function("zsdr_select_reduction", &zsdr_select_reduction);
    emscripten::function("zsdr_set_band", &zsdr_set_band);
    emscripten::function("zsdr_set_view", &zsdr_set_view);
    emscripten::function("zsdr_set_paused", &zsdr_set_paused);
    emscripten::function("zsdr_set_colormap", &zsdr_set_colormap);
    emscripten::function("zsdr_auto_db", &zsdr_auto_db);
    emscripten::function("zsdr_layout", &zsdr_layout);
}
