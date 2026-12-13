// SPDX-License-Identifier: GPL-3.0-or-later
#include "colormaps.h"

#include <algorithm>
#include <array>
#include <vector>

namespace Colormaps {

namespace {

struct Stop
{
    double position;
    int red, green, blue;
};

struct Colormap
{
    const char *name;
    std::vector<Stop> stops;
};

constexpr int MAX_BYTE = 255;

const std::vector<Colormap> &table()
{
    static const std::vector<Colormap> maps = {
        {"turbo", {{0, 0x30, 0x12, 0x3b}, {0.2, 0x40, 0x8f, 0xf8}, {0.4, 0x1a, 0xe4, 0xb6}, {0.6, 0xa4, 0xfc, 0x3c},
                   {0.8, 0xfa, 0xba, 0x39}, {0.92, 0xe3, 0x45, 0x0a}, {1, 0x7a, 0x04, 0x03}}},
        {"viridis", {{0, 0x44, 0x01, 0x54}, {0.25, 0x3b, 0x52, 0x8b}, {0.5, 0x21, 0x91, 0x8c},
                     {0.75, 0x5e, 0xc9, 0x62}, {1, 0xfd, 0xe7, 0x25}}},
        {"fire", {{0, 0, 0, 0}, {0.3, 0x60, 0x00, 0x80}, {0.55, 0xd0, 0x30, 0x20}, {0.8, 0xff, 0xc0, 0x20},
                  {1, 0xff, 0xff, 0xff}}},
        {"gray", {{0, 0, 0, 0}, {1, MAX_BYTE, MAX_BYTE, MAX_BYTE}}},
    };
    return maps;
}

const Colormap &find(const QString &name)
{
    const auto &maps = table();
    const auto match = std::find_if(maps.begin(), maps.end(), [&](const Colormap &map) { return name == map.name; });
    return match == maps.end() ? maps.front() : *match;
}

std::array<double, 3> interpolate(const std::vector<Stop> &stops, double position)
{
    size_t upper = 1;
    while (upper < stops.size() - 1 && stops[upper].position < position)
        upper++;
    const Stop &low = stops[upper - 1];
    const Stop &high = stops[upper];
    const double blend = std::clamp((position - low.position) / (high.position - low.position), 0.0, 1.0);
    return {low.red + (high.red - low.red) * blend, low.green + (high.green - low.green) * blend,
            low.blue + (high.blue - low.blue) * blend};
}

}   // namespace

QStringList names()
{
    QStringList result;
    for (const Colormap &map : table())
        result << map.name;
    return result;
}

QByteArray build(const QString &name)
{
    const Colormap &map = find(name);
    QByteArray bytes(ENTRIES * 4, 0);
    for (int i = 0; i < ENTRIES; i++) {
        const auto rgb = interpolate(map.stops, double(i) / (ENTRIES - 1));
        for (int channel = 0; channel < 3; channel++)
            bytes[4 * i + channel] = char(uchar(rgb[channel]));
        bytes[4 * i + 3] = char(MAX_BYTE);
    }
    return bytes;
}

}   // namespace Colormaps
