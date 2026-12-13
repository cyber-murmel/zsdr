# SPDX-License-Identifier: GPL-3.0-or-later
"""The documentation's vocabulary: one preferred term per concept (doc/glossary.md), no synonyms.

TERMS holds the preferred term, a regex of the banned synonyms and a note. The scan covers the
prose of the same files as test_doc_limits.py and skips fenced code blocks, inline code (backticks,
RST double backticks), literal blocks (RST `::`, code-block, and similar), link targets and URLs,
directive lines and their option lines, and comments.

Exemptions: end a Markdown line with `<!-- term-ok -->`. In RST write a comment line `.. term-ok`
before the paragraph it covers (separated from it by a blank line): that paragraph is exempt.

doc/glossary.md and its fragments doc/_glossary/ are not scanned: they name the banned words on purpose. Indented (4-space) Markdown
code blocks are not skipped: a list item's continuation is indented the same way.

Mode: any hit fails. With DOC_TERMS_STRICT=0 the counts per term are only reported (a warning).

Rules that are narrow on purpose. "burst": only the snapshot phrasings (raw burst, capture a burst,
a burst of N samples, one-shot burst) are flagged; radio bursts on air (frame bursts, packet burst,
burst gating, gated raw bursts) pass. "window": allowed are a window function, windowed, the VCO, lock,
tuning and wake windows, an Xtensa register window (and its spill), window-change, a main (GUI) window,
the Hann and Kaiser windows, and identifiers such as RFPLL_VCO_WINDOW (in backticks or as a token);
any other span of time, samples or addresses is an interval or range, and a legitimate leftover
(a 4-bit nibble window, a timing window, a cache MMU window) takes term-ok. UK spellings in prose
fail; code spans and term-ok lines pass.

Not checked by regex (identifiers and table headers use them, so they need a human, or the sense
matters): RX and TX, device, target, "pair" (a sample is not added: the ring geometry makes any
regex too noisy), bin (a DFT output, not a histogram class: that is a bucket), a bare "loop", a bare
"pruned" (only receive that keeps the intervals with a signal is burst gating), other uses of "burst"
(a signal on air is a burst; a one-shot capture into memory is a snapshot, and one from memory is
snapshot play) and "decimat" (only low-pass filter then keep every M-th sample; otherwise
downsampling)."""

import os
import re
import warnings
from collections import Counter

import pytest

from conftest import REPO, doc_sources, prose_lines

# analyse, centre and the -ise verbs normalise, quantise have their own rules in TERMS.
UK_SPELLING = (r"(?i)\b(?:behaviours?|neighbour(?:s|ing|ly)?|colour(?:s|ed|ing)?|licences?|flavours?|grey|learnt|metres?|artefacts?|"
               r"modell(?:ed|ing)|honoured|(?:synchronis|initialis|optimis|generalis|serialis|authoris|utilis)"
               r"(?:e|es|ed|ing|ation|ations))\b")
# "window" is allowed in: window function, windowed, the VCO, lock, tuning and wake windows, an Xtensa
# register window and its spill, window-change, a GUI main window, the Hann and Kaiser windows. Code
# identifiers (RFPLL_VCO_WINDOW) never match: the underscore is a word character. Hyphenated forms
# (link anchors such as #vco-window-and--erange) pass.
WINDOW = (r"(?i)(?<!-)(?<!VCO )(?<!lock )(?<!tuning )(?<!wake )(?<!register )(?<!main )(?<!Hann )(?<!Kaiser )"
          r"\bwindows?\b(?! function)(?!-change)(?! spill)")

TERMS = [
    ("host", r"\bPCs?\b|(?i:\b(?:computers?|laptops?)\b)", "PC, computer, laptop"),
    ("loader", r"(?i)\b(?:host apps?|multiapp hosts?)\b", "the multiapp loader"),
    ("host tool", r"\bPC tools?\b|(?i:\bhost-side scripts?\b)", "host tool"),
    ("app", r"(?<!Zephyr )\b[Aa]pplications?\b", "app (Zephyr application is fine)"),
    ("I/Q", r"\bIQ\b(?! estimator)|\bI and Q\b", "I/Q"),
    ("sample rate / MS/s / kS/s",
     r"(?i)\bsampling rates?\b|\b(?:Msps|ksps)\b", "sample rate, MS/s, kS/s"),
    ("ring", r"(?i)\bring buffers?\b", "ring"),
    ("bank", r"(?i)\b(?:capture|dump) banks?\b", "bank"),
    ("dump engine", r"(?i)\b(?:capture|replay|DAC) engines?\b", "dump engine"),
    ("transmit / loop transmit", r"(?i)\b(?:replay(?:s|ed|ing)?|playback)\b",
     "transmit, loop transmit"),
    ("gapless", r"(?i)\b(?:continuous(?:ly)?|lossless(?:ly)?|without a gap)\b",
     "gapless (flags every continuous)"),
    ("PSRAM", r"(?i)\b(?:SPIRAM|external RAM)\b", "PSRAM"),
    ("USB network", r"(?i)\bUSB[ -]Ethernet\b", "USB network"),
    ("VITA 49.2", r"\bVITA\b(?! 49\.2)", "VITA 49.2 (not VITA, VITA 49)"),
    ("CPU 0/1", r"(?i)\bcore [01]\b|\b(?:procpu|hpcore)\b", "CPU 0, CPU 1; no procpu/hpcore"),
    ("center", r"(?i)(?<!')\bcentr(?:e|es|ed|ing)\b(?!')", "center, centered (US spelling)"),
    ("analyzer", r"(?i)\b(?:un)?analys(?:e|ed|ing|er|ers)\b", "analyze, analyzer (US spelling)"),
    ("normalize", r"(?i)\b(?:un)?normalis(?:e|es|ed|ing|ation|ations)\b", "normalize (US spelling)"),
    ("quantization", r"(?i)\bquantis(?:e|es|ed|ing|ation|ations)\b", "quantization (US spelling)"),
    ("subsample", r"(?i)\bsub-?sampl(?:e|es|ed|ing)\b", "decimation or downsampling (subsample)"),
    ("low-pass", r"(?i)\b(?:low|high|band)[ ]?pass\b", "low-pass, high-pass, band-pass"),
    ("cutoff", r"(?i)\bcut-off\b", "cutoff"),
    ("passband / stopband", r"(?i)\b(?:pass|stop)[ -]band\b", "passband, stopband"),
    ("Wi-Fi", r"\b(?!Wi-Fi\b)(?i:wi-?fi)\b", "Wi-Fi"),
    ("chip / board", r"\bSoCs?\b|\bMCUs?\b|(?i:\bdevkits?\b)", "chip, board (SoC, MCU, devkit)"),
    ("chip", r"(?i)\bprocessors?\b|\bclassic ESP32\b|\bESP32 ?\(classic\)|\bESP32 classic\b|\bclassic\b[^.\n]{0,12}\bESP32\b(?!-)",
     "chip (not processor, classic ESP32 in any word order)"),
    ("burst gating", r"(?i)\bprun(?:ed|ing)\b", "burst gating (not pruned receive, pruned, pruning)"),
    ("standalone / host-assisted", r"(?i)\b(?:self|semi)-hosted\b",
     "standalone, host-assisted (self-hosted and semi-hosted clash with ARM semihosting)"),
    ("snapshot", r"(?i)\b(?:burst|one-shot) captures?\b", "snapshot (not burst capture, one-shot capture)"),
    ("snapshot play", r"(?i)\bone-shot play\b", "snapshot play"),
    ("snapshot (burst)",
     r"(?i)(?<!gated )\braw bursts?\b|\bcapture (?:one|a) burst\b|\bbursts? of \d[\d,.]* (?:raw )?samples\b"
     r"|\bone-shot bursts?\b", "snapshot (a burst is a signal on air)"),
    ("US spelling", UK_SPELLING, "US spelling (behavior, neighbor, color, license, gray, learned, ...)"),
    ("window", WINDOW, "window function, or interval/range (VCO window and register names keep window)"),
    ("image", r"(?i)\b(?:binar(?:y|ies)|firmwares?)\b",
     "image (firmware only for RP2040 and a vendor's ROM: mark with term-ok)"),
]
COMPILED = [(name, re.compile(rx), note) for name, rx, note in TERMS]

def scan(files):
    hits = []
    for path in files:
        rel = path.relative_to(REPO).as_posix()
        if rel == "doc/glossary.md" or rel.startswith("doc/_glossary/"):
            continue
        for number, text in prose_lines(path):
            for name, rx, note in COMPILED:
                for m in rx.finditer(text):
                    hits.append((name, f"{path.relative_to(REPO)}:{number}", m.group(0)))
    return hits


def test_terms():
    hits = scan(doc_sources())
    counts = Counter(name for name, _, _ in hits)
    if os.environ.get("DOC_TERMS_STRICT") != "0":
        assert not hits, "\n".join(f"{where}: {word!r} -> {name}" for name, where, word in hits[:50]) \
            + f"\n{len(hits)} hits: " + ", ".join(f"{k} {v}" for k, v in counts.items())
    elif hits:
        warnings.warn("terms (fails unless DOC_TERMS_STRICT=0): "
                      + ", ".join(f"{k} {counts[k]}" for k, _, _ in COMPILED if counts[k]))


def lines_of(tmp_path, name, text):
    path = tmp_path / name
    path.write_text(text)
    return [t for _, t in prose_lines(path)]


def hit_words(tmp_path, name, text):
    path = tmp_path / name
    path.write_text(text)
    return sorted({m.group(0) for _, t in prose_lines(path) for _, rx, _ in COMPILED
                   for m in rx.finditer(t)})


def test_markdown_skips(tmp_path):
    text = ("a PC here\n```c\nplayback in code\n```\n`replay` inline\n"
            "[ok](https://wifi.example/replay.md) text\n<!-- a laptop -->\nlaptop <!-- term-ok -->\n"
            ":name: playback\n")
    assert hit_words(tmp_path, "a.md", text) == ["PC"]


def test_rst_skips(tmp_path):
    text = ("Para with a computer.\n\nCode::\n\n   playback in a literal\n\n"
            ".. code-block:: c\n\n   replay();\n\n.. a comment about laptops\n\n"
            ".. term-ok\n\nA wifi paragraph.\n\nNext `link <replay.rst>`__ and ``replay``.\n")
    assert hit_words(tmp_path, "a.rst", text) == ["computer"]


def test_markdown_fence_length(tmp_path):
    text = "````md\n```\nplayback in an inner fence\n```\nreplay still inside\n````\na laptop\n"
    assert hit_words(tmp_path, "a.md", text) == ["laptop"]


def test_new_terms(tmp_path):
    text = "A PC tool, WiFi and Wi-Fi, the firmware binary, a processor.\n"
    assert hit_words(tmp_path, "a.md", text) == ["PC", "PC tool", "WiFi", "binary", "firmware", "processor"]


def test_dsp_terms(tmp_path):
    text = "The sampling rate, a low pass filter, a cut-off, the pass band, centred, an analyser.\n"
    assert hit_words(tmp_path, "a.md", text) == [
        "analyser", "centred", "cut-off", "low pass", "pass band", "sampling rate"]


def test_spelling_terms(tmp_path):
    text = ("The analyses (plural of analysis), analyse, analysing, unanalysed, normalised, unnormalised, quantised, "
            "upsample and subsampling.\n")
    assert hit_words(tmp_path, "a.md", text) == [
        "analyse", "analysing", "normalised", "quantised", "subsampling", "unanalysed",
        "unnormalised"]
    assert hit_words(tmp_path, "a.md", "Each flavour, two Flavours and a variant.\n") == ["Flavours", "flavour"]


def test_snapshot_terms(tmp_path):
    old = ("Pruned receive, a pruned stream, pruning, self-hosted, semi-hosted, a burst capture, "
           "one-shot captures, one-shot play.\n")
    assert hit_words(tmp_path, "a.md", old) == [
        "Pruned", "burst capture", "one-shot captures", "one-shot play", "pruned", "pruning", "self-hosted",
        "semi-hosted"]
    new = ("Burst gating, a burst-gated stream, a snapshot, snapshot play, a radio burst, standalone, "
           "host-assisted.\n")
    assert hit_words(tmp_path, "a.md", new) == []


@pytest.mark.parametrize("text, words", [
    ("The classic ESP32, an ESP32 (classic), ESP32 classic and a classic and ESP32-S3 pair.",
     ["classic ESP32", "ESP32 (classic)", "ESP32 classic"]),
    ("A raw burst, capture a burst, a burst of 4096 raw samples, a one-shot burst.",
     ["raw burst", "capture a burst", "burst of 4096 raw samples", "one-shot burst"]),
    ("Frame bursts, a packet burst, burst gating, gated raw bursts, a burst-gated stream.", []),
    ("Behaviour, neighbours, colour, licence, grey, learnt, metres, artefact, modelled, honoured.",
     ["Behaviour", "neighbours", "colour", "licence", "grey", "learnt", "metres", "artefact", "modelled",
      "honoured"]),
    ("Synchronise, initialised, optimising, generalise, serialisation, authorised, utilise.",
     ["Synchronise", "initialised", "optimising", "generalise", "serialisation", "authorised", "utilise"]),
    ("The centre, centred, an analysis, behavior, gray, `'centre'` key and the quoted 'centre' key.",
     ["centre", "centred"]),
    ("A window of samples, the sample windows, a time window, the window.",
     ["window", "windows", "window", "window"]),
    ("A window function, windowed data, the VCO window, lock windows, a tuning window, wake windows, "
     "a register window spill, window-change, the main window, a Hann window, the Kaiser window, "
     "RFPLL_VCO_WINDOW and `a window`.", []),
])
def test_glossary_rules(tmp_path, text, words):
    assert hit_words(tmp_path, "a.md", text + "\n") == sorted(set(words))


def test_term_ok_marker_exempts_window(tmp_path):
    assert hit_words(tmp_path, "a.md", "A bit window <!-- term-ok -->\n") == []
