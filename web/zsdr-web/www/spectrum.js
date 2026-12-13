// SPDX-License-Identifier: GPL-3.0-or-later
// The spectrum panel in WebGL2: three line strips (mean, max of the last row, decaying max-hold) and the grid.
// Every bin is a vertex, so a one bin burst is a visible spike at any zoom. Pan and zoom are uniforms.
import { create_context, create_float_buffer, create_program, recover_from_context_loss, resize_canvas } from "./gl.js";

const TRACE_VERTEX = `#version 300 es
layout(location = 0) in float a_db;
uniform int u_bins;
uniform vec2 u_view;
uniform vec2 u_db_range;
void main() {
  float x = (float(gl_VertexID) + 0.5) / float(u_bins);
  float y = (a_db - u_db_range.x) / (u_db_range.y - u_db_range.x);
  gl_Position = vec4((x - u_view.x) / (u_view.y - u_view.x) * 2.0 - 1.0, y * 2.0 - 1.0, 0.0, 1.0);
}`;

const GRID_VERTEX = `#version 300 es
layout(location = 0) in vec2 a_position;
void main() { gl_Position = vec4(a_position, 0.0, 1.0); }`;

const FLAT_FRAGMENT = `#version 300 es
precision mediump float;
uniform vec4 u_color;
out vec4 out_color;
void main() { out_color = u_color; }`;

const MEAN_COLOR = [0.35, 0.85, 0.45, 1];
const ROW_MAX_COLOR = [0.95, 0.85, 0.3, 1];
const HOLD_COLOR = [0.9, 0.35, 0.35, 0.8];
const GRID_COLOR = [1, 1, 1, 0.12];
// Max-hold falls this many dB per second, whatever the row rate.
const HOLD_DECAY_DB_PER_S = 8;

export class SpectrumView {
  constructor(canvas) {
    this.canvas = canvas;
    this.gl = create_context(canvas);
    this.grid_lines = new Float32Array(0);
    this.traces = [];
    this.view = [0, 1];
    this.db_range = [-110, -10];
    this.paused = false;
    this.row_period_s = 0.033;
    this.bins = 1024;
    this.build_gpu_objects();
    recover_from_context_loss(canvas, () => this.build_gpu_objects());
  }

  // Everything that lives in the GPU, rebuilt after a context loss from the data kept here.
  build_gpu_objects() {
    const gl = this.gl;
    this.trace_shader = create_program(gl, TRACE_VERTEX, FLAT_FRAGMENT);
    this.grid_shader = create_program(gl, GRID_VERTEX, FLAT_FRAGMENT);
    this.grid_vao = gl.createVertexArray();
    this.grid_buffer = create_float_buffer(gl, this.grid_vao, this.grid_lines, 2);
    this.grid_vertex_count = this.grid_lines.length / 2;
    this.traces = [];
    this.set_bins(this.bins);
  }

  set_bins(bins) {
    const gl = this.gl;
    for (const trace of this.traces) {
      gl.deleteBuffer(trace.buffer);
      gl.deleteVertexArray(trace.vao);
    }
    this.bins = bins;
    this.mean_db = new Float32Array(bins).fill(-200);
    this.max_db = new Float32Array(bins).fill(-200);
    this.hold_db = new Float32Array(bins).fill(-200);
    this.traces = [this.mean_db, this.max_db, this.hold_db].map((floats) => {
      const vao = gl.createVertexArray();
      return { vao, buffer: create_float_buffer(gl, vao, floats, 1), floats };
    });
  }

  // One row: max and mean dB, bins floats each. The hold sees every row, so a short burst in an earlier row of
  // a batch is not lost.
  push_row(max_db, mean_db) {
    if (this.paused) return;
    const decay_db = HOLD_DECAY_DB_PER_S * this.row_period_s;
    for (let i = 0; i < this.bins; i++) {
      this.hold_db[i] = Math.max(max_db[i], this.hold_db[i] - decay_db);
    }
    this.max_db.set(max_db);
    this.mean_db.set(mean_db);
  }

  reset_hold() {
    this.hold_db.fill(-200);
  }

  // Grid lines as fractions of the canvas, 0 to 1 from the left and from the bottom.
  set_grid(x_fractions, y_fractions) {
    const lines = [];
    for (const x of x_fractions) lines.push(x * 2 - 1, -1, x * 2 - 1, 1);
    for (const y of y_fractions) lines.push(-1, y * 2 - 1, 1, y * 2 - 1);
    const gl = this.gl;
    this.grid_lines = new Float32Array(lines);
    if (gl.isContextLost()) return;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.grid_buffer);
    gl.bufferData(gl.ARRAY_BUFFER, this.grid_lines, gl.DYNAMIC_DRAW);
    this.grid_vertex_count = lines.length / 2;
  }

  draw_grid() {
    const gl = this.gl;
    const { program, uniforms } = this.grid_shader;
    gl.useProgram(program);
    gl.uniform4fv(uniforms.u_color, GRID_COLOR);
    gl.bindVertexArray(this.grid_vao);
    gl.drawArrays(gl.LINES, 0, this.grid_vertex_count);
  }

  draw_trace(trace, color) {
    const gl = this.gl;
    gl.bindVertexArray(trace.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, trace.buffer);
    gl.bufferSubData(gl.ARRAY_BUFFER, 0, trace.floats);
    gl.uniform4fv(this.trace_shader.uniforms.u_color, color);
    gl.drawArrays(gl.LINE_STRIP, 0, this.bins);
  }

  draw() {
    if (this.gl.isContextLost()) return;
    resize_canvas(this.canvas);
    const gl = this.gl;
    gl.viewport(0, 0, this.canvas.width, this.canvas.height);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    gl.clearColor(0.02, 0.02, 0.03, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    this.draw_grid();
    const { program, uniforms } = this.trace_shader;
    gl.useProgram(program);
    gl.uniform1i(uniforms.u_bins, this.bins);
    gl.uniform2f(uniforms.u_view, this.view[0], this.view[1]);
    gl.uniform2f(uniforms.u_db_range, this.db_range[0], this.db_range[1]);
    this.draw_trace(this.traces[2], HOLD_COLOR);
    this.draw_trace(this.traces[0], MEAN_COLOR);
    this.draw_trace(this.traces[1], ROW_MAX_COLOR);
  }
}
