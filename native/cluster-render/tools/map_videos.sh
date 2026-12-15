#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Prepare only the public demo clips, keeping the media outside source control.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/map-videos
cd build/map-videos
ffmpeg=${FFMPEG:-ffmpeg}
command -v "$ffmpeg" >/dev/null || { echo 'Set FFMPEG to the decoder executable' >&2; exit 1; }

prepare() {
    local name=$1 url=$2 digest=$3 start=$4 crop=$5 fps=${6:-25} output=${7:-$1}
    if [[ ! -f "$name.mp4" ]]; then
        curl --proto '=https' --location --fail --show-error --silent --max-time 120 \
            --max-filesize 50000000 "$url" -o "$name.download"
        echo "$digest  $name.download" | sha256sum -c -
        mv "$name.download" "$name.mp4"
    fi
    echo "$digest  $name.mp4" | sha256sum -c -
    "$ffmpeg" -nostdin -v error -xerror -ss "$start" -i "$name.mp4" -map 0:v:0 \
        -vf "fps=$fps,crop=$crop,scale=1920:720:out_color_matrix=bt601:out_range=full,format=nv12" \
        -f rawvideo -y "$output.tmp"
    mv "$output.tmp" "$output.nv12"
}

google=https://storage.googleapis.com/gweb-uniblog-publish-prod/original_videos
prepare google "$google/A1_HERO_nm_CP_1.mp4" \
    11bf53fc79861cbb249375baa16e0c876798dfb92913e5fccc0d87c20a8b0ca3 0 1920:720:0:0 24 google24
if [[ ${1:-} == --google24 ]]; then exit 0; fi

# Keep the map only after the editorial zoom on the phone has ended.
prepare waze "$google/Waze_Assets_Oct_EventSchool_Zones_1920x1080_ALPHA_v04_1.mp4" \
    90c6338b7ec633e53557ccb66e55f32472043bd0314e0110e343bd5a96108104 6.6 384:144:768:384
prepare apple https://www.apple.com/105/media/us/maps/2021/8f40e529-c8aa-4eb5-a9a8-62b96c65c919/anim/hero/large_2x.mp4 \
    407d917b24a8201508f26078fdf08608d463a1389251fe5022f2126ffa3ff6a6 0 2880:1080:0:360
prepare google "$google/A1_HERO_nm_CP_1.mp4" \
    11bf53fc79861cbb249375baa16e0c876798dfb92913e5fccc0d87c20a8b0ca3 0 1920:720:0:0
