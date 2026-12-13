# SPDX-License-Identifier: GPL-3.0-or-later
"""VRT 49.2 data and context packets for the zsdr-web mock server: the encoders of
apps/vrt_49_2/gnuradio/fake_vrt.py, imported by path so the bytes are the same."""
import importlib.util
from pathlib import Path

_FAKE = Path(__file__).resolve().parents[2] / "vrt_49_2" / "gnuradio" / "fake_vrt.py"
_spec = importlib.util.spec_from_file_location("fake_vrt", _FAKE)
fake_vrt = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(fake_vrt)

STREAM_ID = fake_vrt.STREAM_ID
SPP = fake_vrt.SPP


def data_packet(count, sec, ps, payload, lost=False):
    """cs8 payload (int8 I, Q pairs), 20 byte header, 4 byte trailer."""
    return fake_vrt.data_packet(count, sec, ps, payload, lost)


def context_packet(count, freq, rate, gain=-1, sec=0, ps=0, changed=True, epoch=0, failed=False):
    """Context with bandwidth, frequency, gain (negative: auto), rate, state/event (epoch in bits 7..0), format."""
    return fake_vrt.context_packet(count, freq, rate, gain, sec, ps, changed, epoch, failed)
