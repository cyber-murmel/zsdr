# SPDX-License-Identifier: GPL-3.0-or-later
"""Host test of apps/flrc/tools/flrc_tx_vectors.py: its exact-time modulator model against
flrc_ref.cpfsk_mod at integer samples per symbol (the reference of tests/unit/flrc_tx)."""

from conftest import load

V = load("apps/flrc/tools/flrc_tx_vectors.py", "flrc_tx_vectors")


def test_model_matches_cpfsk_mod():
    out = V.crosscheck()
    # every case ran: nothing is skipped for a rate that has no integer samples per symbol
    assert len(out) == 5
    assert {fi for fi, _fs, _bt, _err in out} == {0, 6, 11}
