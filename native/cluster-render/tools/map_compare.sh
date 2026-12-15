#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Compare identical frames across renderer revisions.
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: bash tools/map_compare.sh --google24 | --videos | path/to/woc-logs.tar.gz" >&2
    exit 2
fi
mode=logs
if [[ $1 == --google24 ]]; then
    mode=google24
elif [[ $1 == --videos ]]; then
    mode=videos
else
    archive=$(realpath "$1")
fi
cd "$(dirname "$0")/.."
if [[ $mode == logs ]]; then
    python3 -B tools/map_trace.py "$archive" >/dev/null
elif [[ $mode == google24 ]]; then
    echo '5c850812005d5c90ff5a1b19e684a1a44cd0c5f0079b778f40f29206fec1ca46  build/map-videos/google24.nv12' | sha256sum -c -
else
    for clip in waze apple google; do
        [[ -s build/map-videos/$clip.nv12 ]] || { echo 'Run bash tools/map_videos.sh first' >&2; exit 1; }
    done
fi
mkdir -p build
out=$(mktemp -d build/map-compare.XXXXXX)
echo "Saving results under $PWD/$out"
snapshot() {
    mkdir "$out/$1"
    git -C ../.. archive "$2:native/cluster-render" | tar -xf - -C "$out/$1"
    cp test/map_bench.cpp "$out/$1/test/"
}
if [[ $mode != google24 ]]; then
    snapshot pairs 05325a040336893529bb02b2a97f676503e37ea6
fi
if [[ $mode == logs ]]; then
    snapshot legacy cc73035f878e829219e7668a5ddb7b8a5d6b352e
    # The renderer in the calibration log predates the benchmark target.
    cat >"$out/legacy/bench.mk" <<'MAKE'
$(H)/map_bench: $(O)/test/map_bench.o $(CORE_OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ -lpthread
MAKE
fi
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
    if [ "$1" = logs ]; then
        build /results/legacy -f Makefile -f bench.mk build/host/map_bench
    fi
    if [ "$1" != google24 ]; then
        build /results/pairs build/host/map_bench
    fi
    build . BUILD=/results/current /results/current/host/map_bench
    export LD_PRELOAD=/usr/local/lib/libunit_cv_monotonic.so
    if [ "$1" = google24 ]; then
        /results/current/host/map_bench --nv12 24 build/map-videos/google24.nv12 >/results/google24.csv
        cat /results/google24.csv
        BUILD=/results/current python3 -B tools/test_map_video.py
        exit 0
    fi
    if [ "$1" = videos ]; then
        for clip in waze apple google; do
            src="build/map-videos/$clip.nv12"
            /results/pairs/build/host/map_bench --nv12 25 "$src" >"/results/$clip-pairs.csv"
            /results/current/host/map_bench --nv12 25 "$src" >"/results/$clip-current.csv"
            echo "$clip (pairs, then current)"
            cat "/results/$clip-pairs.csv"
            tail -1 "/results/$clip-current.csv"
        done
        exit 0
    fi
    /results/legacy/build/host/map_bench --car 20 >/results/legacy.csv
    /results/pairs/build/host/map_bench --car 25 >/results/pairs.csv
    /results/current/host/map_bench --car 25 >/results/current.csv
' sh "$mode"
if [[ $mode == logs ]]; then
    python3 -B tools/map_trace.py "$archive" --compare "$out"/{legacy,pairs,current}.csv
elif [[ $mode == google24 ]]; then
    python3 -B tools/check_google24.py "$out/google24.csv"
fi
