# Pico7 laptop candidate 84f2b72d

This candidate addresses J351 on the normal Pico7 profile. The exact [firmware source commit](https://github.com/NevynIt/gridpico/tree/672d4a17f1310de3a9689caf850b039716d0e892) is on `release/pico-j351`. It contains precisely the 261 [source files](source-inputs.sha256) used for the candidate. The parent is the exact `f17dde01` firmware source replay. [Review the firmware diff](https://github.com/NevynIt/gridpico/compare/ed22d15...672d4a1).

Reviewed changes place Computer MIDI In and Out in available Patch slots and require a visible source and destination for new Computer-input Auto routes. Cable 0 remains musical and cable 1 remains APC Panel/LED. A current LED transfer can settle after delayed host MIDI reads without replaying stale native notes. The mounted pages explain port roles. Plain Pico CDC commands produce human replies, and a command-local `-m` requests the structured reply. Portable sticky Machine/Human transcripts were verified unchanged. For native USB CDC, use the plain Web Serial terminal in Diagnostics. Enter bare commands for readable replies or `routing -m` to see the structured records in the terminal.

## Known Diagnostics limitation

The mounted `DIAG.HTM` is byte-identical to the predecessor. Its graphical Routing panel sends bare commands over direct Web Serial and expects Machine replies. This candidate defaults those commands to Human replies. The panel is therefore incompatible with this candidate's native CDC path. The unchanged parser also assumes an echoed command, a terminating prompt and at most 13 routes.

There is no verified direct Web Serial adapter for this candidate. Appending `-m` manually works in the Pico CDC fixture. A graphical adapter would also need to identify the selected CLI provider and handle its framing and route pages. The USB VID/PID and the chooser do not distinguish the old and new CLI. No adapter is included in `84f2b72d`.

## Reproduce the build

Start from a GitHub clone with the full release history. The candidate firmware and staged asset inputs are deliberately pinned separately. The offline manual, Home and Diagnostics bytes are unchanged from the [f17dde01 package](../f17dde01/README.md). Use its SDK and [tool pins](../tool-versions.txt).

```sh
git fetch origin release/pico-j351
bundle="$(pwd)/release/pico-final/84f2b72d"
work="$(mktemp -d)/84f2b72d"
"$bundle/prepare.sh" "$work" "$(pwd)"
"$work/configure.sh" "$work/build"
cmake --build "$work/build" --target gridpico_rp2040_router --parallel 4
awk '$2 == "gridpico-tools.fat" || $2 ~ /\.(bin|uf2)$/' "$bundle/artifacts.sha256" |
  (cd "$work/build" && sha256sum -c -)
```

The preparation script verifies the exact firmware source, replays the former asset stage and applies [the reviewed guidance overlay](staged-guidance.patch). It checks all [six staged files](staged-assets.sha256) and the deterministic FAT. The build uses the original [configure recipe](configure.sh). SDK and tool settings can be overridden as documented for the predecessor. ELF debug paths and map paths depend on the build root.

## Verification status

The single ARM link and independent static audit passed. [Artifact hashes](artifacts.sha256) identify UF2 `84f2b72d4959825ee37791a80a876f6feef93a470732295146a8e0aa1b1b3bca`, the linked ELF, BIN, map and exact six-file FAT. Independent checks reproduced all 2,057 UF2 blocks from the ELF loads. The stack audit found 3,536 B including two IRQ allowances, below the 3,840 B budget. The read-only media and PAT2 paths, USB descriptors and BOOTSEL recovery entry were retained.

This is the laptop retest candidate. The team has no reported installation or live laptop result for it. Physical routing Off behavior, Web APC LED feedback, audible FM and readable CDC remain to be confirmed on the laptop. The UF2 is not included in GitHub.
