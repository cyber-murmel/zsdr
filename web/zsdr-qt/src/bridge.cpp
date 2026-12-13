// SPDX-License-Identifier: GPL-3.0-or-later
#include "bridge.h"

#include <emscripten.h>
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <QJsonDocument>

#include <algorithm>

using emscripten::val;

namespace {

constexpr int DEFAULT_RATE_SPS = 1250000;
constexpr qint64 DEFAULT_CENTER_HZ = 2437000000;   // the default of the JS page: 2.437 GHz, Wi-Fi channel 6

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

// Copy a Float32Array into C++ memory with one typed-array set() (a memcpy in the engine), into a buffer that is
// reused as long as the batch size does not change, so there is no allocation and no JS-side element loop.
void copyFloats(const val &source, std::vector<float> &target)
{
    const size_t count = source["length"].as<size_t>();
    target.resize(count);
    val(emscripten::typed_memory_view(count, target.data())).call<void>("set", source);
}

QJsonObject op(const QString &name, const QString &key = {}, const QJsonValue &value = {})
{
    QJsonObject message{{"op", name}};
    if (!key.isEmpty())
        message[key] = value;
    return message;
}

}   // namespace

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
    emit statusChanged();
}

void Bridge::command(const QString &target, const QJsonObject &message)
{
    const QByteArray json = QJsonDocument(message).toJson(QJsonDocument::Compact);
    val parsed = val::global("JSON").call<val>("parse", std::string(json.constData(), json.size()));
    val::global("zsdr_command")(target.toStdString(), parsed);
}

void Bridge::sendToBoard(const QJsonObject &message)
{
    command("rx", QJsonObject{{"cmd", "send"}, {"message", message}});
}

void Bridge::onReady(const QVariantMap &settings)
{
    m_bins = settings.value("fft_size").toInt();
    setStatus("ready");
    emit ready(settings);
    // As the JS page does: the worker is up, so the rx worker may open the socket.
    command("rx", QJsonObject{{"cmd", "connect"}});
}

void Bridge::onConfigured(const QVariantMap &settings)
{
    m_bins = settings.value("fft_size").toInt();
    emit configured(settings);
}

void Bridge::onInfo(const QVariantMap &info)
{
    const QVariantList rates = info.value("rates").toList();
    if (!rates.isEmpty())
        m_rate = rates.contains(DEFAULT_RATE_SPS) ? DEFAULT_RATE_SPS : rates.first().toInt();
}

void Bridge::onRows(int bins, int count)
{
    if (bins != m_bins)
        return;   // rows of the old size still in flight, as in main.js
    m_rows += count;
    val zsdr = hook();
    zsdr.set("qt_rows", double(m_rows));
    zsdr.set("qt_bins", bins);
    const float *newest = m_max.data() + size_t(count - 1) * bins;
    zsdr.set("qt_peak_bin", int(std::max_element(newest, newest + bins) - newest));
    emit rowsReceived(bins, count);
    emit rowsChanged();
}

void Bridge::onStats(const QVariantMap &stats)
{
    emit statsReceived(stats);
}

void Bridge::onCtl(const QVariantMap &message)
{
    emit ctlReceived(message);
}

// The board's ops, as main.js sends them after a connect; the board acks them in order and the acks arrive as ctl.
void Bridge::startStream()
{
    sendToBoard(op("tune", "hz", DEFAULT_CENTER_HZ));
    sendToBoard(op("rate", "sps", m_rate));
    sendToBoard(op("gain", "db", "auto"));
    sendToBoard(op("start"));
}

void Bridge::onOpen()
{
    setStatus("connected");
    emit opened();
    startStream();
}

void Bridge::onClosed(bool replaced)
{
    setStatus(replaced ? "replaced by another client" : "closed, retrying");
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
// copies adds up in window.zsdr.qt_copy_ms.
void zsdr_on_rows(const val &max, const val &mean, int bins, int count)
{
    Bridge *bridge = Bridge::instance();
    const double start_ms = emscripten_get_now();
    copyFloats(max, bridge->maxBuffer());
    copyFloats(mean, bridge->meanBuffer());
    hook().set("qt_copy_ms", hook()["qt_copy_ms"].as<double>() + emscripten_get_now() - start_ms);
    bridge->onRows(bins, count);
}

void zsdr_on_ready(const val &settings) { Bridge::instance()->onReady(toVariantMap(settings)); }
void zsdr_on_configured(const val &settings) { Bridge::instance()->onConfigured(toVariantMap(settings)); }
void zsdr_on_info(const val &info) { Bridge::instance()->onInfo(toVariantMap(info)); }
void zsdr_on_stats(const val &stats) { Bridge::instance()->onStats(toVariantMap(stats)); }
void zsdr_on_ctl(const val &message) { Bridge::instance()->onCtl(toVariantMap(message)); }
void zsdr_on_open() { Bridge::instance()->onOpen(); }
void zsdr_on_closed(bool replaced) { Bridge::instance()->onClosed(replaced); }
void zsdr_on_error(const std::string &text) { Bridge::instance()->onError(QString::fromStdString(text)); }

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
}
