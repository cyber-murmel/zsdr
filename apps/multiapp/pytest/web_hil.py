# SPDX-License-Identifier: GPL-3.0-or-later
"""Helpers of the desk scenario of the web build (test_multiapp_web.py): the board's HTTP API, its UART shell, the
two stream clients and the parsers of what they print.

The parsers and the limits are plain functions: tests/host/test_multiapp_web_hil.py runs them without a board."""
import fcntl
import json
import os
import re
import select
import signal
import subprocess
import sys
import termios
import threading
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path

APP_VRT = "vrt_49_2"
APP_WEB = "zsdr_web"
OTHER_APP = {APP_VRT: APP_WEB, APP_WEB: APP_VRT}

# The loss the user accepted for the web build (doc/apps/multiapp/web-build.md): none up to 20 MS/s.
MAX_LOSS_FRACTION_AT_40_MSPS = 0.005
LOSSLESS_UP_TO_SPS = 20_000_000

# A subscriber that stays silent is dropped after CONFIG_APP_VRT_SILENT_S (apps/vrt_49_2/Kconfig.s31).
VRT_SILENT_S = 5
# A client whose connection ended: the sender notices at once. A stalled one: the send limit (SEND_MS, stream.c) twice.
WEB_CLIENT_GONE_LIMIT_S = 15.0
WEB_CLIENT_STALLED_LIMIT_S = 20.0
VRT_CLIENT_GONE_LIMIT_S = VRT_SILENT_S + 5.0
SWITCH_LIMIT_S = 40.0

# The forced hangs of the watchdog (apps/multiapp/Kconfig, MULTIAPP_WDT_*_MS): the channel's timeout in seconds, and
# the time the console may take to show the report after it (the reset, the ROM, MCUboot and the boot up to main()).
WDT_TIMEOUT_S = {"cpu0": 10, "http": 180, "worker": 90, "tick": 15}
WDT_BOOT_S = 25.0

RUNNING_APP_BUSY_TEXT = "busy: a command of the running app is not finished"
DISK_GATE_TEXT = "a disk command (copy, remove, format) is not finished, try again after it"
BOOT_MARKERS = ("ESP-ROM", "rst:0x", "*** Booting")
ANSI_ESCAPE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
REPO = Path(__file__).resolve().parents[3]
WS_PROBE = REPO / "apps/zsdr-web/tools/ws_probe.py"
VRT_UDP_SOURCE = REPO / "apps/vrt_49_2/tools/vrt_udp.c"


# ---- Parsers and limits (host tested) ----

def strip_ansi(text):
    """The console text without the shell's colour and cursor sequences and without carriage returns."""
    return ANSI_ESCAPE.sub("", text).replace("\r", "")


@dataclass
class Snapshot:
    """What the shell shows of the host: uptime, every heap's free bytes and the thread names (sorted)."""
    uptime_ms: int
    heap_free: dict
    threads: list = field(default_factory=list)


def parse_info(text):
    """Uptime and free bytes of every heap from `multiapp info`; None when either is missing."""
    uptime = re.search(r"^uptime (\d+) ms", text, re.M)
    heaps = {m.group(1): int(m.group(2)) for m in re.finditer(r"^heap (\w+): free (\d+)", text, re.M)}
    if uptime is None or not heaps:
        return None
    return Snapshot(int(uptime.group(1)), heaps)


def parse_thread_names(text):
    """The thread names from `kernel thread list` (a line `0x<address> <name>`), sorted."""
    return sorted(m.group(1).strip() for m in re.finditer(r"^ 0x[0-9a-f]+ (.+)$", text, re.M))


def saw_boot(text):
    """The console text holds a boot (ROM banner or Zephyr's boot banner)."""
    return any(marker in text for marker in BOOT_MARKERS)


# Zephyr's fs layer logs every failed open; the loader opens an app's file on /FLASH: first and takes the built-in
# copy when there is none (drive.c), so each start of an app without a file prints this once.
EXPECTED_ERROR_LINES = ("<err> fs: file open error (-2)",)


def error_log_lines(text):
    """The `<err>` log lines of a console text that are no expected one."""
    return [line for line in text.splitlines()
            if "<err>" in line and not any(expected in line for expected in EXPECTED_ERROR_LINES)]


def parse_watchdog_report(text):
    """(channel, timeout in ms) of the boot line that reports a watchdog reset, None when there is none."""
    match = re.search(r"the previous boot ended in a watchdog reset: channel (\w+) not fed for (\d+) ms", text)
    return (match.group(1), int(match.group(2))) if match else None


def saw_watchdog_reset(text):
    """The console text holds the watchdog's own message that it resets the board, or the boot's report of it."""
    return ("watchdog: channel" in text or "ended in a hardware watchdog reset" in text
            or parse_watchdog_report(text) is not None)


def heap_losses(before, after):
    """{heap: bytes lost} for every heap with less free memory after than before."""
    return {name: free - after.heap_free.get(name, 0) for name, free in before.heap_free.items()
            if after.heap_free.get(name, 0) < free}


def parse_vrt_udp_summary(text):
    """The last summary line of vrt_udp: samples received, lost on the network and dropped by the board."""
    match = re.search(r"vrt_udp: (\d+) packets, (\d+) samples; lost on the network: (\d+) packets / (\d+) samples; "
                      r"dropped by the board: (\d+) packets / (\d+) samples", text)
    if match is None:
        return None
    packets, samples, _, network_samples, _, board_samples = (int(value) for value in match.groups())
    return {"packets": packets, "samples": samples, "network_lost_samples": network_samples,
            "board_dropped_samples": board_samples}


def parse_probe_summary(text):
    """The summary line of ws_probe.py: rate, gaps, loss flags, packets."""
    match = re.search(r"rate ([\d.]+) MS/s gaps (\d+) lossflags (\d+) ctx (\d+) avg msg \d+ B packets (\d+)", text)
    if match is None:
        return None
    return {"msps": float(match.group(1)), "gaps": int(match.group(2)), "lossflags": int(match.group(3)),
            "packets": int(match.group(5))}


def lost_fraction(summary):
    """Lost samples (network and board) over the samples of the run."""
    lost = summary["network_lost_samples"] + summary["board_dropped_samples"]
    return lost / max(summary["samples"] + lost, 1)


def vrt_loss_verdict(rate_sps, summary):
    """The empty string when the run is within the limit of its rate, else what is wrong."""
    if summary["samples"] == 0:
        return "no samples received: the stream never started"
    fraction = lost_fraction(summary)
    if rate_sps <= LOSSLESS_UP_TO_SPS:
        limit = 0.0
    else:
        limit = MAX_LOSS_FRACTION_AT_40_MSPS
    if fraction > limit:
        return f"lost {fraction * 100:.5f} % of the samples, limit {limit * 100:.2f} %"
    return ""


# zsdr-web at 80 MS/s: a good web stream loses next to nothing, and its delivery limit is that of the 0.5 % loss of vrt_49_2's start.
WEB_RX80_MIN_DELIVERY = 0.995
# Packets with a loss flag the user accepted at every rate (2026-12-26): one hour of 20 MS/s over USB had 0.011 %.
MAX_WEB_LOSS_FLAG_FRACTION = 0.0005


def web_stream_verdict(rate_sps, summary, min_delivery=0.98):
    """The empty string when the zsdr-web run stayed within its limits and delivered its rate, else what is wrong."""
    problems = []
    if summary["gaps"]:
        problems.append(f"{summary['gaps']} gaps, limit 0")
    if summary["lossflags"] > MAX_WEB_LOSS_FLAG_FRACTION * summary["packets"]:
        problems.append(f"{summary['lossflags']} loss flags in {summary['packets']} packets, "
                        f"limit {MAX_WEB_LOSS_FLAG_FRACTION * 100:.2f} %")
    if summary["msps"] < min_delivery * rate_sps / 1e6:
        problems.append(f"delivered {summary['msps']:.3f} MS/s of {rate_sps / 1e6:.0f}")
    return "; ".join(problems)


def paused_stream_verdict(rate_sps, summary, seconds, pause_s):
    """The empty string when a probe of `seconds` that was stopped for pause_s kept its connection and was fed again
    after: ws_probe ends `seconds` + 3 s after it started, and a stream that went on after the pause delivers about
    (seconds + 3 - pause_s) / (seconds + 3) of the rate on average, one that ended at the pause only 3 s of it; the
    limit is half of the first."""
    if summary is None:
        return "no summary: the connection ended"
    wanted_msps = 0.5 * rate_sps / 1e6 * (seconds - pause_s) / seconds
    if summary["msps"] < wanted_msps:
        return f"averaged {summary['msps']:.3f} MS/s, at least {wanted_msps:.3f} when the stream goes on after the pause"
    return ""


def app_states(apps_json):
    """{name: state} of the body of GET /apps."""
    return {app["name"]: app["state"] for app in json.loads(apps_json)["apps"]}


def state_order_is_starting_then_running(states):
    """The sequence of states seen while an app came up shows `starting` before `running`."""
    return "starting" in states and "running" in states and states.index("starting") < states.index("running")


# ---- The board's HTTP API ----

class Board:
    """The web build's HTTP interface (GET /apps, POST /apps/run and /apps/stop)."""

    def __init__(self, host):
        self.host = host
        self.last_stop_reply = None

    def request(self, path, body=None, timeout_s=8.0):
        """(status, text); status 0 and the error text when the board does not answer."""
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(f"http://{self.host}{path}", data=data, headers={"X-Zsdr-Request": "1"})
        try:
            with urllib.request.urlopen(req, timeout=timeout_s) as reply:
                return reply.status, reply.read().decode(errors="replace")
        except urllib.error.HTTPError as error:
            return error.code, error.read().decode()
        except OSError as error:
            return 0, str(error)

    def download(self, path, limit_s, stop=None):
        """(status, body) of a GET with a limit of limit_s seconds for the whole body; status 0 on an error or when
        the threading.Event `stop` is set. Asks for gzip, as a browser does: the flash volume holds the page gzip-only,
        and the server answers 404 to a client that does not accept it."""
        deadline = time.monotonic() + limit_s
        req = urllib.request.Request(f"http://{self.host}{path}", headers={"Accept-Encoding": "gzip"})
        try:
            with urllib.request.urlopen(req, timeout=10.0) as reply:
                body = bytearray()
                while time.monotonic() < deadline and not (stop is not None and stop.is_set()):
                    chunk = reply.read(65536)
                    if not chunk:
                        return reply.status, bytes(body)
                    body += chunk
                return 0, bytes(body)
        except urllib.error.HTTPError as error:
            return error.code, b""
        except OSError:
            return 0, b""

    def serves(self):
        """The page of apps answers."""
        status, _ = self.request("/", timeout_s=3.0)
        return status == 200

    def apps(self):
        """{name: entry} of GET /apps; empty when the board does not answer (a reply is retried by the caller)."""
        status, text = self.request("/apps")
        if status != 200:
            return {}
        return {app["name"]: app for app in json.loads(text)["apps"]}

    def run(self, name, force):
        return self.request("/apps/run", {"app": name, "force": force})

    def stop(self, name, force):
        return self.request("/apps/stop", {"app": name, "force": force})

    def wait_for(self, condition, limit_s, step_s=0.05):
        """Seconds until condition(apps) holds, None after limit_s."""
        start = time.monotonic()
        while time.monotonic() - start < limit_s:
            if condition(self.apps()):
                return time.monotonic() - start
            time.sleep(step_s)
        return None

    def switch(self, name, limit_s=SWITCH_LIMIT_S, force=True):
        """Open `name` and wait until it alone runs: seconds, None when the request or the wait failed."""
        status, _ = self.run(name, force)
        if status not in (200, 202):
            return None
        return self.wait_for(lambda apps: only_runs(apps, name), limit_s)

    def stop_all(self, limit_s=SWITCH_LIMIT_S):
        """Stop every app that runs, asking again while a stop is refused (a disk command of the app blocks it);
        True when none runs afterwards."""
        start = time.monotonic()
        while time.monotonic() - start < limit_s:
            apps = self.apps()
            if apps and not any(entry["state"] != "stopped" for entry in apps.values()):
                return True
            for name, entry in apps.items():
                if entry["state"] != "stopped":
                    self.last_stop_reply = self.stop(name, True)
            time.sleep(0.5)
        return False


class StatePoller:
    """Polls GET /apps from before a request on, to see the states one app passes through (without repeats)."""

    def __init__(self, board, app):
        self._board, self._app = board, app
        self._states = []
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._poll)

    def _poll(self):
        while not self._stop.is_set():
            entry = self._board.apps().get(self._app)
            if entry and (not self._states or self._states[-1] != entry["state"]):
                self._states.append(entry["state"])

    def start(self):
        self._thread.start()

    def finish(self):
        self._stop.set()
        self._thread.join()
        return self._states


def served_files(sizes):
    """{URL name: size} of a listing of the page's directory. The flash volume holds the page gzip-only ("x.js.gz"), the
    server answers the plain name with that file's bytes (Content-Encoding: gzip), so the size is the stored one."""
    return {name[: -len(".gz")] if name.endswith(".gz") else name: size for name, size in sizes.items()}


class PageLoader:
    """Fetches every file of the page again and again from a thread of its own, as a browser that reloads."""

    def __init__(self, board, sizes, directory="/zsdr-web", file_limit_s=120):
        self._board, self._sizes, self._directory, self._file_limit_s = board, sizes, directory, file_limit_s
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._loop)
        self.files_done = 0
        self.problems = []

    def _loop(self):
        while not self._stop.is_set():
            for name, size in sorted(self._sizes.items(), key=lambda item: item[1]):
                status, body = self._board.download(f"{self._directory}/{name}", self._file_limit_s, self._stop)
                if self._stop.is_set():
                    return
                if (status, len(body)) == (200, size):
                    self.files_done += 1
                else:
                    self.problems.append((name, status, len(body), size))

    def start(self):
        self._thread.start()

    def finish(self):
        """Ends the loop; (files fetched whole, [(name, status, got, wanted)] of the files that failed)."""
        self._stop.set()
        self._thread.join()
        return self.files_done, self.problems


def only_runs(apps, name):
    """`name` runs and no other app is running or starting."""
    return (name in apps and apps[name]["state"] == "running"
            and all(entry["state"] in ("stopped", "failed") for other, entry in apps.items() if other != name))


# ---- The UART shell ----

class Console:
    """The board's UART shell, read all the time by a thread, opened with DTR and RTS low (they hold the strap pins)."""

    def __init__(self, path):
        self._fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self._fd)
        attrs[0] = attrs[1] = attrs[3] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[4] = attrs[5] = termios.B115200
        termios.tcsetattr(self._fd, termios.TCSANOW, attrs)
        lines = termios.TIOCM_DTR | termios.TIOCM_RTS
        fcntl.ioctl(self._fd, termios.TIOCMBIC, lines.to_bytes(4, "little"))
        self._buffer = bytearray()
        self._lock = threading.Lock()
        self._open = True
        self._reader = threading.Thread(target=self._read_forever, daemon=True)
        self._reader.start()

    def _read_forever(self):
        while self._open:
            if not select.select([self._fd], [], [], 0.2)[0]:
                continue
            chunk = os.read(self._fd, 4096)
            with self._lock:
                self._buffer += chunk

    def close(self):
        self._open = False
        self._reader.join()
        os.close(self._fd)

    def mark(self):
        with self._lock:
            return len(self._buffer)

    def text_since(self, mark):
        with self._lock:
            return strip_ansi(self._buffer[mark:].decode(errors="replace"))

    def command(self, line, quiet_s=0.6, limit_s=10.0):
        """Send a shell line; the text printed until the console was quiet for quiet_s."""
        start = self.mark()
        os.write(self._fd, line.encode() + b"\r\n")
        deadline = time.monotonic() + limit_s
        last_size, last_change = start, time.monotonic()
        while time.monotonic() < deadline:
            time.sleep(0.1)
            size = self.mark()
            if size != last_size:
                last_size, last_change = size, time.monotonic()
            elif size > start and time.monotonic() - last_change >= quiet_s:
                break
        return self.text_since(start)

    def send(self, line):
        """Send a shell line without waiting."""
        os.write(self._fd, line.encode() + b"\r\n")

    def wait_for(self, pattern, mark, limit_s):
        """The text since mark once it matches the regular expression, None after limit_s."""
        deadline = time.monotonic() + limit_s
        while time.monotonic() < deadline:
            text = self.text_since(mark)
            if re.search(pattern, text):
                return text
            time.sleep(0.2)
        return None

    def snapshot(self, attempts=3):
        """Uptime, heaps and threads of the host. The shell prints log lines between: parse, retry a broken one."""
        for _ in range(attempts):
            snapshot = parse_info(self.command("multiapp info"))
            if snapshot is not None:
                snapshot.threads = parse_thread_names(self.command("kernel thread list", quiet_s=1.0))
                return snapshot
        raise AssertionError("`multiapp info` printed no uptime and heaps")


# ---- The stream clients ----

class Client:
    """A stream client as a process of its own, in a process group: it can be ended or stopped without a goodbye."""

    def __init__(self, argv, log_path):
        self.log_path = log_path
        self._log = open(log_path, "w")
        self.process = subprocess.Popen(argv, stdout=self._log, stderr=subprocess.STDOUT, start_new_session=True)

    def alive(self):
        return self.process.poll() is None

    def signal_group(self, number):
        try:
            os.killpg(self.process.pid, number)
        except ProcessLookupError:
            pass

    def vanish(self):
        """The client dies at once, without closing anything it opened."""
        self.signal_group(signal.SIGKILL)
        self.process.wait()

    def freeze(self):
        """The process stops reading: its sockets stay open and unanswered."""
        self.signal_group(signal.SIGSTOP)

    def thaw(self):
        """A frozen process reads again."""
        self.signal_group(signal.SIGCONT)

    def finish(self):
        self.signal_group(signal.SIGCONT)
        self.vanish()
        self._log.close()

    def output(self):
        return Path(self.log_path).read_text(errors="replace")


def web_client_argv(host, rate_sps, seconds, recv_limit_s=None):
    """ws_probe; recv_limit_s is the silence it accepts (its default 5 s ends a probe that was frozen for longer)."""
    argv = [sys.executable, str(WS_PROBE), f"ws://{host}/zsdr-web/iq", str(seconds), str(int(rate_sps))]
    return argv + [str(recv_limit_s)] if recv_limit_s is not None else argv


def vrt_client_argv(vrt_udp, host, rate_sps, seconds):
    return [str(vrt_udp), host, "-r", str(int(rate_sps)), "-f", "2.44e9", "-g", "auto", "-t", str(seconds),
            "-o", "/dev/null"]


def libvrt_directory():
    """modules/lib/libvrt of the west workspace that holds this checkout (or of the one ZSDR_LIBVRT names)."""
    named = os.environ.get("ZSDR_LIBVRT")
    if named:
        return Path(named)
    for parent in REPO.parents:
        if (parent / "modules/lib/libvrt/include").is_dir():
            return parent / "modules/lib/libvrt"
    raise FileNotFoundError("modules/lib/libvrt not found above the checkout: set ZSDR_LIBVRT")


def build_vrt_udp(output):
    """Compile vrt_udp as its header says (gcc and libvrt's sources only)."""
    libvrt = libvrt_directory()
    sources = sorted(str(path) for path in (libvrt / "src").glob("vrt_*.c")) + [
        str(libvrt / "src/timestamp_to_calendar.c")]
    subprocess.run(["gcc", "-O2", "-Wall", "-pthread", "-o", str(output), str(VRT_UDP_SOURCE),
                    f"-I{libvrt / 'include'}", f"-I{libvrt / 'src'}", *sources, "-lm"], check=True)
    return output
