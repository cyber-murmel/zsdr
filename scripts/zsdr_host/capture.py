# SPDX-License-Identifier: GPL-3.0-or-later
"""Capture files, the PER count and the result CSV, without an app's frame or column layout."""

import csv
import json
import os


def write_json(path, meta):
    with open(path, "w") as f:
        json.dump(meta, f, indent=2, sort_keys=True)
        f.write("\n")


def read_json(path):
    with open(path) as f:
        return json.load(f)


def write_capture(base, data, meta, ext=".cs16", key="cs16"):
    """BASE+ext holds the samples, BASE.json the meta plus key: the samples file's name. Returns
    the samples path."""
    path = base + ext
    with open(path, "wb") as f:
        f.write(data)
    write_json(base + ".json", dict(meta, **{key: os.path.basename(path)}))
    return path


def write_csv(path, rows, columns):
    """rows (dicts) as CSV with the given columns; a missing or None value is an empty cell."""
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=columns)
        w.writeheader()
        for r in rows:
            w.writerow({k: ("" if r.get(k) is None else r[k]) for k in columns})


def count_ok(frames, sent, seq_of, expect, fixed=None):
    """(good frames, CRC failures) of the received frames (dicts with crc, payload, len).

    A frame is good when its CRC held and its payload is one that was sent: the sequence number
    seq_of(payload) is below `sent`, new, and the payload is expect(seq, len); each number counts
    once. With a fixed payload every frame carrying it is good, up to `sent`.
    """
    seen = set()
    good, crc_fail = [], 0
    for f in frames:
        if not f.get("crc"):
            crc_fail += 1
            continue
        if fixed is not None:
            ok = f["payload"] == fixed and len(good) < sent
        else:
            seq = seq_of(f["payload"])
            ok = seq < sent and seq not in seen and f["payload"] == expect(seq, f["len"])
            seen.add(seq)
        if ok:
            good.append(f)
    return good, crc_fail


def per(ok, sent):
    """Packet error rate: 1 - ok/sent, 1.0 when nothing was sent."""
    return (1.0 - ok / sent) if sent else 1.0


def mean(values):
    """The mean of a list, None when empty."""
    return sum(values) / len(values) if values else None
