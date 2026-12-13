# SPDX-License-Identifier: GPL-3.0-or-later
"""The C core of zsdr-web (web/zsdr-core/core), built natively and loaded through ctypes, against numpy.

Also checks the wasm build when clang and wasm-ld are available: no imports, size under 50 KB.

Working command (NixOS, from the repository root; the toolchain is for the wasm test, it skips without):
  nix-shell -p 'python3.withPackages(p:[p.numpy p.pytest])' gnumake gcc \\
    --run 'python3 -m pytest -q tests/host/test_zsdr_core.py'
  nix-shell web/zsdr-core/shell.nix --run 'python3 -m pytest -q tests/host/test_zsdr_core.py'   # with the wasm test
"""

import ctypes
import os
import shutil
import subprocess
import sys

import pytest

from conftest import REPO

np = pytest.importorskip("numpy")

WEB = REPO / "web/zsdr-core"
sys.path.insert(0, str(REPO / "apps/zsdr-web/tools"))
import vrt_build  # noqa: E402

SIZES = [256, 512, 1024, 2048, 4096, 8192]
RATE_HZ = 1_000_000
ROWS_PER_S = 1000          # one frame per row at 1 MS/s and 1024 points
FREQ_HZ = 2_437_000_000
WINDOW_HANN = 1
STAT = {name: i for i, name in enumerate(
    "packets bytes samples gaps loss parse_errors frames_analysed frames_dropped rows rows_lost samples_gated "
    "epoch freq_hz rate_hz gain_db failed contexts samples_discarded stream_time_s".split())}
MAX_PACKET_SAMPLES = 340   # keeps a packet inside the 8 word prefix handling and below one MTU


def load_core(path):
    core = ctypes.CDLL(str(path))
    core.zsdr_configure.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_double]
    core.zsdr_configure.restype = ctypes.c_int32
    core.zsdr_input_buffer.restype = ctypes.c_void_p
    core.zsdr_push_vrt.argtypes = core.zsdr_drop_vrt.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    core.zsdr_push_vrt.restype = core.zsdr_drop_vrt.restype = ctypes.c_uint32
    core.zsdr_expect_epoch.argtypes = [ctypes.c_uint32]
    core.zsdr_row_max_db.argtypes = core.zsdr_row_mean_db.argtypes = [ctypes.c_uint32]
    core.zsdr_row_max_db.restype = core.zsdr_row_mean_db.restype = ctypes.POINTER(ctypes.c_float)
    core.zsdr_stats.restype = ctypes.POINTER(ctypes.c_double)
    core.zsdr_frames_per_row.restype = ctypes.c_uint32
    return core


def libvrt_dir():
    """The libvrt checkout the Makefile will find, as an absolute path (the Makefile runs in another directory, so a
    relative LIBVRT would not do), or skip the test."""
    # The Makefile's own search (west workspace or worktree) or LIBVRT=<directory> (CI fetches it there).
    env = os.environ.get("LIBVRT")
    candidates = [os.path.abspath(env)] if env else []
    candidates += [str(REPO.parents[n] / "modules/lib/libvrt") for n in (0, 2)]
    for candidate in candidates:
        if os.path.isdir(candidate):
            return candidate
    pytest.skip("no libvrt checkout (west workspace modules/lib/libvrt, or set LIBVRT)")


@pytest.fixture(scope="module")
def lib():
    if not shutil.which("make") or not shutil.which("cc"):
        pytest.skip("no make or cc")
    libvrt = libvrt_dir()
    done = subprocess.run(["make", "-C", str(WEB), "native"], capture_output=True, text=True,
                          env={**os.environ, "LIBVRT": libvrt})
    assert done.returncode == 0, done.stdout + done.stderr
    return load_core(WEB / "build/libzsdr_core.so")


class Core:
    """One configured core: feeds VRT messages, reads rows and counters."""

    def __init__(self, lib, size=1024, window=0, rows_per_s=ROWS_PER_S, rate=RATE_HZ):
        self.lib, self.size = lib, size
        assert lib.zsdr_configure(size, window, rows_per_s, rate) == 0
        self.data_count = self.context_count = 0
        self.address = lib.zsdr_input_buffer()

    def books(self):
        """Samples that are in no frame yet: the open partial frame. Must be 0 to size - 1."""
        frames = self.stat("frames_analysed") + self.stat("frames_dropped")
        return self.stat("samples") - frames * self.size - self.stat("samples_discarded")

    def stat(self, name):
        return self.lib.zsdr_stats()[STAT[name]]

    def send(self, message, drop=False):
        """Copy a message into the input buffer, push it, return the finished rows as (max, mean) arrays."""
        ctypes.memmove(self.address, message, len(message))
        call = self.lib.zsdr_drop_vrt if drop else self.lib.zsdr_push_vrt
        count = call(self.address, len(message))
        return [(np.ctypeslib.as_array(self.lib.zsdr_row_max_db(i), (self.size,)).copy(),
                 np.ctypeslib.as_array(self.lib.zsdr_row_mean_db(i), (self.size,)).copy()) for i in range(count)]

    def data(self, iq, lost=False):
        """VRT data packets for int8 samples iq of shape (n, 2), split to packets of at most 340 samples."""
        out = b""
        for start in range(0, len(iq), MAX_PACKET_SAMPLES):
            chunk = iq[start:start + MAX_PACKET_SAMPLES]
            out += vrt_build.data_packet(self.data_count, 1, 0, chunk.astype(np.int8).tobytes(), lost)
            self.data_count = (self.data_count + 1) & 15
        return out

    def context(self, epoch, rate=RATE_HZ, changed=True, failed=False):
        pkt = vrt_build.context_packet(self.context_count, FREQ_HZ, rate, 20, 1, 0, changed, epoch, failed)
        self.context_count = (self.context_count + 1) & 15
        return pkt


def random_iq(count, seed=1, amplitude=60):
    return np.random.default_rng(seed).integers(-amplitude, amplitude, (count, 2)).astype(np.int8)


def reference_db(iq, window):
    """dB relative to a full scale tone, fftshifted: |FFT(w x / 128)|^2 / (sum w)^2."""
    x = (iq[:, 0] + 1j * iq[:, 1]) / 128.0
    spectrum = np.fft.fftshift(np.fft.fft(x * window))
    return 10 * np.log10(np.abs(spectrum) ** 2 / window.sum() ** 2 + 1e-12)


def hann(size):
    return 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(size) / size)


@pytest.mark.parametrize("size", SIZES)
def test_fft_matches_numpy(lib, size):
    core = Core(lib, size, rows_per_s=1000, rate=size * 1000)
    iq = random_iq(size)
    (row_max, row_mean), = core.send(core.data(iq))
    expected = reference_db(iq, np.ones(size))
    assert np.max(np.abs(row_max - expected)) < 0.01
    assert np.array_equal(row_max, row_mean)


def test_hann_window_and_tone_position(lib):
    size, bin_offset = 1024, 100
    core = Core(lib, size, window=WINDOW_HANN, rate=size * 1000)
    n = np.arange(size)
    tone = np.exp(2j * np.pi * bin_offset * n / size) * 64
    iq = np.stack([tone.real, tone.imag], axis=1).round().astype(np.int8)
    (row_max, _), = core.send(core.data(iq))
    assert np.argmax(row_max) == size // 2 + bin_offset
    expected = reference_db(iq, hann(size))
    assert np.max(np.abs(row_max - expected)[expected > -100]) < 0.01   # float32 noise limits the far skirts
    assert row_max.max() == pytest.approx(-6.02, abs=0.1)   # amplitude 64 of 128, a full length coherent bin


def test_db_error_bound_over_dynamic_range(lib):
    """Weak bins beside a strong tone: the dB error stays small down to -100 dB."""
    size = 4096
    core = Core(lib, size, window=WINDOW_HANN, rate=size * 1000)
    n = np.arange(size)
    tone = 100 * np.exp(2j * np.pi * 333.37 * n / size)
    noise = np.random.default_rng(3).normal(0, 0.4, (size, 2))
    iq = np.round(np.stack([tone.real, tone.imag], axis=1) + noise).astype(np.int8)
    (row_max, _), = core.send(core.data(iq))
    expected = reference_db(iq, hann(size))
    valid = expected > -100
    assert valid.sum() > size // 2
    assert np.max(np.abs(row_max - expected)[valid]) < 0.05


def test_every_sample_is_analysed(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    fed = 0
    for chunk in (10, 340, 8, 1000, 256, 4, 5000):   # even: a packet holds whole 32 bit words
        core.send(core.data(random_iq(chunk)))
        fed += chunk
    assert core.stat("samples") == fed
    assert core.stat("frames_analysed") == fed // size
    assert 0 <= core.books() < size


def test_burst_of_one_frame_shows_in_max_row(lib):
    """Eight frames make a row; a hot frame lifts max by its full level but mean by 10 log10(8) less."""
    size, frames = 1024, 8
    core = Core(lib, size, rows_per_s=RATE_HZ // (frames * size))
    assert lib.zsdr_frames_per_row() == frames
    quiet = random_iq(size * frames, amplitude=2)
    n = np.arange(size)
    burst = np.stack([100 * np.cos(2 * np.pi * 50 * n / size), 100 * np.sin(2 * np.pi * 50 * n / size)], axis=1)
    quiet[3 * size:4 * size] = np.round(burst)
    (row_max, row_mean), = core.send(core.data(quiet))
    peak = size // 2 + 50
    assert row_max[peak] > -10
    assert row_mean[peak] == pytest.approx(row_max[peak] - 10 * np.log10(frames), abs=0.5)
    assert core.stat("frames_analysed") == frames


def test_drop_counts_frames_and_keeps_rows_timed(lib):
    size, frames = 512, 4
    core = Core(lib, size, rows_per_s=RATE_HZ // (frames * size))
    message = core.data(random_iq(size * frames * 2))
    assert core.send(message, drop=True) == []
    assert core.stat("frames_dropped") == frames * 2
    assert core.stat("frames_analysed") == 0
    rows = core.send(core.data(random_iq(size * frames)))
    assert len(rows) == 1
    assert core.stat("samples") == size * frames * 3
    assert core.stat("frames_analysed") + core.stat("frames_dropped") == frames * 3


def test_packet_counter_gaps_and_sample_loss(lib):
    core = Core(lib, 256)
    first = core.data(random_iq(100))
    core.data_count = (core.data_count + 3) & 15      # three packets never arrive
    after_gap = core.data(random_iq(100))
    lossy = core.data(random_iq(100), lost=True)
    for message in (first, after_gap, lossy):
        core.send(message)
    assert core.stat("packets") == 3
    assert core.stat("gaps") == 3
    assert core.stat("loss") == 1
    assert core.stat("parse_errors") == 0


def test_malformed_input_counts_parse_error(lib):
    core = Core(lib, 256)
    good = core.data(random_iq(100))
    core.send(good[:-8])                              # cut short
    core.send(b"\x10\x00\x00\x00" + bytes(12))        # size 0 words
    assert core.stat("parse_errors") == 2
    assert core.stat("samples") == 0


def test_context_sets_rate_epoch_and_gates_samples(lib):
    core = Core(lib, 256, rate=2_000_000)
    core.send(core.context(epoch=4, rate=1_000_000))
    assert core.stat("rate_hz") == 1_000_000
    assert core.stat("freq_hz") == FREQ_HZ
    assert core.stat("epoch") == 4
    assert core.stat("gain_db") == 20
    lib.zsdr_expect_epoch(5)
    core.send(core.data(random_iq(300)))              # from before the change
    assert core.stat("samples_gated") == 300 and core.stat("samples") == 0
    core.send(core.context(epoch=5))
    core.send(core.data(random_iq(300)))
    assert core.stat("samples") == 300
    assert core.stat("epoch") == 5


def test_drop_with_a_remainder_then_analyse_keeps_the_books(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.data(random_iq(300)), drop=True)
    assert core.stat("frames_dropped") == 1 and core.books() == 44
    core.send(core.data(random_iq(300)))              # 212 complete the dropped frame, 88 start an analysed one
    assert core.stat("frames_dropped") == 2 and core.stat("frames_analysed") == 0 and core.books() == 88
    core.send(core.data(random_iq(168)))
    assert core.stat("frames_analysed") == 1 and core.books() == 0
    core.send(core.data(random_iq(100)), drop=True)   # analysed partial frame then a drop: all dropped
    assert core.books() == 100 and core.stat("samples") == 868


def test_books_balance_across_an_epoch_change(lib):
    size = 256
    core = Core(lib, size, rows_per_s=1000, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    rows = core.send(core.data(random_iq(size * 3 + 100)))
    assert core.stat("frames_analysed") == 3 and core.books() == 100
    lib.zsdr_expect_epoch(2)
    core.send(core.data(random_iq(50)))               # gated: in no counter of the books
    rows = core.send(core.context(epoch=2, rate=size * 1000))
    assert core.stat("samples_discarded") == 100 and core.books() == 0
    core.send(core.data(random_iq(size + 10)))
    assert core.stat("frames_analysed") == 4 and core.books() == 10
    assert core.stat("samples_gated") == 50


def test_a_settings_change_publishes_the_partial_row(lib):
    size = 256
    core = Core(lib, size, rows_per_s=1, rate=size * 1000)   # 1000 frames per row: never full by itself
    core.send(core.context(epoch=1, rate=size * 1000))
    assert core.send(core.data(random_iq(size * 3))) == []
    rows = core.send(core.context(epoch=2, rate=size * 1000))
    assert len(rows) == 1 and core.stat("rows") == 1


def test_a_local_configure_keeps_the_wait_for_the_epoch_of_an_ack(lib):
    core = Core(lib, 256, rate=256_000)
    core.send(core.context(epoch=1, rate=256_000))
    lib.zsdr_expect_epoch(2)
    assert lib.zsdr_configure(512, 0, ROWS_PER_S, 256_000) == 0   # a display change between the ack and the context
    core.size = 512
    core.send(core.data(random_iq(300)))              # still epoch 1: must stay gated
    assert core.stat("samples") == 0 and core.stat("samples_gated") == 300
    core.send(core.context(epoch=2, rate=256_000))
    core.send(core.data(random_iq(300)))
    assert core.stat("samples") == 300


def test_a_new_connection_ends_the_wait_for_an_epoch(lib):
    core = Core(lib, 256, rate=256_000)
    lib.zsdr_expect_epoch(2)
    lib.zsdr_reset_stream()
    core.send(core.data(random_iq(300)))
    assert core.stat("samples") == 300


def test_a_new_connection_reports_no_context_until_its_own_arrives(lib):
    core = Core(lib, 256, rate=256_000)
    core.send(core.context(epoch=1, rate=256_000))
    assert core.stat("contexts") == 1
    lib.zsdr_reset_stream()
    assert core.stat("contexts") == 0                 # a stale reading must not look like a fresh context
    assert core.stat("epoch") == 1                    # what the radio last said stays: the next context repeats it
    assert core.stat("freq_hz") == FREQ_HZ
    core.send(core.context(epoch=1, rate=256_000))
    assert core.stat("contexts") == 1


def test_gaps_and_loss_of_an_epoch_change_are_not_counted(lib):
    """The board drops its old buffers on a change and flags loss and a counter jump on the next packet."""
    core = Core(lib, 256, rate=256_000)
    core.send(core.context(epoch=1, rate=256_000))
    core.send(core.data(random_iq(100)))
    lib.zsdr_expect_epoch(2)
    core.send(core.data(random_iq(100)))              # old epoch, gated
    core.send(core.context(epoch=2, rate=256_000))
    core.data_count = (core.data_count + 5) & 15      # the board dropped buffers
    core.send(core.data(random_iq(100), lost=True))
    assert core.stat("gaps") == 0 and core.stat("loss") == 0
    core.data_count = (core.data_count + 2) & 15      # genuine loss inside the new epoch
    core.send(core.data(random_iq(100), lost=True))
    assert core.stat("gaps") == 2 and core.stat("loss") == 1


def test_stream_time_follows_the_time_stamp_of_accepted_data(lib):
    core = Core(lib, 256, rate=256_000)
    core.send(core.context(epoch=1, rate=256_000))
    core.send(vrt_build.data_packet(0, 7, 250_000_000_000, random_iq(100).tobytes()))
    assert core.stat("stream_time_s") == pytest.approx(7.25)
    lib.zsdr_expect_epoch(2)
    core.send(vrt_build.data_packet(1, 9, 0, random_iq(100).tobytes()))
    assert core.stat("stream_time_s") == pytest.approx(7.25), "gated data must not move the stream clock"


def test_failed_context_ends_the_wait(lib):
    core = Core(lib, 256)
    lib.zsdr_expect_epoch(9)
    core.send(core.context(epoch=9, failed=True))
    assert core.stat("failed") == 1
    core.send(core.data(random_iq(100)))
    assert core.stat("samples") == 100


def test_rejects_bad_configuration(lib):
    assert lib.zsdr_configure(1000, 0, 30, RATE_HZ) < 0
    assert lib.zsdr_configure(128, 0, 30, RATE_HZ) < 0
    assert lib.zsdr_configure(16384, 0, 30, RATE_HZ) < 0
    assert lib.zsdr_configure(1024, 9, 30, RATE_HZ) < 0
    assert lib.zsdr_configure(1024, 0, 0, RATE_HZ) < 0
    assert lib.zsdr_configure(0, 0, 30, RATE_HZ) < 0
    assert lib.zsdr_configure(1024, 0, 30, 0) < 0


def test_refused_configure_keeps_the_last_good_one(lib):
    core = Core(lib, 512, rate=512 * 1000)
    assert lib.zsdr_configure(0, 1, 30, RATE_HZ) < 0
    rows = core.send(core.data(random_iq(512)))
    assert len(rows) == 1 and core.stat("frames_analysed") == 1


def test_push_without_any_good_configuration_returns(lib, tmp_path):
    fresh = tmp_path / "fresh.so"
    shutil.copy(WEB / "build/libzsdr_core.so", fresh)
    unconfigured = load_core(fresh)                  # a second copy of the library: no configure has run
    core = Core.__new__(Core)
    core.lib, core.size, core.data_count, core.context_count = unconfigured, 1024, 0, 0
    core.address = unconfigured.zsdr_input_buffer()
    assert unconfigured.zsdr_configure(0, 0, 0, 0) < 0
    for drop in (False, True):
        assert core.send(core.data(random_iq(1000)), drop=drop) == []
    assert core.stat("samples") == 0 and core.stat("frames_analysed") == 0


# The wasm build: needs clang with the wasm32 target and wasm-ld (web/zsdr-core/shell.nix).

def wasm_sections(data):
    """(section id, payload) of a wasm module."""
    pos, sections = 8, []
    while pos < len(data):
        section_id, pos = data[pos], pos + 1
        size, pos = read_leb(data, pos)
        sections.append((section_id, data[pos:pos + size]))
        pos += size
    return sections


def read_leb(data, pos):
    value = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, pos


def read_name(data, pos):
    size, pos = read_leb(data, pos)
    return data[pos:pos + size].decode(), pos + size


def wasm_names(data, section_id):
    """Names of the entries (module, name for imports) of the import or export section."""
    names = []
    for found, payload in wasm_sections(data):
        if found != section_id:
            continue
        count, pos = read_leb(payload, 0)
        for _ in range(count):
            first, pos = read_name(payload, pos)
            if section_id == 2:
                second, pos = read_name(payload, pos)
                first = f"{first}.{second}"
            kind = payload[pos]
            pos += 1
            if section_id == 2 and kind == 2:       # memory import: limits follow
                flags, pos = read_leb(payload, pos)
                _, pos = read_leb(payload, pos)
                if flags & 1:
                    _, pos = read_leb(payload, pos)
            else:
                _, pos = read_leb(payload, pos)
            names.append(first)
    return names


@pytest.fixture(scope="module")
def wasm():
    if not shutil.which("clang") or not shutil.which("wasm-ld"):
        pytest.skip("no clang with wasm-ld (nix-shell web/zsdr-core/shell.nix)")
    libvrt = libvrt_dir()
    done = subprocess.run(["make", "-C", str(WEB), "dist/zsdr_core.wasm"], capture_output=True, text=True,
                          env={**os.environ, "LIBVRT": libvrt})
    assert done.returncode == 0, done.stdout + done.stderr
    return (WEB / "dist/zsdr_core.wasm").read_bytes()


def test_wasm_has_no_imports_and_the_api_exports(wasm):
    assert wasm_names(wasm, 2) == []
    exported = set(wasm_names(wasm, 7))
    header = (WEB / "core/zsdr_core.h").read_text()
    api = {line.split("(")[0].split()[-1].lstrip("*") for line in header.splitlines() if line.startswith("ZSDR_API ")}
    assert api and api <= exported, api - exported
    assert "memory" in exported


def test_wasm_is_small(wasm):
    assert len(wasm) < 50 * 1024
