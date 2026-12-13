// SPDX-License-Identifier: GPL-3.0-or-later
// Does Chromium give the page the GPU? Software WebGL (SwiftShader) costs about 2.2 CPU cores at 1280x720 and takes
// them from the receive thread (measured: loss per message 0.6 % to 1.7 %), and WebGPU is needed for DSP on the GPU
// later. The page shows a hint with the command line that fixes it, once per distinct hint.
const SOFTWARE_RENDERER = /SwiftShader|llvmpipe|softpipe|software/i;
const DISMISSED_KEY = "zsdr.gpu_hint_dismissed";

function read_webgl_renderer(gl) {
  const info = gl.getExtension("WEBGL_debug_renderer_info");
  return info ? String(gl.getParameter(info.UNMASKED_RENDERER_WEBGL)) : "";
}

// A real adapter, not the browser's software fallback.
async function has_webgpu() {
  if (!navigator.gpu) return false;
  try {
    const adapter = await navigator.gpu.requestAdapter();
    return adapter !== null && !(adapter.info && adapter.info.isFallbackAdapter);
  } catch (error) {
    return false;
  }
}

// gl: the WebGL2 context the page already draws with. Returns what window.zsdr.gpu shows.
export async function check_gpu(gl) {
  const webgl_renderer = read_webgl_renderer(gl);
  return { webgl_renderer, webgl_software: SOFTWARE_RENDERER.test(webgl_renderer),
    secure_context: window.isSecureContext, webgpu: await has_webgpu() };
}

// userAgentData exists only in secure contexts, and the board page is plain http: fall back to the UA string, which
// every Chromium-based browser starts with "Chrome/" (Edge, Opera and Brave too; Firefox and Safari do not).
function is_chromium() {
  const brands = navigator.userAgentData && navigator.userAgentData.brands;
  if (brands) return brands.some((entry) => entry.brand === "Chromium");
  return /Chrom(e|ium)\//.test(navigator.userAgent);
}

// The Vulkan flag only when WebGL is software, the origin flag only when the page is not a secure context
// (WebGPU needs one; a board page is plain http://<ip>).
export function build_command_line(gpu, origin) {
  const flags = [];
  if (gpu.webgl_software) flags.push("--enable-features=Vulkan");
  if (!gpu.secure_context) flags.push(`--unsafely-treat-insecure-origin-as-secure=${origin}`);
  return flags.length ? `chromium ${flags.join(" ")}` : null;
}

// Returns {key, lines, command} or null when there is nothing to say. key identifies the content, for the dismissal.
export function describe_hint(gpu, origin, chromium) {
  if (!gpu.webgl_software && gpu.webgpu) return null;
  if (!chromium) {
    return { key: "not-chromium", lines: ["zsdr-web supports Chromium (Chrome, Chromium, Edge). This browser may draw " +
      "on the CPU or lack WebGPU."], command: null };
  }
  const lines = [];
  if (gpu.webgl_software) {
    lines.push(`WebGL runs in software (${gpu.webgl_renderer}): drawing runs on the CPU and costs samples at high rates.`);
  }
  if (!gpu.webgpu) {
    lines.push("WebGPU unavailable: needed for GPU DSP later" +
      (gpu.secure_context ? "." : " (and it needs a secure context, which a plain http page is not)."));
  }
  const command = build_command_line(gpu, origin);
  return { key: JSON.stringify([lines, command]), lines, command };
}

function is_dismissed(key) {
  try {
    return localStorage.getItem(DISMISSED_KEY) === key;
  } catch (error) {
    return false;
  }
}

function remember_dismissed(key) {
  try {
    localStorage.setItem(DISMISSED_KEY, key);
  } catch (error) {
    // private mode: the hint comes back at the next load
  }
}

function make_element(tag, id, text) {
  const element = document.createElement(tag);
  element.id = id;
  element.textContent = text;
  return element;
}

// Puts the hint after `anchor` unless the user dismissed this very hint before.
export function show_hint(anchor, hint) {
  if (!hint || is_dismissed(hint.key)) return;
  const box = document.createElement("div");
  box.id = "gpu-hint";
  for (const line of hint.lines) box.appendChild(make_element("div", "", line));
  if (hint.command) {
    box.appendChild(make_element("div", "", "Start the browser with:"));
    box.appendChild(make_element("code", "gpu-hint-command", hint.command));
    box.appendChild(make_element("div", "", "Check the result in chrome://gpu."));
  }
  const dismiss = make_element("button", "gpu-hint-dismiss", "Dismiss");
  dismiss.onclick = () => {
    remember_dismissed(hint.key);
    box.remove();
  };
  box.appendChild(dismiss);
  anchor.after(box);
}

// Runs after the page is up; never throws into the page.
export async function run_gpu_check(gl, anchor, publish) {
  try {
    const gpu = await check_gpu(gl);
    publish(gpu);
    show_hint(anchor, describe_hint(gpu, location.origin, is_chromium()));
  } catch (error) {
    console.warn("gpu check failed:", error);
  }
}
