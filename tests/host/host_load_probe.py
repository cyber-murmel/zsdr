# SPDX-License-Identifier: GPL-3.0-or-later
"""A probe of how loaded the host is, independent of the page under test. A page that draws every
requestAnimationFrame cannot tell a slow host from a slow page (both read as missed frames). A Web Worker of its
own can: every WORK_PERIOD_MS it runs a fixed loop that takes about WORK_MS on an idle core and records how long it
took. A host with more runnable threads than cores preempts the worker, so the loop takes longer; the slowdown is the
duration against the shortest one seen. (The lateness of a sleeping timer does not show this: the scheduler wakes
a sleeper at once and shares the cores among the busy threads.)

Use: pass HOST_PROBE_INIT as `init_script` of the page; later, `host_slowdown(page, window_ms)` gives the slowdown of
the last `window_ms`, `host_slowdown_between(page, start_wall_ms, end_wall_ms)` of a given span (Date.now()), and
`skip_unless_host_idle(page, window_ms, what)` skips the test with the measured slowdown when the host was loaded."""
import pytest

WORK_PERIOD_MS = 20
WORK_MS = 4                  # about 20 % of one core while it runs: little disturbance of the page
LOADED_MEAN_SLOWDOWN = 1.25  # an idle host runs the loop in its shortest time, within a few percent
LOADED_TAIL_SLOWDOWN = 4.0   # of the tail percentile: one preempted tick in a long window is not a loaded host
TAIL_PERCENTILE = 99
SHORT_WINDOW_TICKS = 100     # a window with fewer ticks has no 99th percentile worth the name
SHORT_WINDOW_TAIL_PERCENTILE = 95
MIN_TICKS = 20               # fewer ticks in the window: no verdict (the probe was not running)

HOST_PROBE_INIT = f"""
window.host_probe = [];   // [Date.now() of the tick, ms the loop took]
{{
  const source = `
    const spin = (n) => {{ let x = 0; for (let i = 0; i < n; i++) x += Math.sqrt(i); return x; }};
    let n = 1000;
    for (;;) {{   // as many iterations as take {WORK_MS} ms, found with a warm loop
      const start = performance.now();
      spin(n);
      const took = performance.now() - start;
      if (took >= {WORK_MS}) break;
      n = Math.ceil(n * Math.max(1.2, {WORK_MS} / Math.max(took, 0.01)));
    }}
    const tick = () => {{
      const start = performance.now();
      spin(n);
      postMessage([Date.now(), performance.now() - start]);
      setTimeout(tick, {WORK_PERIOD_MS});
    }};
    tick();`;
  const worker = new Worker(URL.createObjectURL(new Blob([source], {{ type: "text/javascript" }})));
  worker.onmessage = ({{ data }}) => window.host_probe.push(data);
}}
"""


def host_slowdown_between(page, start_wall_ms, end_wall_ms):
    """(mean slowdown, tail slowdown, max slowdown, ticks) of the probe ticks between two Date.now() values; a
    slowdown of 1 is the shortest time the loop took on this page. The tail is the TAIL_PERCENTILE-th percentile (the
    SHORT_WINDOW_TAIL_PERCENTILE-th below SHORT_WINDOW_TICKS ticks)."""
    result = page.evaluate(f"""(() => {{
      const shortest = Math.min(...window.host_probe.map(([, took]) => took));
      const slowdowns = window.host_probe.filter(([t]) => t >= {start_wall_ms} && t <= {end_wall_ms})
        .map(([, took]) => took / shortest).sort((a, b) => a - b);
      const percentile = slowdowns.length >= {SHORT_WINDOW_TICKS} ? {TAIL_PERCENTILE} : {SHORT_WINDOW_TAIL_PERCENTILE};
      const tail = slowdowns[Math.min(slowdowns.length - 1, Math.floor(slowdowns.length * percentile / 100))] || 0;
      const worst = slowdowns[slowdowns.length - 1] || 0;
      return [slowdowns.reduce((a, b) => a + b, 0) / (slowdowns.length || 1), tail, worst, slowdowns.length];
    }})()""")
    return tuple(result)


def host_slowdown(page, window_ms):
    """host_slowdown_between() for the last `window_ms` before now."""
    now = page.evaluate("Date.now()")
    return host_slowdown_between(page, now - window_ms, now)


def is_loaded(slowdown):
    mean, tail, _worst, ticks = slowdown
    return ticks >= MIN_TICKS and (mean > LOADED_MEAN_SLOWDOWN or tail > LOADED_TAIL_SLOWDOWN)


def describe(slowdown):
    mean, tail, worst, ticks = slowdown
    return (f"host probe slowdown mean {mean:.2f}, tail percentile {tail:.2f}, max {worst:.2f} "
            f"over {int(ticks)} ticks")


def skip_unless_host_idle(page, window_ms, what):
    """For a timing check that failed: skip with the measured slowdown when the host was loaded in the last
    `window_ms` (the failure then says nothing about the page), else fail with it."""
    slowdown = host_slowdown(page, window_ms)
    detail = f"{what}; {describe(slowdown)} in the last {window_ms} ms"
    if is_loaded(slowdown):
        pytest.skip(f"the host was loaded: {detail}")
    pytest.fail(detail)
