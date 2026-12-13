// SPDX-License-Identifier: GPL-3.0-or-later
// The page as an app of apps/multiapp's web build: the list of apps at "/" (apps/multiapp/web/index.html), GET /apps
// for the state, POST /apps/run and /apps/stop for start and stop (they answer 202 and run on a worker, so the state
// is polled). The wording and the handling of the answers follow the list's page. The standalone firmware
// apps/zsdr-web has no /apps (404): there is no list, nothing is started and Exit only reloads the page.
const APPS_PATH = "/apps";
export const LIST_PATH = "/";
const POST_HEADERS = { "X-Zsdr-Request": "1", "Content-Type": "application/json" };   // a foreign site cannot send it
// The board's HTTP server answers one request at a time: while a client downloads the 7.4 MB zsdr_qt.wasm.gz it answers
// nothing else, for 6.3 to 7.2 s (measured on the S31 CoreBoard, GET /apps waited 6.3 s). A request the board does not
// answer within about twice that is given up: it may restart meanwhile.
const GET_LIMIT_MS = 15000;
const POST_LIMIT_MS = 15000;
const START_POSTS = 3;        // a start request that timed out may or may not have been accepted: look, then ask again
const POLL_MS = 500;
const PROBE_RETRY_MS = 1000;
const BUSY_RETRIES = 3;       // a bare 409: another client holds the request a moment
const BUSY_WAIT_MS = 400;
const GIVE_UP_POLLS = 20;     // answers of "stopped" with no error after which the wait for a start ends
const START_LIMIT_MS = 60000;
const STOP_LIMIT_MS = 30000;

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function request(method, path, body) {
  const options = { method, cache: "no-store", signal: AbortSignal.timeout(body ? POST_LIMIT_MS : GET_LIMIT_MS) };
  if (body) Object.assign(options, { headers: POST_HEADERS, body: JSON.stringify(body) });
  const response = await fetch(path, options);
  const text = await response.text();
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch (error) {
    data = null;   // a page of an error, not the board's JSON
  }
  return { status: response.status, data };
}

async function read_apps() {
  const { status, data } = await request("GET", APPS_PATH);
  if (status !== 200 || !Array.isArray(data?.apps)) throw new Error(`${APPS_PATH} answered ${status}`);
  return data.apps;
}

// Whether this board has a list of apps: 404 means the standalone firmware. Anything else that is not the list (the
// board restarting, a request that timed out) is asked again: the answer matters for what the page does next.
export async function probe_app_list() {
  for (;;) {
    try {
      const { status, data } = await request("GET", APPS_PATH);
      if (status === 404) return false;
      if (status === 200 && Array.isArray(data?.apps)) return true;
    } catch (error) {
      // retried below
    }
    await wait(PROBE_RETRY_MS);
  }
}

const is_in_use = (result) => result.status === 409 && result.data?.error === "in use";

// The board's own 409 says "in use"; a bare one (the HTTP server, or a command of the app that is not finished) is
// asked again a moment later.
async function post_action(path, name, force, { retry_in_use }) {
  for (let tries = 0; ; tries++) {
    const result = await request("POST", path, { app: name, force });
    const again = result.status === 409 && (retry_in_use || !is_in_use(result));
    if (!again || tries >= BUSY_RETRIES) return result;
    await wait(BUSY_WAIT_MS);
  }
}

function reason_of(result) {
  return result.data?.error ? result.data.error : `the board answered ${result.status}`;
}

function check_accepted(result, what) {
  if (result.status === 200 || result.status === 202) return;
  if (result.status === 409) throw new Error(`Could not ${what}: the board is busy with another request. Try again.`);
  throw new Error(`Could not ${what}: ${reason_of(result)}.`);
}

async function poll_app(name, log) {
  try {
    return (await read_apps()).find((app) => app.name === name) ?? null;
  } catch (error) {
    log?.(`apps: ${error.message}`);
    return null;   // the board may be restarting: the caller asks again
  }
}

// Starts the app when it does not run, waits until it runs. When the other app is in use, the person is asked first
// (as the list does): a "no" ends the start, force is never set without a yes.
export async function start_app(name, log) {
  for (let posts = 0; posts < START_POSTS; posts++) {
    const apps = await read_apps_patiently(log);
    const app = apps.find((entry) => entry.name === name);
    if (!app) throw new Error(`the board has no app ${name}`);
    if (app.state === "running" || app.state === "starting") break;
    try {
      await request_start(name, apps, log);
      break;
    } catch (error) {
      if (!is_timeout(error)) throw error;
      log?.(`apps: no answer to the start of ${name}, looking at what the board did`);
    }
  }
  await wait_until_running(name, log);
}

const is_timeout = (error) => error?.name === "TimeoutError";

// The state of the apps; a request the board did not answer in time (it was busy) is asked again until the start limit.
async function read_apps_patiently(log) {
  const give_up_at_ms = performance.now() + START_LIMIT_MS;
  for (;;) {
    try {
      return await read_apps();
    } catch (error) {
      if (!is_timeout(error) || performance.now() >= give_up_at_ms) throw error;
      log?.("apps: no answer in time, asking again");
    }
  }
}

async function request_start(name, apps, log) {
  log?.(`starting ${name}`);
  let result = await post_action(`${APPS_PATH}/run`, name, false, { retry_in_use: false });
  if (is_in_use(result)) {
    const who = result.data.user || "someone";
    const other = apps.find((entry) => entry.name !== name && entry.state !== "stopped")?.name ?? "the other app";
    const question = `The app is in use by ${who}. Switch away from ${other} and start ${name} anyway?`;
    if (!window.confirm(question)) throw new Error(`${name} was not started: ${other} is in use by ${who}.`);
    result = await post_action(`${APPS_PATH}/run`, name, true, { retry_in_use: false });
  }
  check_accepted(result, `start ${name}`);
}

async function wait_until_running(name, log) {
  const give_up_at_ms = performance.now() + START_LIMIT_MS;
  let stopped_polls = 0;
  while (performance.now() < give_up_at_ms) {
    const app = await poll_app(name, log);
    if (app?.state === "running") return;
    if (app?.error) throw new Error(`${name} did not start: ${app.error}.`);
    stopped_polls = app?.state === "stopped" ? stopped_polls + 1 : 0;
    if (stopped_polls >= GIVE_UP_POLLS) throw new Error(`${name} did not start.`);
    await wait(POLL_MS);
  }
  throw new Error(`${name} did not start within ${START_LIMIT_MS / 1000} s.`);
}

// Stops the app and waits until it is stopped. The caller has closed its own socket: the board may need a moment to
// see it, so "in use" is asked again like a busy answer; one that stays is another client, and is the person's to
// decide in the list.
export async function stop_app(name) {
  const result = await post_action(`${APPS_PATH}/stop`, name, false, { retry_in_use: true });
  if (is_in_use(result)) throw new Error(`${name} is in use by ${result.data.user || "someone"}: it was not stopped.`);
  check_accepted(result, `stop ${name}`);
  await wait_until_stopped(name);
}

async function wait_until_stopped(name) {
  const give_up_at_ms = performance.now() + STOP_LIMIT_MS;
  while (performance.now() < give_up_at_ms) {
    const app = await poll_app(name);
    if (app?.state === "stopped") return;   // an error of an earlier start stays with a stopped app
    if (app?.error && app.state !== "stopping") throw new Error(`${name} did not stop: ${app.error}.`);
    await wait(POLL_MS);
  }
  throw new Error(`${name} did not stop within ${STOP_LIMIT_MS / 1000} s.`);
}
