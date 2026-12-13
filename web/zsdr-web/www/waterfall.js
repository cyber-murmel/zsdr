// SPDX-License-Identifier: GPL-3.0-or-later
// The waterfall in WebGL2. History is a ring texture of dB rows (RG32F: max in red, mean in green); the
// fragment shader picks the trace, applies the dB range and the colormap, so a change of contrast or
// colormap recolours all history without touching the data.
import { create_context, create_program, create_texture, recover_from_context_loss, resize_canvas } from "./gl.js";
import { build_colormap, COLORMAP_ENTRIES } from "./colormaps.js";

export const HISTORY_ROWS = 2048;
const MAX_BINS_PER_PIXEL = 32;

const VERTEX = `#version 300 es
out vec2 v_position;
void main() {
  vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
  v_position = vec2(corner.x, 1.0 - corner.y);   // y = 0 at the top: the newest row
  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}`;

// Each screen pixel covers view_span * bins / width bins: take the max of up to MAX_BINS_PER_PIXEL of them, so a
// one bin burst cannot vanish between pixels when the display is narrower than the FFT.
const FRAGMENT = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 v_position;
out vec4 out_color;
uniform sampler2D u_history;
uniform sampler2D u_colormap;
uniform int u_bins;
uniform int u_head;          // ring row that will be written next, so head - 1 is the newest
uniform int u_filled_rows;
uniform int u_use_mean;
uniform vec2 u_view;         // visible part of the span as fractions, start and end
uniform vec2 u_db_range;
uniform float u_row_scale;   // history rows per screen pixel row
uniform float u_screen_width;

float read_db(int bin, int row) {
  vec2 pair = texelFetch(u_history, ivec2(bin, row), 0).rg;
  return u_use_mean == 1 ? pair.g : pair.r;
}

void main() {
  int age = int(v_position.y * float(textureSize(u_history, 0).y) * u_row_scale);
  if (age >= u_filled_rows) { out_color = vec4(0.0, 0.0, 0.0, 1.0); return; }
  int row = (u_head - 1 - age + 2 * textureSize(u_history, 0).y) % textureSize(u_history, 0).y;
  float first = (u_view.x + v_position.x * (u_view.y - u_view.x)) * float(u_bins);
  float bins_per_pixel = (u_view.y - u_view.x) * float(u_bins) / u_screen_width;
  int count = int(clamp(ceil(bins_per_pixel), 1.0, ${MAX_BINS_PER_PIXEL}.0));
  float level = -1000.0;
  for (int i = 0; i < ${MAX_BINS_PER_PIXEL}; i++) {
    if (i >= count) break;
    int bin = clamp(int(first) + i, 0, u_bins - 1);
    level = max(level, read_db(bin, row));
  }
  float ramp = clamp((level - u_db_range.x) / (u_db_range.y - u_db_range.x), 0.0, 1.0);
  out_color = vec4(texture(u_colormap, vec2((ramp * 255.0 + 0.5) / 256.0, 0.5)).rgb, 1.0);
}`;

export class Waterfall {
  constructor(canvas) {
    this.canvas = canvas;
    this.gl = create_context(canvas);
    this.bins = 1024;
    this.colormap_name = "turbo";
    this.use_mean = false;
    this.view = [0, 1];
    this.db_range = [-110, -10];
    this.paused = false;
    this.build_gpu_objects();
    recover_from_context_loss(canvas, () => this.build_gpu_objects());
  }

  // Everything that lives in the GPU. The history is gone with it: the waterfall starts over.
  build_gpu_objects() {
    this.shader = create_program(this.gl, VERTEX, FRAGMENT);
    this.vao = this.gl.createVertexArray();
    this.colormap_texture = null;
    this.history_texture = null;
    this.set_colormap(this.colormap_name);
    this.set_bins(this.bins);
  }

  // A new FFT size: the history has another width, so it starts over.
  set_bins(bins) {
    const gl = this.gl;
    if (this.history_texture) gl.deleteTexture(this.history_texture);
    this.bins = bins;
    this.head = 0;
    this.filled_rows = 0;
    this.history_texture = create_texture(gl, { width: bins, height: HISTORY_ROWS, internal_format: gl.RG32F,
      format: gl.RG, type: gl.FLOAT, filter: gl.NEAREST });
  }

  set_colormap(name) {
    this.colormap_name = name;
    const gl = this.gl;
    if (this.colormap_texture) gl.deleteTexture(this.colormap_texture);
    this.colormap_texture = create_texture(gl, { width: COLORMAP_ENTRIES, height: 1, internal_format: gl.RGBA8,
      format: gl.RGBA, type: gl.UNSIGNED_BYTE, filter: gl.LINEAR, data: build_colormap(name) });
  }

  // max_rows and mean_rows hold row_count rows of this.bins floats each, oldest first.
  push_rows(max_rows, mean_rows, row_count) {
    if (this.paused || this.gl.isContextLost()) return;
    const gl = this.gl;
    const pair = new Float32Array(this.bins * 2);
    gl.bindTexture(gl.TEXTURE_2D, this.history_texture);
    for (let row = 0; row < row_count; row++) {
      for (let i = 0; i < this.bins; i++) {
        pair[2 * i] = max_rows[row * this.bins + i];
        pair[2 * i + 1] = mean_rows[row * this.bins + i];
      }
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, this.head, this.bins, 1, gl.RG, gl.FLOAT, pair);
      this.head = (this.head + 1) % HISTORY_ROWS;
      this.filled_rows = Math.min(HISTORY_ROWS, this.filled_rows + 1);
    }
  }

  draw() {
    if (this.gl.isContextLost()) return;
    resize_canvas(this.canvas);
    const gl = this.gl;
    const { program, uniforms } = this.shader;
    gl.viewport(0, 0, this.canvas.width, this.canvas.height);
    gl.useProgram(program);
    gl.bindVertexArray(this.vao);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.history_texture);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, this.colormap_texture);
    gl.uniform1i(uniforms.u_history, 0);
    gl.uniform1i(uniforms.u_colormap, 1);
    gl.uniform1i(uniforms.u_bins, this.bins);
    gl.uniform1i(uniforms.u_head, this.head);
    gl.uniform1i(uniforms.u_filled_rows, this.filled_rows);
    gl.uniform1i(uniforms.u_use_mean, this.use_mean ? 1 : 0);
    gl.uniform2f(uniforms.u_view, this.view[0], this.view[1]);
    gl.uniform2f(uniforms.u_db_range, this.db_range[0], this.db_range[1]);
    gl.uniform1f(uniforms.u_row_scale, this.canvas.height / HISTORY_ROWS);
    gl.uniform1f(uniforms.u_screen_width, this.canvas.width);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }
}
