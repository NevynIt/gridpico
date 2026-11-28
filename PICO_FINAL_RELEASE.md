# Pico7 final DEV firmware source

The pinned Pico release snapshot preserves the exact firmware source for UF2 `a56bcafdc693820a2bdb9ed62c874f29897823b82100be9dec503b4f07294aa7`. The 260-file source snapshot at `05e3e543f4bb046be8111744e2a03c30a561d44e` matches the [qualified source manifest](release/pico-final/source-inputs.sha256). The snapshot includes the Pico interface and status light code used to produce this image. The merged main tree also includes portable changes, so rebuild the installed image from the pinned source commit below.

The firmware uses normal Pico7, PIO USB, wide routing, read-only PAT2, the existing CDC CLI, physical APC and CDC CC123, and the read-only MSC asset drive. The exact image passed independent static audit and was installed on the DEV Pico on 2026-11-28 at 12:18:01 UTC. Physical flash readback, no-write BOOTSEL return, and the read-only FAT mount with all five file hashes passed. Mounted-browser MIDI delivery and FM audio remain open. The physical Panic transport result is recorded below. The [artifact manifest](release/pico-final/artifacts.sha256) identifies the tested binary and the original recovered ELF. The repository contains the source and checksums for this firmware image.

## DEV closeout status

The same Pico completed a no-write BOOTSEL recovery on 2026-11-28 at 15:14:10 UTC and returned at USB generation 33. The 2 MiB flash readback still matched `4e446820eb35d01386be04f81d1e380f175538d33c50a37133f883ffe570632e`. The fresh PIO USB census found the USB MIDI Interface and MicroFreak. Circuit Tracks and the APC did not enumerate, so no physical Panel or LED role was available for a Shift+Record test. The retained downstream control failure could not be attributed to a device.

The installed read-only volume contains `HOME.HTM`, `INDEX.HTM` (Web APC), `FM.HTM`, `DIAG.HTM`, and `VERSION.TXT`. All five file hashes passed through an actual read-only mount. On 2026-11-28 the same Pico’s mounted Home, FM and Web APC pages opened in sandboxed Chromium on the directly attached Pi. The stock headless permission request was declined. A temporary automation grant in a disposable file context allowed ordinary Web MIDI with SysEx disabled. FM opened the Pico’s native cable 0 receiver, and Web APC opened the native cable 1 Panel and LED ports.

Computer MIDI Out 3 remained disconnected in the Pico’s CDC readback with the FM receiver open. Web APC received no periodic LED feedback, so the test ended before a Panel gesture or Keybed note. FM audio was unverified. The private volume was unmounted and its hash rechecked. The readback confirmed unchanged routing and layout.

At 15:46 UTC, physical Panel and LED were still unbound. After the operator rebooted the rig and Pi, a fresh inventory at 16:17 UTC found the APC Key 25 mk2 and Circuit Tracks alongside the USB MIDI Interface and MicroFreak. Physical Panel 10 and LED 11 were bound. The initial physical observer closed before a press was coordinated.

A later read-only observer captured a fresh CC123 job at 16:26:59.525 UTC. It recorded all 16 USB transport completions on each of four outputs, MicroFreak, USB MIDI Interface, APC musical output, and Circuit Tracks. The retained USB trace corroborated the final four channels on each output. The observer sent no CDC Panic command. The operator reported several physical Panic presses around the observation without a clock. The trace did not retain Shift or Record edges, so no individual press was matched to the completion time. That capture did not measure receiver sound.

In a separate hands-on check on Circuit Tracks, the operator heard a note start, switched its route Off, and heard the sound continue after Note Off. Physical Panic then stopped that sound. The operator reported that MicroFreak continued sounding after CC123. These are listening observations without an exact clock time, raw button trace, or audio recording.

A one-time bench recovery sent explicit Note Off for every key on all 16 channels to MicroFreak alone. All 2,048 packets had matching USB completions. The owner restored and verified the original route set, placements, roles, and Auto reasons. The operator then confirmed that the MicroFreak went quiet. This recovery was driven from the host. The installed Panic action sends CC123. The next candidate will combine CC123 and the explicit Note Off sweep in one activation.

The post-reboot mounted run reproduced the browser result. The FM and Web APC MIDI ports opened, but OUT3 stayed unavailable and the browser received no LED feedback. No Panel gesture, Keybed note or FM audio was verified. Both bench windows closed and the volume unmounted with matching media and routing readbacks.

The [illustrated Pico manual](docs/FINAL_PICO_MANUAL.md) covers mounted access, routing, Audition, both Panic entry points, and recovery. Its screenshots come from the mounted gen33 run. The installed volume has no manual copy.

## Reproduce the Pico build

Use the tool and SDK versions in [tool versions](release/pico-final/tool-versions.txt). The [external input manifest](release/pico-final/external-build-inputs.sha256) records their exact bytes and original local paths. Use matching inputs if your paths differ. The [configure recipe](release/pico-final/configure.sh) accepts CMake path overrides after the build directory. It builds only the Pico router profile.

From the root of a clone containing the release history, check out the pinned firmware and assets into separate detached worktrees. The staging script reads the asset checkout's Git revision to generate `VERSION.TXT`.

```bash
repo=$(pwd)
refs="$repo/release/pico-final"
work=$(mktemp -d)
git worktree add --detach "$work/source" 05e3e543f4bb046be8111744e2a03c30a561d44e
(cd "$work/source" && sha256sum -c "$refs/source-inputs.sha256")
cp "$refs/configure.sh" "$work/"
git worktree add --detach "$work/asset-source" 4e7424265c8dd095d9e74d6de2b1392e09562361
(cd "$work/asset-source" && sha256sum -c "$refs/asset-inputs.sha256")
cmake -Dsource_dir="$work/asset-source" -Dasset_dir="$work/staged-assets" \
  -P "$work/asset-source/app/stage_gridpico_assets.cmake"
python3 "$work/source/app/pack_pico_usb_drive.py" "$work/staged-assets" "$work/retained-tools.fat"
(cd "$work" && sha256sum -c "$refs/staged-assets.sha256")

"$work/configure.sh" "$work/build"
cmake --build "$work/build" --target gridpico_rp2040_router
```

Compare the BIN and UF2 SHA-256 values to [artifacts.sha256](release/pico-final/artifacts.sha256). ELF debug paths and map paths can vary with the local build root. Keep the original ELF untouched during section inspection.
