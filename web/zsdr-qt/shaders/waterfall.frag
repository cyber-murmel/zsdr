#version 440
// SPDX-License-Identifier: GPL-3.0-or-later
// Each screen pixel covers view_span * bins / width bins: take the max of up to MAX_BINS_PER_PIXEL of them, so a
// one bin burst cannot vanish between pixels when the display is narrower than the FFT (as waterfall.js does).
layout(location = 0) in vec2 v_position;
layout(location = 0) out vec4 out_color;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float view_start;
    float view_end;
    float db_min;
    float db_max;
    int bins;
    int head;
    int filled_rows;
    int use_mean;
    int history_rows;
    float row_scale;
    float screen_width;
} ubuf;

layout(binding = 1) uniform highp sampler2D history_max;
layout(binding = 2) uniform highp sampler2D history_mean;
layout(binding = 3) uniform highp sampler2D colormap;

const int MAX_BINS_PER_PIXEL = 32;

float read_db(int bin, int row)
{
    return ubuf.use_mean == 1 ? texelFetch(history_mean, ivec2(bin, row), 0).r
                              : texelFetch(history_max, ivec2(bin, row), 0).r;
}

void main()
{
    int age = int(v_position.y * float(ubuf.history_rows) * ubuf.row_scale);
    if (age >= ubuf.filled_rows) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0) * ubuf.qt_Opacity;
        return;
    }
    int row = (ubuf.head - 1 - age + 2 * ubuf.history_rows) % ubuf.history_rows;
    float first = (ubuf.view_start + v_position.x * (ubuf.view_end - ubuf.view_start)) * float(ubuf.bins);
    float bins_per_pixel = (ubuf.view_end - ubuf.view_start) * float(ubuf.bins) / ubuf.screen_width;
    int count = int(clamp(ceil(bins_per_pixel), 1.0, float(MAX_BINS_PER_PIXEL)));
    float level = -1000.0;
    for (int i = 0; i < MAX_BINS_PER_PIXEL; i++) {
        if (i >= count)
            break;
        int bin = clamp(int(first) + i, 0, ubuf.bins - 1);
        level = max(level, read_db(bin, row));
    }
    float ramp = clamp((level - ubuf.db_min) / (ubuf.db_max - ubuf.db_min), 0.0, 1.0);
    vec3 rgb = texture(colormap, vec2((ramp * 255.0 + 0.5) / 256.0, 0.5)).rgb;
    out_color = vec4(rgb, 1.0) * ubuf.qt_Opacity;
}
