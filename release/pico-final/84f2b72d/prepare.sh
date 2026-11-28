#!/usr/bin/env bash
set -euo pipefail
bundle=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=$(realpath -m -- "${1:?Pass a fresh output directory}")
repo=$(realpath -- "${2:-.}")
candidate=672d4a17f1310de3a9689caf850b039716d0e892

(cd "$bundle" && sha256sum --quiet -c SHA256SUMS)
git -C "$repo" cat-file -e "$candidate^{commit}"
mkdir "$out"
"$bundle/../f17dde01/prepare.sh" "$out/predecessor" "$repo"
mkdir "$out/source"
git -C "$repo" archive "$candidate" | tar -x -C "$out/source"
(cd "$out/source" && sha256sum --quiet -c "$bundle/source-inputs.sha256")
cp -a "$out/predecessor/staged-assets" "$out/staged-assets"
git -C "$out/staged-assets" apply --check "$bundle/staged-guidance.patch"
git -C "$out/staged-assets" apply "$bundle/staged-guidance.patch"
(cd "$out/staged-assets" && sha256sum --quiet -c "$bundle/staged-assets.sha256")
cp -- "$bundle/configure.sh" "$out/configure.sh"
python3 "$out/source/app/pack_pico_usb_drive.py" "$out/staged-assets" "$out/gridpico-tools.fat"
awk '$2 == "gridpico-tools.fat"' "$bundle/artifacts.sha256" | (cd "$out" && sha256sum -c -)
printf 'Verified 84f2b72d firmware source, staged assets and FAT.\n'
