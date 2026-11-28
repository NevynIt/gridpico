#!/usr/bin/env bash
# Replay the pinned inputs and pack the FAT without building the firmware.
set -euo pipefail

bundle=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=${1:?Usage: prepare.sh NEW_OUTPUT_DIRECTORY [PROJECT_REPOSITORY]}
repo=$(realpath -- "${2:-.}")
prior_release=6c6fd6c10d3689c595dd41bcbb6db44f3c9fde31
base=05e3e543f4bb046be8111744e2a03c30a561d44e
assets=4e7424265c8dd095d9e74d6de2b1392e09562361

check_digest() {
    printf '%s  %s\n' "$1" "$2" | sha256sum --quiet -c -
}

source_manifest_digest() {
    (cd "$1" && find . -type f -printf '%P\0' | LC_ALL=C sort -z | xargs -0 sha256sum) |
        sha256sum | cut -d ' ' -f1
}

(cd "$bundle" && sha256sum --quiet -c SHA256SUMS)
mkdir -- "$out"
out=$(realpath -- "$out")
mkdir "$out/source"
git -C "$repo" show "$prior_release:release/pico-final/source-inputs.sha256" > "$out/base-source.sha256"
git -C "$repo" show "$prior_release:release/pico-final/asset-inputs.sha256" > "$out/asset-inputs.sha256"
git -C "$repo" show "$prior_release:release/pico-final/configure.sh" > "$out/configure.sh"
check_digest 926643cfe17a437138204dd3488e4f65ab4456ccf61ba77c9d3554cc5731f8e3 "$out/base-source.sha256"
check_digest d2125dcaa1a3a5e948cba75bd4056e74bb7eb8c22691babe8d11cdfa7317808d "$out/asset-inputs.sha256"
check_digest 8bf93def5a0e788ada7e4e69c7059877ce6ddaceeff2806759a13734967027fc "$out/configure.sh"
chmod +x "$out/configure.sh"

git -C "$repo" archive "$base" | tar -x -C "$out/source"
(cd "$out/source" && sha256sum --quiet -c "$out/base-source.sha256")
git -C "$out/source" apply --check --whitespace=nowarn "$bundle/patches/combined-panic-timing.patch"
git -C "$out/source" apply --whitespace=nowarn "$bundle/patches/combined-panic-timing.patch"
[[ $(source_manifest_digest "$out/source") == f033cda0177dc9a16192ed5832e76b5ecf208491f36ed4b2264a8d4631e93a6e ]]
git -C "$out/source" apply --check --whitespace=nowarn "$bundle/patches/usb-manual-bundle.patch"
git -C "$out/source" apply --whitespace=nowarn "$bundle/patches/usb-manual-bundle.patch"
[[ $(source_manifest_digest "$out/source") == 43d7c2dac4fec3ec3af070d05acf320f099a84c75c141108544bfbcb088478c8 ]]
(cd "$out/source" && sha256sum --quiet -c "$bundle/source-inputs.sha256")
printf 'Verified exact 260-file firmware source replay.\n'

# Keep a detached Git HEAD so the asset stager can record the base revision.
git clone -q --shared --no-checkout -- "$repo" "$out/asset-source"
git -C "$out/asset-source" checkout -q --detach "$assets"
(cd "$out/asset-source" && sha256sum --quiet -c "$out/asset-inputs.sha256")
git -C "$out/asset-source" apply --check --whitespace=nowarn "$bundle/patches/web-apc-shift.patch"
git -C "$out/asset-source" apply --whitespace=nowarn "$bundle/patches/web-apc-shift.patch"
cmake -Dsource_dir="$out/asset-source" -Dasset_dir="$out/shift-stage" \
    -P "$out/asset-source/app/stage_gridpico_assets.cmake"
python3 "$bundle/stage-manual.py" "$out/shift-stage" "$bundle/MANUAL.HTM" "$out/staged-assets"
(cd "$out/staged-assets" && sha256sum --quiet -c "$bundle/staged-assets.sha256")
python3 "$out/source/app/pack_pico_usb_drive.py" "$out/staged-assets" "$out/gridpico-tools.fat"
(cd "$out" && awk '$2 == "gridpico-tools.fat"' "$bundle/artifacts.sha256" | sha256sum -c -)
