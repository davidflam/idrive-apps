#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Every test of the cluster map: cluster-render, waze-on-cluster and the
# robertn_waze_cluster app, as their own `make test` and tools/test_*.js run
# them, in less time:
#
#   tools/test_all.sh           the installer tests (waze-on-cluster's
#                               patch/test, about 5 of the 8 minutes) only
#                               when what they read changed since they last
#                               ran here; otherwise their result then
#   tools/test_all.sh --full    every test, the installer tests too
#
# The installer tests (the patchers, patchd, boot recovery, rollback over
# every release) read waze-on-cluster's patch/, daemon/, systemd/, preload/,
# tools/ and conf, the release tags and cluster-render's
# test/head_unit_cases.jsonl, none of the map's C++ (src/, test/) or the
# apps. Their inputs are taken as every file of the checkout except those
# (INSTALLER_SKIP below), the release tags and the Node version: any other
# change runs them again. The result, failures included, is kept in
# native/waze-on-cluster/build/installer-tests.result.
#
# cluster-render and waze-on-cluster share one pool of as many jobs as CPUs,
# and the app's tests run alongside. The installer tests run
# longest first, two more at once than the CPUs (most of their time is the
# timeouts they wait out). Exit 0 only when every test passed, a kept
# failure included.
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
CR=$REPO/native/cluster-render
WOC=$REPO/native/waze-on-cluster
APP=$REPO/apps/robertn_waze_cluster
RESULT=$WOC/build/installer-tests.result
FULL=0
case "${1:-}" in
    --full) FULL=1 ;;
    '') ;;
    *) echo "usage: tools/test_all.sh [--full]" >&2; exit 2 ;;
esac
JOBS=$(nproc 2>/dev/null || echo 4)
LOGS=$(mktemp -d "${TMPDIR:-/tmp}/test_all.XXXXXX")
START=$(date +%s)
FAILED=()
since() { echo "$(( $(date +%s) - $1 )) s"; }
oks() { grep -c '^ok' "$1" 2>/dev/null || true; }

# A make variable's value, as the Makefile sets it.
var() { make -s --no-print-directory -C "$1" -f Makefile -f <(printf 'print-%%:\n\t@echo $(%s)\n' '$*') "print-$2"; }

# ---- the app's tests, each its own process, alongside the native ones ----
APP_PIDS=()
for t in "$APP"/tools/test_*.js; do
    n=$(basename "$t" .js)
    (cd "$APP" && node "tools/$n.js" > "$LOGS/app_$n.log" 2>&1; echo $? > "$LOGS/app_$n.rc") &
    APP_PIDS+=($!)
done
(cd "$APP" && WOC_PAGE_HMI=ID8 node tools/test_page.js > "$LOGS/app_test_page_id8.log" 2>&1; echo $? > "$LOGS/app_test_page_id8.rc") &
APP_PIDS+=($!)

# ---- cluster-render, and waze-on-cluster's make test without the installer
# tests: at once, one job pool between them ----
CPP_RUNS=$(var "$WOC" CPP_RUNS)
cat > "$LOGS/native.mk" <<EOF
SHELL := /bin/bash
.PHONY: native cluster-render waze-on-cluster
native: cluster-render waze-on-cluster
cluster-render:
	+@s=\$\$SECONDS; \$(MAKE) -C "$CR" test > "$LOGS/\$@.log" 2>&1; echo "\$\$? \$\$((SECONDS - s))" > "$LOGS/\$@.end"
waze-on-cluster:
	+@s=\$\$SECONDS; { \$(MAKE) -C "$WOC" test-bin && \$(MAKE) -C "$WOC" -k --output-sync=target $CPP_RUNS test-daemon; } > "$LOGS/\$@.log" 2>&1; echo "\$\$? \$\$((SECONDS - s))" > "$LOGS/\$@.end"
EOF
make -j"$JOBS" --no-print-directory -f "$LOGS/native.mk" native
for n in cluster-render waze-on-cluster; do
    rc=; s=?
    [ -f "$LOGS/$n.end" ] && read -r rc s < "$LOGS/$n.end"
    if [ "$rc" = 0 ]; then r=ok; else r=FAILED; FAILED+=("$n"); fi
    echo "$n: $r, $(oks "$LOGS/$n.log") ok, $s s"
done

# the dashboard again, on cluster-render's own service, now built; before the
# installer tests, whose daemons keep short deadlines in real time
(cd "$APP" && node tools/test_dashboard.js "$CR/build/host/host_service" > "$LOGS/app_test_dashboard_service.log" 2>&1; echo $? > "$LOGS/app_test_dashboard_service.rc")

# ---- the installer tests ----
INSTALLER_SKIP='^(apps/|docs/|release/|\.github/|native/cluster-render/|native/waze-on-cluster/(src|test|fonts|abi)/)|\.md$'
fingerprint() {
    cd "$REPO" || return
    {
        git ls-files -co --exclude-standard | grep -vE "$INSTALLER_SKIP"
        echo native/cluster-render/test/head_unit_cases.jsonl
    } | sort -u | while IFS= read -r f; do
        [ -f "$f" ] && printf '%s %s\n' "$(sha256sum < "$f" | cut -c1-64)" "$f"
    done
    git tag -l 'waze-on-cluster@*' 'cluster-render@*' | sort
    node --version
    sha256sum < "$REPO/tools/test_all.sh"
}
FP=$(fingerprint | sha256sum | cut -c1-64)
t=$(date +%s)
if [ $FULL = 0 ] && [ -f "$RESULT" ] && [ "$(sed -n 's/^inputs //p' "$RESULT")" = "$FP" ]; then
    r=$(sed -n 's/^result //p' "$RESULT")
    echo "installer tests: not run, nothing they read changed since $(sed -n 's/^at //p' "$RESULT"): $r then"
else
    # longest first, the rest in the Makefile's order
    NODE_RUNS=$(var "$WOC" NODE_RUNS)
    FIRST="node-recovery_watcher $(echo $NODE_RUNS | tr ' ' '\n' | grep '^node-rollback\.' | tr '\n' ' ')node-recovery_boot node-patchd_dlt node-dlt_capture node-recovery"
    ORDER="$FIRST $(echo $NODE_RUNS | tr ' ' '\n' | grep -vxF -f <(echo $FIRST | tr ' ' '\n') | tr '\n' ' ')"
    make -C "$WOC" -k -j$((JOBS + 2)) --output-sync=target $ORDER > "$LOGS/installer.log" 2>&1
    bad=$(grep -oE '\[Makefile:[0-9]+: node-[^]]+\] Error' "$LOGS/installer.log" | sed -E 's/.*(node-[^]]+)\].*/\1/' | sort -u | tr '\n' ' ')
    r="$(oks "$LOGS/installer.log") ok, $(grep -c '^FAIL' "$LOGS/installer.log") FAIL$([ -n "$bad" ] && echo ", failed: $bad")"
    mkdir -p "$(dirname "$RESULT")"
    printf 'inputs %s\nat %s\nresult %s\n' "$FP" "$(date '+%Y-%m-%d %H:%M')" "$r" > "$RESULT"
    echo "installer tests: run, $r, $(since $t)"
fi
case "$r" in *failed:*) FAILED+=("installer tests: ${r#*failed: }") ;; esac

# ---- the app's ----
for p in "${APP_PIDS[@]}"; do wait "$p"; done
for f in "$LOGS"/app_*.rc; do
    n=$(basename "$f" .rc); n=${n#app_}
    if [ "$(cat "$f")" = 0 ]; then echo "app $n: ok"; else echo "app $n: FAILED"; FAILED+=("app $n"); fi
done

echo "all: $(since $START); logs in $LOGS"
if [ ${#FAILED[@]} -gt 0 ]; then
    printf 'failed: %s\n' "${FAILED[@]}"
    exit 1
fi
