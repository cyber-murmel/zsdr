// SPDX-License-Identifier: GPL-3.0-or-later
// The settings kept in the URL hash, in the format of controls.js of web/zsdr-web so that a link works on both pages:
// #freq=2437&rate=&gain=auto&fft=1024&window=1&reduction=max&rps=60&dbmin=-110&dbmax=-10&colormap=turbo&wifi=1&ble=1
// &zigbee=1&running=1. A hash is typed by hand or left over from an older page: a value that fails its check falls
// back to its default. No emscripten here, so it builds natively and has unit tests.
#pragma once

#include <QString>

namespace DisplayLimits {

constexpr int MAX_ROWS_PER_S = 240;

// What the core and the board accept (the VALID table of controls.js).
bool isFftSize(int size);
bool isWindow(int window);
bool isRowsPerS(int rows);
bool isReduction(const QString &name);

}   // namespace DisplayLimits

struct HashSettings
{
    double freq_mhz = 2437;
    int rate_sps = 0;   // 0: the hash names no rate (rate=), the page picks its default
    QString gain = "auto";
    int fft_size = 1024;
    int window = 1;
    QString reduction = "max";
    int rows_per_s = 60;
    double db_min = -110;
    double db_max = -10;
    QString colormap = "turbo";
    bool wifi = true;
    bool ble = true;
    bool zigbee = true;
    bool running = true;

    // The text after "#" or with it; missing, bad or partial parts keep their defaults.
    static HashSettings parse(const QString &hash);
    // The text after "#", keys in the order of controls.js.
    QString format() const;
};
