// SPDX-License-Identifier: GPL-3.0-or-later
// The fields of the status bar, from status.js of web/zsdr-web: connection, rate, stream health, network and DSP load,
// dropped frames. A field is {text, error}; error fields are shown in red. No emscripten here: it has unit tests.
#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace StatusFields {

// message: the stats message of the DSP worker ("stats" of the core and the load of the workers);
// main_load: the report of LoadMeter::take(). An empty message (nothing received yet) gives no fields.
QVariantList build(const QString &connection, const QVariantMap &message, const QVariantMap &main_load);

}   // namespace StatusFields
