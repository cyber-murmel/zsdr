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
import struct
import subprocess
import sys
import time

import pytest

from conftest import REPO

np = pytest.importorskip("numpy")

WEB = REPO / "web/zsdr-core"
sys.path.insert(0, str(REPO / "apps/zsdr-web/tools"))
import vrt_build  # noqa: E402

SIZES = [256, 512, 1024, 2048, 4096, 8192]
RATE_HZ = 1_000_000
RATE_4BIT_HZ = 80_000_000
FORMAT_I8, FORMAT_I4 = 0xA00001C7, 0xA00000C3
FORMAT_ODD = 0xA0000145    # items of 6 bits: neither the 8+8 nor the 4+4 of the board
ROWS_PER_S = 1000          # one frame per row at 1 MS/s and 1024 points
FREQ_HZ = 2_437_000_000
WINDOW_HANN = 1
STAT = {name: i for i, name in enumerate(
    "packets bytes samples gaps loss parse_errors frames_analysed frames_dropped rows rows_lost samples_gated "
    "epoch freq_hz rate_hz gain_db failed contexts samples_discarded stream_time_s item_bits format_errors frame_breaks".split())}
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
    core.zsdr_set_lsb.argtypes = [ctypes.c_int32]
    core.zsdr_full_scale_counts.argtypes = [ctypes.c_uint32, ctypes.c_int32]
    core.zsdr_full_scale_counts.restype = ctypes.c_float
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
        lib.zsdr_reset_stream()   # the format and the lsb of the last test's connection are not this one's
        lib.zsdr_set_lsb(0)
        assert lib.zsdr_configure(size, window, rows_per_s, rate) == 0
        self.data_count = self.context_count = 0
        self.stream_rate_hz = rate   # the rate the time stamps of the packets advance by
        self.sent_samples = 0        # samples in all packets built so far: the stream's clock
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

    def data(self, iq, lost=False, bytes_per_sample=2):
        """VRT data packets for int8 samples iq of shape (n, 2), split to packets of at most 340 samples. With
        bytes_per_sample 1 only the first column is sent (the packed bytes of data4). Each packet is stamped with the
        time of its first sample, so a stream built here is continuous unless the test skips samples or packets."""
        out = b""
        for start in range(0, len(iq), MAX_PACKET_SAMPLES):
            chunk = iq[start:start + MAX_PACKET_SAMPLES, :bytes_per_sample]
            seconds, remainder_samples = divmod(self.sent_samples, self.stream_rate_hz)
            picoseconds = remainder_samples * 1_000_000_000_000 // self.stream_rate_hz
            out += vrt_build.data_packet(self.data_count, 1 + seconds, picoseconds, chunk.astype(np.int8).tobytes(),
                                         lost)
            self.data_count = (self.data_count + 1) & 15
            self.sent_samples += len(chunk)
        return out

    def skip_samples(self, count, lose_packets=0):
        """The stream moves on by count samples that never arrive; lose_packets of them took a counter value."""
        self.sent_samples += count
        self.data_count = (self.data_count + lose_packets) & 15

    def data4(self, nibbles, lost=False):
        """VRT data packets for 4+4 samples of shape (n, 2), values -8..7: one byte each, I high, Q low."""
        return self.data(pack_nibbles(nibbles).view(np.int8)[:, None].repeat(2, axis=1), lost=lost, bytes_per_sample=1)

    def context(self, epoch, rate=RATE_HZ, changed=True, failed=False, payload_format=None):
        pkt = vrt_build.context_packet(self.context_count, FREQ_HZ, rate, 20, 1, 0, changed, epoch, failed)
        self.context_count = (self.context_count + 1) & 15
        self.stream_rate_hz = rate
        if payload_format is not None:
            default = FORMAT_I4 if rate == RATE_4BIT_HZ else FORMAT_I8
            assert pkt.count(struct.pack(">I", default)) == 1
            pkt = pkt.replace(struct.pack(">I", default), struct.pack(">I", payload_format))
        return pkt


def pack_nibbles(nibbles):
    """(n, 2) signed values in -8..7 to the bytes of the 4+4 format: I high nibble, Q low, two's complement."""
    return ((nibbles[:, 0] & 15) << 4 | (nibbles[:, 1] & 15)).astype(np.uint8)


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


def test_a_counter_gap_discards_the_partial_frame(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(size + 100)))       # one frame and 100 samples of the next
    core.skip_samples(80, lose_packets=1)
    core.send(core.data(random_iq(size - 50)))        # 100 + 206 would make one frame across the gap
    assert core.stat("gaps") == 1
    assert core.stat("frame_breaks") == 1
    assert core.stat("samples_discarded") == 100
    assert core.stat("frames_analysed") == 1
    assert 0 <= core.books() < size
    core.send(core.data(random_iq(100)))
    assert core.stat("frames_analysed") == 2


def test_a_time_stamp_jump_with_a_continuous_counter_discards_the_partial_frame(lib):
    """The rx worker drops whole messages, and 16 lost packets look like none to the 4-bit counter."""
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(size + 100)))
    core.skip_samples(16 * MAX_PACKET_SAMPLES)
    core.send(core.data(random_iq(size - 50)))
    assert core.stat("gaps") == 0
    assert core.stat("frame_breaks") == 1
    assert core.stat("samples_discarded") == 100
    assert core.stat("frames_analysed") == 1
    assert 0 <= core.books() < size


def test_a_gap_while_dropping_discards_the_remainder_of_the_frame(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(size + 100)), drop=True)
    core.skip_samples(1, lose_packets=1)
    core.send(core.data(random_iq(size)), drop=True)
    assert core.stat("frame_breaks") == 1
    assert core.stat("samples_discarded") == 100
    assert core.stat("frames_dropped") == 2
    assert 0 <= core.books() < size


def test_a_continuous_stream_breaks_no_frame(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    for chunk in (100, 340, 2, 700, 256, 1000):
        core.send(core.data(random_iq(chunk)))
    assert core.stat("gaps") == 0
    assert core.stat("frame_breaks") == 0
    assert core.stat("samples_discarded") == 0
    assert core.stat("frames_analysed") == (100 + 340 + 2 + 700 + 256 + 1000) // size


def test_a_loss_flag_with_a_continuous_counter_and_time_discards_the_partial_frame(lib):
    """How the firmware marks a drop it made itself: only the trailer says so."""
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(size + 100)))
    core.send(core.data(random_iq(200), lost=True))
    assert core.stat("gaps") == 0 and core.stat("loss") == 1
    assert core.stat("frame_breaks") == 1
    assert core.stat("samples_discarded") == 100
    assert core.stat("frames_analysed") == 1
    assert 0 <= core.books() < size


def test_gated_packets_then_the_awaited_epoch_again_break_no_frame(lib):
    """No change of epoch, so no resync packet: the first packet after the wait is judged, against no stale time."""
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(size + 100)))
    lib.zsdr_expect_epoch(1)
    core.send(core.data(random_iq(100)))              # gated
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(100)))
    assert core.stat("frame_breaks") == 0


def test_a_rate_change_by_context_judges_the_next_packet_against_the_new_rate(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.send(core.data(random_iq(300)))
    core.send(core.context(epoch=1, rate=size * 2000))   # same epoch: only the rate changes
    core.sent_samples = 300                           # the old rate would expect this packet at 300 / 256 kS/s
    core.send(core.data(random_iq(300)))
    core.send(core.data(random_iq(300)))
    assert core.stat("frame_breaks") == 0


def test_a_continuous_stream_over_a_second_boundary_breaks_no_frame(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.skip_samples(size * 1000 - 300)
    for _ in range(6):
        core.send(core.data(random_iq(100)))          # the third packet ends on the second
    assert core.stat("frame_breaks") == 0


def test_a_continuous_stream_at_a_rate_without_a_whole_picosecond_step_breaks_no_frame(lib):
    core = Core(lib, 256, rate=3_000_000)
    core.send(core.context(epoch=1, rate=3_000_000))
    for _ in range(30):
        core.send(core.data(random_iq(MAX_PACKET_SAMPLES)))
    assert core.stat("frame_breaks") == 0


def test_a_continuous_stream_over_hours_breaks_no_frame(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=size * 1000))
    core.skip_samples(size * 1000 * 3600 * 20)        # twenty hours in, before the first packet we send
    for _ in range(5):
        core.send(core.data(random_iq(300)))
    assert core.stat("frame_breaks") == 0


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
    core.stream_rate_hz, core.sent_samples = RATE_HZ, 0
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


# 4+4 bit items (the 80 MS/s mode of the board)

def tone4(size, bin_offset, amplitude):
    """A complex tone of the given amplitude in 4 bit counts, rounded to the nibbles, shape (size, 2)."""
    n = np.arange(size)
    tone = amplitude * np.exp(2j * np.pi * bin_offset * n / size)
    return np.stack([tone.real, tone.imag], axis=1).round().astype(np.int8)


def test_nibble_decode_all_values(lib):
    """Every I,Q pair of nibbles decodes to its signed values: compare with the numpy FFT of the same values."""
    size = 256
    core = Core(lib, size, rows_per_s=RATE_4BIT_HZ // size, rate=RATE_4BIT_HZ)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    values = np.stack(np.meshgrid(np.arange(-8, 8), np.arange(-8, 8)), axis=-1).reshape(-1, 2)   # 256 pairs
    (row_max, _), = core.send(core.data4(values))
    x = (values[:, 0] + 1j * values[:, 1]) / 8.0
    expected = 10 * np.log10(np.abs(np.fft.fftshift(np.fft.fft(x))) ** 2 / size ** 2 + 1e-12)
    assert np.max(np.abs(row_max - expected)) < 0.01


def test_context_sets_the_format_and_a_4bit_tone_reads_in_its_bin_at_its_level(lib):
    size, bin_offset = 1024, -60
    core = Core(lib, size, rate=RATE_4BIT_HZ, rows_per_s=RATE_4BIT_HZ // size)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    assert core.stat("item_bits") == 4 and core.stat("format_errors") == 0
    (row_max, _), = core.send(core.data4(tone4(size, bin_offset, 7)))
    assert np.argmax(row_max) == size // 2 + bin_offset
    assert row_max.max() == pytest.approx(20 * np.log10(7 / 8), abs=0.2)   # rounding of the nibbles costs a little
    assert core.stat("samples") == size and core.books() == 0


def test_full_scale_reads_0_dbfs_in_both_formats(lib):
    """A constant I of the most negative value is a full scale tone at bin 0 (display bin size / 2)."""
    size = 512
    core = Core(lib, size, rows_per_s=RATE_4BIT_HZ // size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=RATE_HZ))
    (row8, _), = core.send(core.data(np.tile([-128, 0], (size, 1))))
    core.send(core.context(epoch=2, rate=RATE_4BIT_HZ))
    (row4, _), = core.send(core.data4(np.tile([-8, 0], (size, 1))))
    for row in (row8, row4):
        assert np.argmax(row) == size // 2
        assert row.max() == pytest.approx(0, abs=0.01)


@pytest.mark.parametrize("lsb", [2, 3, 4, 5, 6])
def test_lsb_puts_4bit_levels_on_the_8bit_scale(lib, lsb):
    """The same tone, once as 8+8 counts and once as the 4 bit window [lsb+3:lsb] of the same ADC values, reads the
    same level (the 4 bit window is 2^(lsb-2) coarser than the 8 bit counts, which carry bits [9:2])."""
    size, scale = 512, 2 ** (lsb - 2)
    amplitude4 = 6
    core = Core(lib, size, rows_per_s=RATE_4BIT_HZ // size, rate=size * 1000)
    lib.zsdr_set_lsb(lsb)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    nibbles = tone4(size, 20, amplitude4)
    (row4, _), = core.send(core.data4(nibbles))
    core.send(core.context(epoch=2, rate=RATE_HZ))
    (row8, _), = core.send(core.data(nibbles * scale))   # the same values, as the 8+8 counts of the same ADC values
    assert row4.max() == pytest.approx(row8.max(), abs=0.01)
    assert row4.max() == pytest.approx(20 * np.log10(amplitude4 * scale / 128), abs=0.5)   # nibble rounding of the tone
    lib.zsdr_set_lsb(0)


def test_without_lsb_4bit_levels_are_dbfs_of_the_4bit_scale(lib):
    assert lib.zsdr_full_scale_counts(4, 0) == 8 == lib.zsdr_full_scale_counts(4, 6)
    assert lib.zsdr_full_scale_counts(4, 2) == 128 == lib.zsdr_full_scale_counts(8, 0)
    assert lib.zsdr_full_scale_counts(4, 7) == 8      # outside 2..6: not told
    assert lib.zsdr_full_scale_counts(8, 3) == 128    # the 8+8 scale does not move


def test_rate_switch_40_80_40_changes_the_format_and_back(lib):
    size = 256
    core = Core(lib, size, rows_per_s=RATE_4BIT_HZ // size, rate=size * 1000)
    assert core.stat("item_bits") == 8
    core.send(core.context(epoch=1, rate=40_000_000))
    assert core.stat("item_bits") == 8
    core.send(core.context(epoch=2, rate=RATE_4BIT_HZ))
    assert core.stat("item_bits") == 4
    core.send(core.data4(tone4(size, 5, 5)))
    assert core.stat("samples") == size
    core.send(core.context(epoch=3, rate=40_000_000))
    assert core.stat("item_bits") == 8
    core.send(core.data(random_iq(size)))
    assert core.stat("samples") == 2 * size and core.stat("format_errors") == 0
    assert core.books() == 0


def test_a_format_change_ends_the_row_and_a_new_connection_restores_8bit(lib):
    size = 256
    core = Core(lib, size, rows_per_s=1000, rate=size * 1000)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    core.send(core.data4(tone4(size + 100, 5, 5)))     # 100 samples in a partial frame
    core.send(core.context(epoch=1, rate=RATE_HZ))
    assert core.stat("samples_discarded") == 100 and core.books() == 0
    lib.zsdr_reset_stream()
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    assert core.stat("item_bits") == 4
    lib.zsdr_reset_stream()
    assert core.stat("item_bits") == 8


def test_unreadable_payload_format_is_counted_and_its_data_is_not_analysed(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=RATE_HZ, payload_format=FORMAT_ODD))
    assert core.stat("format_errors") == 1 and core.stat("item_bits") == 0
    core.send(core.data(random_iq(size)))
    assert core.stat("format_errors") == 2 and core.stat("samples") == 0 and core.stat("parse_errors") == 0
    core.send(core.context(epoch=2, rate=RATE_HZ))     # the next good context reads again
    core.send(core.data(random_iq(size)))
    assert core.stat("item_bits") == 8 and core.stat("samples") == size


def test_4bit_packets_hold_twice_the_samples_of_8bit_in_the_same_bytes(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    core.send(core.data4(tone4(680, 5, 3)))            # 680 bytes: 680 samples; at 8+8 the same bytes are 340
    assert core.stat("samples") == 680
    assert core.stat("frames_analysed") == 2 and core.books() == 168


def test_4bit_drop_counts_frames_by_sample(lib):
    size = 256
    core = Core(lib, size, rate=size * 1000)
    core.send(core.context(epoch=1, rate=RATE_4BIT_HZ))
    core.send(core.data4(tone4(size * 3, 5, 3)), drop=True)
    assert core.stat("frames_dropped") == 3 and core.stat("samples") == size * 3


def test_decode_cost_of_4bit_at_80_msps_against_8bit_at_40(lib, capsys):
    """Not a pass/fail on speed: prints ns per sample and the share of real time for the decode and FFT of 1024 point
    frames."""
    size, seconds = 1024, 0.5
    results = {}
    for name, rate, message in (("8+8 at 40 MS/s", 40_000_000, None), ("4+4 at 80 MS/s", RATE_4BIT_HZ, None)):
        core = Core(lib, size, rows_per_s=100, rate=rate)
        core.send(core.context(epoch=1, rate=rate))
        samples = 340 * 100   # 100 packets: under the 128 KB input buffer
        if rate == RATE_4BIT_HZ:
            message = core.data4(random_iq(samples, amplitude=7))
        else:
            message = core.data(random_iq(samples))
        core.data_count = 0
        count, start = 0, time.perf_counter()
        while time.perf_counter() - start < seconds:
            core.send(message)
            count += samples
        elapsed = time.perf_counter() - start
        results[name] = (elapsed / count * 1e9, elapsed / count * rate)
    with capsys.disabled():
        for name, (ns, share) in results.items():
            print(f"\n{name}: {ns:.2f} ns/sample, {share * 100:.1f} % of one core in real time", end="")
    assert all(ns > 0 for ns, _ in results.values())
