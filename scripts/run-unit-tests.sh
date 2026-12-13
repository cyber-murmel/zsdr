#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs every unit test (tests/unit/): native_sim, no boards needed, a minute
# or two. See doc/dev/testing.md for the other test tiers.
#
# NSI_OPT=-O2 works around a native_sim/glibc interaction: without an
# optimization level, glibc's _FORTIFY_SOURCE check becomes a warning Zephyr
# treats as an error, in native_sim's own runtime support code (not ours).
# UBSAN=1 builds every suite with the undefined-behaviour sanitizer, fatal on
# the first finding (no recover), into twister-out-ubsan so it keeps the normal
# run's output. Run both passes; see doc/dev/testing.md.
# The address-sanitizer twins (tag "asan") and the table scenarios (slow: true,
# built but run only with --enable-slow) are native/64 only. UBSAN=1 leaves the asan
# twins out: they run under the sanitizer already.
# ILP32=1 runs the suites tagged "ilp32" on 32-bit native_sim (-m32), the layout
# of the ESP32 targets: struct sizes, wire formats, pointer casts. This nix shell
# has no 32-bit glibc, so it is for CI and other hosts that have one.
# Runs from the repository root: give relative paths (-O) from there.
set -eu
cd "$(dirname "$0")/.."
# One --outdir only (the last would win): UBSAN=1 ILP32=1 together use twister-out-ubsan-ilp32.
outdir=
if [ "${UBSAN:-0}" = 1 ]; then
	set -- -x=CONFIG_UBSAN=y -x=EXTRA_CFLAGS=-fno-sanitize-recover=undefined \
		--exclude-tag asan "$@"
	outdir=twister-out-ubsan
fi
platform=native_sim/native/64
if [ "${ILP32:-0}" = 1 ]; then
	platform=native_sim
	set -- -t ilp32 "$@"
	outdir=${outdir:-twister-out}-ilp32
fi
[ -z "$outdir" ] || set -- --outdir "$outdir" "$@"
NSI_OPT=${NSI_OPT:--O2} exec west twister -p "$platform" -T tests/unit "$@"
