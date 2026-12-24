# SPDX-License-Identifier: GPL-3.0-or-later
"""The zsdr-web mock server (apps/zsdr-web/tools/mock_server.py) against the board contract: static files,
/info, the control round trip with the settings epoch, VRT data packets, and install_www.py."""

import gzip
from pathlib import Path
import json
import re
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request

import pytest

from conftest import REPO
from zsdr_web_dist import build_dist

pytest.importorskip("websockets")
pytest.importorskip("numpy")
from websockets.sync.client import connect  # noqa: E402

TOOLS = REPO / "apps/zsdr-web/tools"
RATE = 1000000
TONE_AMPLITUDE = 64
BURST_THRESHOLD = 32          # |sample minus tone| over this is a burst (amplitude 64, noise sigma 1.5)


@pytest.fixture(scope="module")
def www():
    """The fresh Qt dist; the tests that need no dist (install_www refusing an empty one) do not take it."""
    return build_dist()


@pytest.fixture(scope="module")
def mock(www):
    p = subprocess.Popen([sys.executable, str(TOOLS / "mock_server.py"), "--port", "0", "--rate", str(RATE)],
                         stdout=subprocess.PIPE, text=True)
    m = re.search(r":(\d+)/", p.stdout.readline())
    assert m, "mock did not report its port"
    yield int(m.group(1))
    p.terminate()
    p.wait(5)


def get(port, path):
    return urllib.request.urlopen(f"http://127.0.0.1:{port}{path}", timeout=5)


def packets(msg):
    """Split a message into (type, count, bytes) of whole VRT packets."""
    out, pos = [], 0
    while pos < len(msg):
        h = struct.unpack_from(">I", msg, pos)[0]
        n = (h & 0xFFFF) * 4
        out.append((h >> 28, h >> 16 & 15, msg[pos:pos + n]))
        pos += n
    assert pos == len(msg)
    return out


def context_fields(pkt):
    """freq, rate, gain, epoch of a context packet by the CIF0 layout (fields of bits 29, 27, 23, 21, 16)."""
    w = struct.unpack(f">{len(pkt) // 4}I", pkt)
    q = lambda i: struct.unpack(">q", struct.pack(">II", w[i], w[i + 1]))[0] / 2**20
    assert w[6] == 8                       # CIF1: spec compliance enable only
    return q(9), q(12), struct.unpack(">h", struct.pack(">H", w[11] & 0xFFFF))[0] / 128, w[14] & 0xFF


def test_static_and_info(mock, www):
    for name, ctype in (("/", "text/html"), ("/loader.js", "javascript"), ("/zsdr_qt.wasm", "application/wasm"),
                        ("/zsdr_core.wasm", "application/wasm")):
        r = get(mock, name)
        assert ctype in r.headers["Content-Type"]
    assert get(mock, "/").read() == (www / "index.html").read_bytes()
    with pytest.raises(urllib.error.HTTPError) as e:
        get(mock, "/nope")
    assert e.value.code == 404
    with pytest.raises(urllib.error.HTTPError):
        get(mock, "/../../etc/passwd")
    info = json.load(get(mock, "/info"))
    assert info["proto"] == "1.0" and info["formats"] == ["8+8", "4+4"]
    assert 40000000 in info["rates"] and 80000000 in info["rates"] and info["lsb"] == 6
    assert 2000000 in info["rates"] and info["freq_min_hz"] == 2200000000 and info["freq_max_hz"] == 2900000000
    assert "auto" in info["gains"]
    assert info["tone_hz"] == 125000.0 and info["burst_hz"] == -200000.0


def test_control_round_trip(mock):
    with connect(f"ws://127.0.0.1:{mock}/iq") as ws:
        first = ws.recv(timeout=5)
        (typ, _, pkt), = packets(first)
        assert typ == 4
        epoch0 = context_fields(pkt)[3]
        ws.send(json.dumps({"op": "tune", "hz": 2412000000}))
        ws.send(json.dumps({"op": "gain", "db": 30}))
        seen = []
        while len(seen) < 2:
            m = ws.recv(timeout=5)
            if isinstance(m, str):
                ack = json.loads(m)
                assert ack["op"] == "ack"
                ctx = ws.recv(timeout=5)
                (typ, _, pkt), = packets(ctx)
                assert typ == 4
                freq, rate, gain, epoch = context_fields(pkt)
                assert epoch == ack["epoch"]
                seen.append((freq, gain, epoch))
        assert seen[0][0] == 2412000000 and seen[0][2] == epoch0 + 1
        assert seen[1] == (2412000000, 30, epoch0 + 2)
        ws.send(json.dumps({"op": "rate", "sps": 123}))
        while not isinstance(m := ws.recv(timeout=5), str):
            pass
        assert json.loads(m)["op"] == "err"
        ws.send(json.dumps({"op": "gain", "db": "auto"}))
        while not isinstance(m := ws.recv(timeout=5), str):
            pass
        ctx = ws.recv(timeout=5)
        assert context_fields(packets(ctx)[0][2])[2] == -1.0


def test_data_packets(mock):
    with connect(f"ws://127.0.0.1:{mock}/iq") as ws:
        ws.send(json.dumps({"op": "start"}))
        datas = []
        while len(datas) < 100:
            m = ws.recv(timeout=5)
            if isinstance(m, bytes):
                pk = packets(m)
                assert len(pk) == 3 or pk[0][0] == 4           # a ring node of three packets, or one context
                if pk[0][0] == 1:
                    assert len(pk) == 3 and len(m) == 3 * 1384
                    datas += pk
    last_count, last_t = None, None
    for _, count, pkt in datas:
        words = len(pkt) // 4
        hdr, sid, sec, ps_hi, ps_lo = struct.unpack_from(">IIIII", pkt)
        assert hdr >> 26 & 1 and hdr >> 22 & 3 == 1 and hdr >> 20 & 3 == 3     # trailer, UTC seconds, real time ps
        assert words == 5 + 340 + 1 and len(pkt) - 24 == 1360                    # 680 samples of int8 I, Q
        assert struct.unpack_from(">I", pkt, len(pkt) - 4)[0] == 0               # no loss
        t = sec * 10**12 + (ps_hi << 32 | ps_lo)
        if last_count is not None:
            assert count == (last_count + 1) & 15
            assert abs(t - last_t - 680 * 10**12 // RATE) <= 1
        last_count, last_t = count, t


FORMAT_I8, FORMAT_I4 = 0xA00001C7, 0xA00000C3


def test_80_msps_sends_4bit_items_and_says_so(mock):
    """The rate 80 MS/s: the ack carries the lsb, the context the 4 bit payload format, the data one byte a sample."""
    import numpy as np
    with connect(f"ws://127.0.0.1:{mock}/iq") as ws:
        ws.send(json.dumps({"op": "rate", "sps": 80000000}))
        while not isinstance(ack := ws.recv(timeout=5), str):
            pass
        assert json.loads(ack)["lsb"] == 6
        context = packets(ws.recv(timeout=5))[0][2]
        assert context_fields(context)[1] == 80000000
        assert FORMAT_I4 in struct.unpack(f">{len(context) // 4}I", context)
        ws.send(json.dumps({"op": "start"}))
        while not isinstance(ack := ws.recv(timeout=5), str):
            pass
        assert json.loads(ack)["lsb"] == 6
        while not (pk := [p for p in packets(m)] if isinstance(m := ws.recv(timeout=5), bytes) else [])\
                or pk[0][0] != 1:
            pass
        payload = np.frombuffer(pk[0][2][20:-4], dtype=np.uint8)
        assert len(payload) == 1360                                  # 1360 samples of one byte
        i_nibbles = (payload >> 4).astype(np.int8)
        i_values = np.where(i_nibbles > 7, i_nibbles - 16, i_nibbles)
        assert i_values.max() <= 7 and i_values.min() >= -8
        # the tone is half of full scale, 64 of 128 counts: 4 of 8 in a 4 bit window at lsb 6
        assert 3 <= i_values.max() <= 6 and -6 <= i_values.min() <= -3
        ws.send(json.dumps({"op": "rate", "sps": 40000000}))
        while not isinstance(ack := ws.recv(timeout=5), str):
            pass
        assert "lsb" not in json.loads(ack)
        context = packets(ws.recv(timeout=5))[0][2]
        assert FORMAT_I8 in struct.unpack(f">{len(context) // 4}I", context)


def test_80_msps_ack_names_the_window_only_with_the_automatic_gain(mock):
    """A fixed gain: the ack omits the lsb (the page then reads dB of full scale, not the window of an earlier ack)."""
    with connect(f"ws://127.0.0.1:{mock}/iq") as ws:
        def ack_of(command):
            ws.send(json.dumps(command))
            while not isinstance(ack := ws.recv(timeout=5), str):
                pass
            return json.loads(ack)

        assert ack_of({"op": "rate", "sps": 80000000})["lsb"] == 6
        assert "lsb" not in ack_of({"op": "gain", "db": 3})
        assert ack_of({"op": "gain", "db": "auto"})["lsb"] == 6


def read_samples_after_start(ws, count):
    """The first `count` complex samples of the stream after a start (sample index 0 is the time base)."""
    import numpy as np
    ws.send(json.dumps({"op": "start"}))
    chunks, have = [], 0
    while have < count:
        m = ws.recv(timeout=5)
        if not isinstance(m, bytes):
            continue
        for typ, _, pkt in packets(m):
            if typ == 1:
                raw = np.frombuffer(pkt[20:-4], dtype=np.int8).astype(float)
                chunks.append(raw[0::2] + 1j * raw[1::2])
                have += len(chunks[-1])
    return np.concatenate(chunks)[:count]


def run_lengths(flags):
    """Lengths of the runs of True in a boolean array."""
    import numpy as np
    edges = np.diff(np.concatenate(([0], flags.astype(int), [0])))
    return np.flatnonzero(edges < 0) - np.flatnonzero(edges > 0)


def test_bursts_are_short_and_random(mock):
    """Besides the tone the stream has bursts of 100 to 400 us: with the tone removed their envelope is
    what is left, one run of samples above the threshold per burst."""
    import numpy as np
    seconds = 3
    with connect(f"ws://127.0.0.1:{mock}/iq", max_size=None) as ws:
        iq = read_samples_after_start(ws, seconds * RATE)
    tone = TONE_AMPLITUDE * np.exp(2j * np.pi * 125000 * np.arange(len(iq)) / RATE)
    lengths_us = run_lengths(np.abs(iq - tone) > BURST_THRESHOLD) * 1e6 / RATE
    assert len(lengths_us) >= 3, lengths_us
    assert lengths_us.min() >= 95 and lengths_us.max() <= 405, lengths_us
    assert len(set(lengths_us)) > 1


def test_second_client_replaces_first(mock):
    """The newest client wins: the first gets close code 4001, the second streams."""
    from websockets.exceptions import ConnectionClosed
    with connect(f"ws://127.0.0.1:{mock}/iq", max_size=None) as first:
        first.recv(timeout=5)
        with connect(f"ws://127.0.0.1:{mock}/iq", max_size=None) as second:
            second.recv(timeout=5)
            with pytest.raises(ConnectionClosed):
                while True:
                    first.recv(timeout=5)
            assert first.protocol.close_code == 4001
            assert first.protocol.close_reason == "replaced"
            second.recv(timeout=5)


def test_three_clients_in_quick_succession(mock):
    """A and B are both replaced (4001) even when C arrives during A's close handshake; C streams."""
    from websockets.exceptions import ConnectionClosed
    url = f"ws://127.0.0.1:{mock}/iq"
    with connect(url, max_size=None) as a, connect(url, max_size=None) as b, connect(url, max_size=None) as c:
        for old in (a, b):
            with pytest.raises(ConnectionClosed):
                while True:
                    old.recv(timeout=5)
            assert old.protocol.close_code == 4001
            assert old.protocol.close_reason == "replaced"
        c.recv(timeout=5)


def test_install_www(tmp_path, www):
    inst = load_install()
    written = inst.install(www, tmp_path)
    for f in www.iterdir():
        assert (tmp_path / f.name).read_bytes() == f.read_bytes()
        if f.suffix in (".html", ".js", ".css", ".wasm"):
            assert gzip.decompress((tmp_path / (f.name + ".gz")).read_bytes()) == f.read_bytes()
    assert tmp_path / "dsp_worker.js.gz" in written
    assert tmp_path / "rx_worker.js.gz" in written
    assert tmp_path / "zsdr_core.wasm.gz" in written


def test_install_www_gzip_only_writes_the_compressible_files_as_gz_alone(tmp_path):
    # A made-up dist: the real one needs the Qt and emscripten toolchain.
    dist, out = tmp_path / "dist", tmp_path / "out"
    dist.mkdir()
    files = {"index.html": b"<html>" + b"a" * 4000, "zsdr_core.wasm": b"\0asm" * 3000, "app.js": b"x = 1;\n" * 500,
             "logo.png": bytes(range(256))}
    for name, data in files.items():
        (dist / name).write_bytes(data)
    written = load_install().install(dist, out, gzip_only=True)
    for name, data in files.items():
        if name.endswith(".png"):
            assert (out / name).read_bytes() == data
            assert not (out / (name + ".gz")).exists()
        else:
            assert not (out / name).exists(), name
            assert gzip.decompress((out / (name + ".gz")).read_bytes()) == data
    assert out / "index.html.gz" in written and out / "index.html" not in written
    # the default keeps both
    both = load_install().install(dist, tmp_path / "both")
    assert tmp_path / "both" / "index.html" in both and tmp_path / "both" / "index.html.gz" in both


def tiny_dist(tmp_path):
    dist = tmp_path / "dist"
    dist.mkdir()
    (dist / "index.html").write_bytes(b"<html>" + b"a" * 4000)
    (dist / "zsdr_core.wasm").write_bytes(b"\0asm" * 3000)
    return dist


def test_install_www_gzip_only_removes_a_stale_plain_file_with_a_gz_twin(tmp_path):
    dist, out = tiny_dist(tmp_path), tmp_path / "out"
    load_install().install(dist, out)   # an earlier install with the originals
    assert (out / "index.html").exists()
    load_install().install(dist, out, gzip_only=True)
    assert not (out / "index.html").exists() and not (out / "zsdr_core.wasm").exists()
    assert (out / "index.html.gz").is_file() and (out / "zsdr_core.wasm.gz").is_file()


def test_install_www_gzip_only_refuses_a_dist_without_the_required_files(tmp_path):
    dist = tiny_dist(tmp_path)
    (dist / "zsdr_core.wasm").unlink()
    with pytest.raises(SystemExit, match="zsdr_core.wasm"):
        load_install().install(dist, tmp_path / "out", gzip_only=True)
    assert not (tmp_path / "out").exists()


def run_install_cli(tmp_path, *flags):
    tmp_path.mkdir(exist_ok=True)
    dist = tiny_dist(tmp_path)
    tool = Path(__file__).resolve().parents[2] / "apps/zsdr-web/tools/install_www.py"
    subprocess.run([sys.executable, str(tool), *flags, "--www", str(dist), str(tmp_path / "t")], check=True,
                   capture_output=True)
    return tmp_path / "t"


def test_install_www_cli_is_gzip_only_for_both_layouts(tmp_path):
    target = run_install_cli(tmp_path) / "zsdr-web"
    assert (target / "index.html.gz").is_file() and not (target / "index.html").exists()
    alone = run_install_cli(tmp_path / "s", "--standalone")
    assert (alone / "index.html.gz").is_file() and not (alone / "index.html").exists()


def test_install_www_cli_keeps_the_originals_on_request(tmp_path):
    assert (run_install_cli(tmp_path, "--with-originals") / "zsdr-web" / "index.html").is_file()
    assert (run_install_cli(tmp_path / "s", "--standalone", "--with-originals") / "index.html").is_file()


def test_install_www_refuses_unbuilt_dist(tmp_path):
    empty = tmp_path / "dist"
    empty.mkdir()
    with pytest.raises(SystemExit, match="build the web app first"):
        load_install().install(empty, tmp_path / "out")
    assert not (tmp_path / "out").exists()


def load_install():
    from conftest import load
    return load("apps/zsdr-web/tools/install_www.py")


def test_install_www_writes_into_the_zsdr_web_folder_unless_standalone(tmp_path, www):
    for flags, folder in (([], tmp_path / "multi" / "zsdr-web"), (["--standalone"], tmp_path / "alone")):
        target = folder.parent if flags == [] else folder
        subprocess.run([sys.executable, str(TOOLS / "install_www.py"), "--www", str(www), str(target), *flags],
                       check=True, capture_output=True)
        assert (folder / "index.html.gz").is_file()
    assert not (tmp_path / "alone" / "zsdr-web").exists()


@pytest.mark.parametrize("given, expected", [
    ("192.168.1.5", "ws://192.168.1.5/iq"),
    ("http://192.168.1.5/", "ws://192.168.1.5/iq"),
    ("http://192.168.1.5", "ws://192.168.1.5/iq"),
    ("http://192.168.1.5/zsdr-web/", "ws://192.168.1.5/zsdr-web/iq"),
    ("ws://192.168.1.5/zsdr-web/iq", "ws://192.168.1.5/zsdr-web/iq"),
])
def test_ws_probe_finds_the_iq_of_the_page_directory(given, expected):
    from conftest import load
    assert load("apps/zsdr-web/tools/ws_probe.py").normalize_url(given) == expected


MULTIAPP_START_WAIT_S = 3


def request_json(url, body=None, header=True):
    headers = {"Content-Type": "application/json", **({"X-Zsdr-Request": "1"} if header else {})}
    req = urllib.request.Request(url, data=None if body is None else json.dumps(body).encode(), headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=5) as response:
            return response.status, json.load(response)
    except urllib.error.HTTPError as error:
        return error.code, json.load(error)


def test_the_multiapp_mock_lists_runs_and_stops_the_page_app(www):
    p = subprocess.Popen([sys.executable, str(TOOLS / "mock_server.py"), "--port", "0", "--multiapp", "--www", str(www),
                          "--running", "vrt_49_2", "--in-use-by", "10.0.0.5", "--start-ms", "10", "--stop-ms", "10"],
                         stdout=subprocess.PIPE, text=True)
    try:
        base = f"http://127.0.0.1:{re.search(r':(\d+)/', p.stdout.readline()).group(1)}/"
        apps = {app["name"]: app for app in request_json(base + "apps")[1]["apps"]}
        assert apps["vrt_49_2"]["state"] == "running" and apps["vrt_49_2"]["user"] == "10.0.0.5"
        assert request_json(base + "zsdr-web/info")[0] == 503   # stopped
        assert request_json(base + "apps/run", {"app": "zsdr_web", "force": False}, header=False)[0] == 403
        status, body = request_json(base + "apps/run", {"app": "zsdr_web", "force": False})
        assert (status, body["error"], body["user"]) == (409, "in use", "10.0.0.5")
        assert request_json(base + "apps/run", {"app": "zsdr_web", "force": True})[0] == 202
        deadline = time.time() + MULTIAPP_START_WAIT_S
        while request_json(base + "zsdr-web/info")[0] != 200 and time.time() < deadline:
            time.sleep(0.05)
        assert request_json(base + "zsdr-web/info")[0] == 200
        assert {app["name"]: app["state"] for app in request_json(base + "apps")[1]["apps"]}["vrt_49_2"] == "stopped"
    finally:
        p.terminate()
        p.wait(5)
