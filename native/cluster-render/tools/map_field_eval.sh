#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
# Run in native/cluster-render. Only paired runs project a change in speed.
: "${MAP_ARCHIVE:?set MAP_ARCHIVE to the 20261219T185118Z or 20261220T143255Z WOC archive}"
opts=()
if [[ ${MAP_INDEX_ONLY:-0} == 1 ]]; then opts+=(--index-only); fi
if [[ -n ${MAP_REFERENCE:-} ]]; then opts+=(--reference "$MAP_REFERENCE"); fi
exec python3 -Bu tools/map_field.py "$MAP_ARCHIVE" "${MAP_OUT:-build/field/results}" \
    "${MAP_CLIP:-build/map-videos/google24.nv12}" \
    "${MAP_CANDIDATE:-build/host/map_bench}" "${opts[@]}"
