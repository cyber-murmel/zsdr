// SPDX-License-Identifier: GPL-3.0-or-later
// Colormaps as control points, the same as colormaps.js; the waterfall shader looks them up in a 256 entry texture.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace Colormaps {

constexpr int ENTRIES = 256;

QStringList names();
// RGBA bytes, ENTRIES of them; an unknown name gives turbo.
QByteArray build(const QString &name);

}   // namespace Colormaps
