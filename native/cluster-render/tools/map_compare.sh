#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Compare the same map generator across three renderer revisions.
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: bash tools/map_compare.sh path/to/woc-logs.tar.gz" >&2
    exit 2
fi
archive=$(realpath "$1")
cd "$(dirname "$0")/.."
python3 -B tools/map_trace.py "$archive" >/dev/null
mkdir -p build
out=$(mktemp -d build/map-compare.XXXXXX)
echo "Saving results under $PWD/$out"
snapshot() {
    mkdir "$out/$1"
    git -C ../.. archive "$2:native/cluster-render" | tar -xf - -C "$out/$1"
    cp test/map_bench.cpp "$out/$1/test/"
}
snapshot legacy cc73035f878e829219e7668a5ddb7b8a5d6b352e
snapshot pairs 05325a040336893529bb02b2a97f676503e37ea6
# The renderer in the calibration log predates the benchmark target.
cat >"$out/legacy/bench.mk" <<'MAKE'
$(H)/map_bench: $(O)/test/map_bench.o $(CORE_OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ -lpthread
MAKE
image="cluster-render-build:$(cksum <docker/Dockerfile | cut -d' ' -f1)"
docker run --rm --network none --user "$(id -u):$(id -g)" \
    ${MAP_CPUS:+--cpuset-cpus="$MAP_CPUS"} \
    -v "$PWD:/src:ro" -v "$PWD/$out:/results" -w /src "$image" sh -ec '
    build() {
        dest=$1
        shift
        make -s -j6 -C "$dest" CXX=g++ \
            CXXFLAGS="-std=c++14 -O2 -g -Wall -Wextra -Werror -msse4.2 -mpopcnt -mtune=intel" "$@"
    }
    build /results/legacy -f Makefile -f bench.mk build/host/map_bench
    build /results/pairs build/host/map_bench
    build . BUILD=/results/current /results/current/host/map_bench
    export LD_PRELOAD=/usr/local/lib/libunit_cv_monotonic.so
    /results/legacy/build/host/map_bench --car 20 >/results/legacy.csv
    /results/pairs/build/host/map_bench --car 25 >/results/pairs.csv
    /results/current/host/map_bench --car 25 >/results/current.csv
'
python3 -B tools/map_trace.py "$archive" --compare "$out"/{legacy,pairs,current}.csv
