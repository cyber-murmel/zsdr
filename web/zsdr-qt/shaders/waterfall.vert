#version 440
// SPDX-License-Identifier: GPL-3.0-or-later
layout(location = 0) in vec4 vertex;
layout(location = 1) in vec2 coord;
layout(location = 0) out vec2 v_position;   // y = 0 at the top: the newest row

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float view_start;
    float view_end;
    float db_min;
    float db_max;
    int bins;
    int head;            // ring row that will be written next, so head - 1 is the newest
    int filled_rows;
    int use_mean;
    int history_rows;
    float row_scale;     // history rows per screen pixel row
    float screen_width;
} ubuf;

void main()
{
    v_position = coord;
    gl_Position = ubuf.qt_Matrix * vertex;
}
