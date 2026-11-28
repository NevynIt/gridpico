# Pico7 DEV release f17dde01

The UF2 installed on the selected DEV Pico on 2026-11-28 is `f17dde017f9a21d7e20de0f2b6febd0e78699931b2406cad50deaaf6b893504b`. Builder linked the 260-file source manifest `43d7c2dac4fec3ec3af070d05acf320f099a84c75c141108544bfbcb088478c8` and the six staged files in manifest `4457d95d7f920aa8fcd9b3ff970f1120979aaae3b1a4e8d70cb4ee05fe861317`. The input handoff seal was `961c006df11fb5d8433149f34fe0ab397480026bc7946d0606fb05c09d0377ec`. [Source manifest](source-inputs.sha256) · [Staged asset manifest](staged-assets.sha256)

[Artifact hashes](artifacts.sha256) use relative filenames with the same digests as Builder's immutable original manifest `4940936ba6dbc997aa47a287b267e4474778901515fac07f7594ae5509658c00`. It covers the UF2, BIN, ELF, linker map and FAT. Builder verified BIN and UF2 reconstruction from the original ELF. The prior [a56bcafd release](../../../PICO_FINAL_RELEASE.md) retains its own manifests and historical source pin.

## Reproduce the inputs and FAT

Use a clone with full release history and the tools and SDK in the earlier [tool versions](../tool-versions.txt) and [external input manifest](../external-build-inputs.sha256). All 584 observed external input and tool hashes for this link matched that earlier manifest. The configure recipe's bytes also match the earlier pin. SDK and tool paths can be supplied as CMake overrides.

From the root of the clone, pass a new output directory to `prepare.sh`. It verifies the bundle, replays and hashes the source, generates the assets and packs the FAT.

```bash
bundle="$(pwd)/release/pico-final/f17dde01"
work="$(mktemp -d)/f17dde01"
"$bundle/prepare.sh" "$work" "$(pwd)"
```

The firmware replay starts at historical commit `05e3e543f4bb046be8111744e2a03c30a561d44e`, the published source for `a56bcafd`. Its 260 files match input manifest `926643cfe17a437138204dd3488e4f65ab4456ccf61ba77c9d3554cc5731f8e3` for the sealed `d6c84f44` build. The replay applies the full combined Panic and timing patch `d0a987ef0cf30a72a6fb35c4efb2ff90a669b2485426e6d192115c0ee397edb9` to that exact base. It then applies the full packaging patch `bc37ea5acdd2fae493a5184cec8ff0e526b98cf67ee8ed3ec4896b03d3ad390c`. [Timing patch](patches/combined-panic-timing.patch) · [Packaging patch](patches/usb-manual-bundle.patch)

The assets are staged from a separate detached checkout at `4e7424265c8dd095d9e74d6de2b1392e09562361`. The stager reads Git HEAD for `VERSION.TXT`. After verifying the earlier eight [asset source hashes](../asset-inputs.sha256), the replay applies the published Web APC Shift patch `eeac09d9d5ca6a921df4bd09830c901b9df9ad705ae179d57d4e341464043ae4`. It inserts the relative Manual link and manifest record using the approved [49,546-byte manual](MANUAL.HTM), SHA-256 `718d654c388d4eafedbb155e79837a9b42669e0ac5d9141235db87586cc78108`. This manual copy is the stable input. Its [original Documentation source hashes](manual-SOURCE.SHA256) include the exact Shift INDEX. [Shift patch](patches/web-apc-shift.patch) · [Shift stage hashes](shift-stage.sha256) · [Manual stager](stage-manual.py)

The final image is 393,216 bytes with 756 of 759 data clusters used. It contains HOME, Web APC, Diagnostics, FM, Manual and VERSION. The VERSION digest is `6faf14e6e1dab5441445bd2a5fa9ee7de4635dcf323ed81bf6b8d223cf500b07`; the FAT digest is `f3e5bc7375f819ddfa9318ffd18c1cbc676d2048bca0779570a9ca83a8ac6fd7`.

## Rebuild the firmware

Builder used Waveshare RP2040 Zero, MinSizeRel, normal Pico7, wide Routing pages and bitmap, CC123 Panic, read-only PAT2 boot and read-only MSC. The prepared configure script uses the exact recorded flags and the six staged inputs.

```bash
"$work/configure.sh" "$work/build"
cmake --build "$work/build" --target gridpico_rp2040_router --parallel 4
awk '$2 == "gridpico-tools.fat" || $2 ~ /\.(bin|uf2)$/' "$bundle/artifacts.sha256" |
  (cd "$work/build" && sha256sum -c -)
```

The ELF debug paths and linker map paths depend on the build root. Preserve the sealed original ELF and map for audit comparison.

## Which source was linked

The recorded Ninja build and compiler dependencies identify 54 repository inputs. Against main at `0f809c92aebdb2e09b0d2fed34b21621b3205c44`, 43 input files match byte-for-byte and 11 differ. The release carries the pinned Pico routing interface and onboard status sources, plus the combined Panic, MIDI queue fencing, timing diagnostics and exact media packing inputs. Main retains the portable Panic-sweep declarations and GP16 cadence sources. Use the isolated replay for release reproduction so those main inputs retain their own history. [Exact input comparison](linked-source-vs-main.tsv)

## Installed DEV evidence

- The same-board generation-6 install passed whole-flash verification and the read-only mount matched all six file hashes. The mounted Home link opened the approved manual.
- One admitted combined Panic reached terminal in **624,088 μs with three of four outputs fully confirmed**. USB MIDI Interface OUT4 remained unconfirmed and eight incident routes moved to Pending. This was a partial transport result.
- The mounted Web APC trial passed reversible Arrange, returned LED feedback, and balanced Shift press and release in the scoped Chromium test. FM opened the selected input. **FM audio remains open**.

The retained receipt digests are `4af089ffbedddb743fbffeb1912f40857e6ec8b614626625bccdb82610647375` for install, `7d5e1d900f411d5d818835e4075073e2c17f9a078c8d37596815aafa5394652a` for Panic timing, and `396e2074900224eff9065a576bc9c4374156415af0959b57140e13cda7b653de` for the mounted-browser trial.
