// SPDX-License-Identifier: GPL-3.0-or-later
// Small WebGL2 helpers shared by the waterfall and the spectrum: context, program, texture, buffer.

export class WebGL2UnavailableError extends Error {
  constructor() {
    super("WebGL2 is not available in this browser");
  }
}

export function create_context(canvas) {
  const gl = canvas.getContext("webgl2", { antialias: false, alpha: false, preserveDrawingBuffer: true });
  if (!gl) throw new WebGL2UnavailableError();
  return gl;
}

// The browser may take the context away (GPU reset, too many contexts, a driver update). Without
// preventDefault it is never given back. on_restored rebuilds every GL object, which the loss destroyed.
export function recover_from_context_loss(canvas, on_restored) {
  canvas.addEventListener("webglcontextlost", (event) => event.preventDefault());
  canvas.addEventListener("webglcontextrestored", on_restored);
}

function compile_shader(gl, type, source) {
  const shader = gl.createShader(type);
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
    throw new Error("shader: " + gl.getShaderInfoLog(shader));
  }
  return shader;
}

// Returns {program, uniforms}: every active uniform looked up once, by name.
export function create_program(gl, vertex_source, fragment_source) {
  const program = gl.createProgram();
  gl.attachShader(program, compile_shader(gl, gl.VERTEX_SHADER, vertex_source));
  gl.attachShader(program, compile_shader(gl, gl.FRAGMENT_SHADER, fragment_source));
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    throw new Error("program: " + gl.getProgramInfoLog(program));
  }
  const uniforms = {};
  const count = gl.getProgramParameter(program, gl.ACTIVE_UNIFORMS);
  for (let i = 0; i < count; i++) {
    const name = gl.getActiveUniform(program, i).name;
    uniforms[name] = gl.getUniformLocation(program, name);
  }
  return { program, uniforms };
}

// A 2D texture with nearest or linear filtering and clamped edges. data may be null (allocate only).
export function create_texture(gl, { width, height, internal_format, format, type, filter, data = null }) {
  const texture = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texImage2D(gl.TEXTURE_2D, 0, internal_format, width, height, 0, format, type, data);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  return texture;
}

// A dynamic float vertex buffer feeding attribute location 0 of a vertex array object.
export function create_float_buffer(gl, vao, floats, components) {
  gl.bindVertexArray(vao);
  const buffer = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
  gl.bufferData(gl.ARRAY_BUFFER, floats, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, components, gl.FLOAT, false, 0, 0);
  return buffer;
}

// Match the canvas pixel size to its CSS size. Returns true when it changed.
export function resize_canvas(canvas) {
  const width = Math.max(1, Math.round(canvas.clientWidth * devicePixelRatio));
  const height = Math.max(1, Math.round(canvas.clientHeight * devicePixelRatio));
  if (canvas.width === width && canvas.height === height) return false;
  canvas.width = width;
  canvas.height = height;
  return true;
}
