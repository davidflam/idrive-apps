#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Robert Nisipeanu
# woc-glprobe built on this host against a stand-in libramses
# (fake_ramses19.cpp): it writes the library's version and every case, the
# 3.10/3.20 ones refused with the console's reason, through a start that
# logs more than a pipe holds.  glprobe_test.sh <glprobe binary> <lib dir>
set -e
bin=$1; lib=$2
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
LD_LIBRARY_PATH=$lib timeout 20 "$bin" "$out/r.txt"
fail() { echo "FAIL glprobe: $1"; cat "$out/r.txt"; exit 1; }
head -1 "$out/r.txt" | grep -q "^ramses	19\.0$" || fail "version line"
grep -q "^es100	1	$" "$out/r.txt" || fail "es100 accepted"
grep -q "^es300	1	$" "$out/r.txt" || fail "es300 accepted"
grep -q "^es310	0	RamsesClient::createEffect  Failed to create effect resource (name: 'es310') : GlslEffect(es310): ERROR: 0:1: '' : version not supported$" "$out/r.txt" ||
	fail "es310 refused with its reason, the lines under it too"
grep -q "^es320	0	" "$out/r.txt" || fail "es320 refused"
grep -q "^gather310	0	" "$out/r.txt" || fail "gather310 refused"
[ "$(wc -l < "$out/r.txt")" -eq 28 ] || fail "28 lines (version and 27 cases)"
[ ! -e "$out/r.txt.tmp" ] || fail "tmp left"
echo "glprobe_test: ok"
