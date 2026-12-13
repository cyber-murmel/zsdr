// SPDX-License-Identifier: GPL-3.0-or-later
// Does Chromium give the page the GPU? Software WebGL (SwiftShader) costs about 2.2 CPU cores at 1280x720 and takes
// them from the receive thread (measured at 40 MS/s without Playwright: loss per message 0.8 %
// with SwiftShader, 0.07 % with Vulkan on a GPU), and WebGPU is needed for DSP on the GPU
// later. The page shows a hint for software WebGL with the command line that fixes it (until it is dismissed);
// WebGPU is only reported in window.zsdr.gpu.
const SOFTWARE_RENDERER = /SwiftShader|llvmpipe|softpipe|software/i;
const DISMISSED_KEY = "zsdr.gpu_hint_dismissed";

const WEBGPU_TIMEOUT_MS = 2000;

// null when the renderer cannot be told (context lost, no debug info): that is "unknown", never "hardware".
function read_webgl_renderer(gl) {
  if (gl.isContextLost()) return null;
  const info = gl.getExtension("WEBGL_debug_renderer_info");
  return info ? String(gl.getParameter(info.UNMASKED_RENDERER_WEBGL)) : null;
}

// A real adapter, not the browser's software fallback. A requestAdapter that never answers counts as none.
async function has_webgpu() {
  if (!navigator.gpu) return false;
  const timeout = new Promise((resolve) => setTimeout(() => resolve(null), WEBGPU_TIMEOUT_MS));
  try {
    const adapter = await Promise.race([navigator.gpu.requestAdapter(), timeout]);
    if (adapter === null) return false;
    const fallback = adapter.info?.isFallbackAdapter ?? adapter.isFallbackAdapter;
    return !fallback;
  } catch (error) {
    return false;
  }
}

// gl: the WebGL2 context the page already draws with. webgpu is null until has_webgpu has answered.
export function check_webgl(gl) {
  const webgl_renderer = read_webgl_renderer(gl);
  return { webgl_renderer, webgl_software: webgl_renderer !== null && SOFTWARE_RENDERER.test(webgl_renderer),
    secure_context: window.isSecureContext, webgpu: null };
}

// What window.zsdr.gpu says when there is no WebGL2 context to ask: the renderer is unknown.
export function gpu_without_webgl2() {
  return { webgl_renderer: null, webgl_software: false, secure_context: window.isSecureContext, webgpu: null };
}

// userAgentData exists only in secure contexts, and the board page is plain http: fall back to the UA string, which
// every Chromium-based browser starts with "Chrome/" (Edge, Opera and Brave too; Firefox and Safari do not).
function is_chromium() {
  const brands = navigator.userAgentData && navigator.userAgentData.brands;
  if (brands) return brands.some((entry) => entry.brand === "Chromium");
  return /Chrom(e|ium)\//.test(navigator.userAgent);
}

// The Vulkan flag for software WebGL; the origin flag too when the page is not a secure context (WebGPU needs one,
// and a board page is plain http://<ip>): it costs nothing in the same relaunch. The argument is quoted, a bracketed
// IPv6 origin would glob in zsh.
export function build_command_line(gpu, origin) {
  const flags = ["--enable-features=Vulkan"];
  if (!gpu.secure_context) {
    flags.push(`'--unsafely-treat-insecure-origin-as-secure=${origin.replaceAll("'", "'\\''")}'`);
  }
  return `chromium ${flags.join(" ")}`;
}

// The banner says why software WebGL matters and how to start Chromium with the GPU. WebGPU is unused so far: its
// absence is in window.zsdr.gpu only, never a banner. Returns {key, lines, command} or null.
// key identifies the content, for the dismissal.
export function describe_hint(gpu, origin, chromium) {
  if (!gpu.webgl_software) return null;
  if (!chromium) {
    return { key: "not-chromium", lines: ["zsdr-web supports Chromium (Chrome, Chromium, Edge). This browser draws " +
      "on the CPU."], command: null };
  }
  const lines = [
    `WebGL runs in software (${gpu.webgl_renderer}): drawing runs on the CPU and costs samples at high rates.`,
    "Quit all Chromium windows first (a running instance ignores the flags), or add --user-data-dir=<new directory>."];
  const command = build_command_line(gpu, origin);
  return { key: JSON.stringify([lines, command]), lines, command };
}

// For a browser without WebGL2 at all: the page cannot start; this is the way out, shown behind the error.
export function describe_missing_webgl2(origin) {
  const command = build_command_line({ secure_context: window.isSecureContext }, origin);
  return `Quit all Chromium windows, then start it with: ${command} (check chrome://gpu).`;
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
  }
  box.appendChild(make_element("div", "", "Check the result in chrome://gpu."));
  const dismiss = make_element("button", "gpu-hint-dismiss", "Dismiss");
  dismiss.onclick = () => {
    remember_dismissed(hint.key);
    box.remove();
  };
  box.appendChild(dismiss);
  anchor.after(box);
}

// Runs after the page is up; never throws into the page. `gpu` is published at once and gets its webgpu field when
// the adapter request has answered, so a slow one holds nothing back.
export async function run_gpu_check(gl, anchor, publish) {
  try {
    const gpu = check_webgl(gl);
    publish(gpu);
    show_hint(anchor, describe_hint(gpu, location.origin, is_chromium()));
    gpu.webgpu = await has_webgpu();
  } catch (error) {
    console.warn("gpu check failed:", error);
  }
}
