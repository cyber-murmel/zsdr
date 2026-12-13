// SPDX-License-Identifier: GPL-3.0-or-later
// The loading screen (#loading in index.html): the step, a progress bar for the download and a short log. It owns the
// DOM of the screen and knows nothing of Qt or the board. Text goes in through textContent only: the board's name and
// the errors are outside data.
const LOG_LINES_MAX = 100;   // a board that is away is retried forever
const PERCENT_MAX = 99;

const element = (id) => document.getElementById(id);
const state = { step: "", percent: null, visible: true };

// What a browser test can look at.
export const loading_state = state;

function seconds_since_page_start() {
  return (performance.now() / 1000).toFixed(1);
}

// A failure is final: index.html sets the same mark when a script does not load, and a download that is still
// running must not bring a step back.
const has_failed = () => element("loading").dataset.failed === "true";

export function show_step(text) {
  if (has_failed()) return;
  state.step = text;
  element("loading-step").textContent = text;
  element("loading-progress").removeAttribute("value");   // animated: nothing is counted in this step
  element("loading-percent").textContent = "";
  state.percent = null;
}

function show_percent(percent) {
  state.percent = percent;
  element("loading-progress").value = percent;
  element("loading-percent").textContent = `${percent} %`;
}

// The percentage never goes down and stops at 99 %: a total that is too small must not show a full bar while bytes
// still arrive. The next step (show_step) ends the bar.
export function show_progress(done_bytes, total_bytes) {
  if (has_failed() || !(total_bytes > 0)) return;
  const percent = Math.min(Math.floor(100 * done_bytes / total_bytes), PERCENT_MAX);
  if (percent > (state.percent ?? -1)) show_percent(percent);
}

function add_line(text, is_error) {
  const log = element("loading-log");
  const line = document.createElement("div");
  line.textContent = `${seconds_since_page_start()} s  ${text}`;
  line.classList.toggle("error", is_error);
  log.append(line);
  while (log.childElementCount > LOG_LINES_MAX) log.firstElementChild.remove();
  log.scrollTop = log.scrollHeight;
}

export const log = (text) => add_line(text, false);
export const log_error = (text) => add_line(text, true);

export function hide() {
  state.visible = false;
  element("loading").hidden = true;
}

// The screen stays, the bar goes, the reason is in the log.
export function show_failure(text) {
  state.visible = true;   // a start that fails after the app has drawn its first frame still brings the screen back
  element("loading").hidden = false;
  element("loading").dataset.failed = "true";
  state.step = "Failed";
  element("loading-step").textContent = "Failed";
  element("loading-bar").hidden = true;
  log_error(text);
}

// A plain link out of the failed screen, to the list of apps: the menu bar of the page is not there to leave by.
export function show_back_link(href) {
  const link = element("loading-back");
  link.href = href;
  link.hidden = false;
}
