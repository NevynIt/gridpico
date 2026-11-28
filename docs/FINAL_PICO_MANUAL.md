# Gridpico Pico manual

This guide covers the installed DEV Pico image identified below. It separates what the image and pages expose from what has been demonstrated during operation. The browser screenshots are from the actual read-only volume on the Pi under headless Chrome automation. They are not human-operated permission, MIDI, audio or controller acceptance.

**Tested image:** UF2 SHA-256 `a56bcafdc693820a2bdb9ed62c874f29897823b82100be9dec503b4f07294aa7`. The mounted browser session used that image at USB path `1-1`, generation 33. The release receipt records full physical flash readback `4e446820eb35d01386be04f81d1e380f175538d33c50a37133f883ffe570632e`.

## Contents

1. [Start from the mounted drive](#1-start-from-the-mounted-drive)
2. [Open the browser tools](#2-open-the-browser-tools)
3. [Session evidence: gen33 mounted run](#3-session-evidence-gen33-mounted-run)
4. [Diagnostics and Pico CLI](#4-diagnostics-and-pico-cli)
5. [Physical APC controls](#5-physical-apc-controls)
6. [Panic and Audition](#6-panic-and-audition)
7. [Verified recovery](#7-verified-recovery)
8. [What this run did and did not verify](#8-what-this-run-did-and-did-not-verify)

## 1. Start from the mounted drive

1. Connect the Pico to the Pi and wait for its `GRIDPICO` application volume.
2. Open `HOME.HTM` from that volume. The home page links to Web APC (`INDEX.HTM`), Diagnostics (`DIAG.HTM`) and FM Instrument (`FM.HTM`). `VERSION.TXT` contains checksums for the four HTML files.
3. The tested volume was exposed as application IF4/LUN0, kernel read-only. All five files matched their checksums, and the Pi unmounted the volume without writing to it.

The capture below shows the real mounted `HOME.HTM` page opened by Pi automation. It confirms the file opened and its three links rendered. It does not show an operator using the page.

![HOME.HTM opened from the mounted read-only volume by Pi automation.](images/final-pico/mounted-home.png)

*Gridpico Home opened from the read-only Pico volume, with Web APC, Diagnostics and FM Instrument links.*

## 2. Open the browser tools

The tool pages expose independent controls. Select and connect each MIDI role that the page needs. Grant Web MIDI only through the browser’s permission flow, then select the intended OS MIDI port in the matching input or output selector. A port being listed or opened is not proof that MIDI messages pass through it.

On the Pico’s native USB MIDI device, **cable 0** is the musical pair: Web APC **Keybed TX** uses the Pico’s cable-0 MIDI input, and FM **System MIDI input** selects the Pico’s cable-0 MIDI output. **Cable 1** is the APC surface pair: Web APC **Panel TX** uses the cable-1 MIDI input, and **LED RX** listens to the cable-1 MIDI output. These USB cable numbers are separate from Gridpico’s logical inventory IDs. For Web APC key presses to reach FM, the isolated managed route **Computer MIDI In (2) → Computer MIDI Out (3)** must read **Active**, with both endpoints available. In gen33, port 2 was connected, port 3 was unavailable, and the target reported `AUTO_SKIP 2 3 computer-return`; no Web APC-to-FM route was established.

### Web APC

Open **Web APC** from Home. The page exposes **Keybed TX**, **Panel TX** and **LED RX** roles. Select the intended transport and direction for each role, then use that role’s **Connect** control. The page also has the APC keybed, Patch controls, Capture and Monitor.

![Mounted Web APC screen showing connected roles.](images/final-pico/mounted-web-apc.png)

*Mounted Web APC with native Panel TX and LED RX open. Keybed TX is unbound and no LED feedback was received.*

### FM Instrument

Open **FM Instrument** from Home. The page provides **Enable audio**, **Allow Web MIDI**, **System MIDI input**, **Connect** and **Disconnect**. To try it, enable audio from the page, allow Web MIDI in the browser, choose an input port and connect it. A selected input is only a MIDI source; the page still needs a functioning browser audio output.

![Mounted FM screen showing its audio status.](images/final-pico/mounted-fm-connected.png)

*Mounted FM Instrument after the native Keybed input opened. UI: “Audio enabled” / “No notes sounding.” The CDP call for Enable audio timed out; PCM was not measured.*

## 3. Session evidence: gen33 mounted run

The actual mounted run used Pi automation with headless Chrome. It opened the native FM input **Gridpico RP2040 Router Keybed** with SysEx disabled, and opened the Web APC **Panel TX** and **LED RX** roles. Keybed TX was not connected. These are port-open observations only. The physical APC did not enumerate during gen33.

The same-run Diagnostics inventory used these logical port IDs. These are Gridpico inventory IDs, not the opaque IDs shown by a browser's Web MIDI selector.

| Port ID | Direction | Inventory name | State |
|---:|---|---|---|
| 1 | Input | USB MIDI Interface In | Connected |
| 2 | Input | Computer MIDI In | Connected |
| 3 | Output | Computer MIDI Out | Disconnected |
| 4 | Output | USB MIDI Interface Out | Connected |
| 5 | Input | Audition | Disconnected |
| 6 | Input | Arturia MicroFreak In | Connected |
| 7 | Output | Arturia MicroFreak Out | Connected |

The FM and APC page-session wire records both show zero TX and zero RX. The CDP input reply for enabling FM audio timed out. The screen still showed “Audio enabled,” but no running audio graph, PCM output, MIDI note, browser audio signal or physical speaker output was verified. The session returned no LED bytes and included no physical panel gesture. A MicroFreak was attached, so use without an external instrument was not tested.

Stock and ordinary-descriptor Web MIDI requests returned `NotAllowedError` in the automation context. A separately authorized shared-descriptor context resolved a non-SysEx request and displayed “Choose a MIDI input.” This does not verify a human permission flow.

The inventory showed **Computer MIDI In** (port 2) connected while **Computer MIDI Out** (port 3) was disconnected. Native output readiness had retired after Web attachment. FM receive and LED receive share the same native EP83 readiness path. The saved trace does not identify why readiness retired.

Reopening a browser reader in the same device epoch (without a Pico restart or USB re-enumeration) does not rearm firmware. No recovery action for this output-readiness fault has been tested. Do not treat the FM page’s “Audio enabled” message as evidence that Computer MIDI Out, FM sound or LED feedback is working.

## 4. Diagnostics and Pico CLI

Diagnostics was not opened in the mounted Chrome session. From the mounted `HOME.HTM`, open **Diagnostics** (`DIAG.HTM`) and use its source-defined direct USB path:

1. Select **Web Serial CDC** and click **Connect**.
2. In the browser chooser, select the same Pico running Gridpico.
3. Use the plain serial terminal input (the page labels it **Pico terminal input**) to enter a supported command such as `help`, `inventory` or `status`.
4. Disconnect when finished.

This direct browser serial session is CDC, not MIDI, and is separate from the Pi loopback CLI and Pi LAN WebSocket CDC. The final image separately passed CDC `help`, `status`, paged Routing readback and stale-page refusal checks. Its `panic status` readback was `PANIC_STAGE CC123 NONE 0`; Panic was not invoked. No route edit was tested in the mounted run.

See the [Diagnostics browser contract](../api/browser-midi.md#shared-in-page-adapter) and the [CLI framing reference](../frontends/cli/README.md#serial-framing).

## 5. Physical APC controls

These steps describe the controls in the exact image source. The mounted run did not include a physical APC: it opened the Pico's native Panel and LED ports only. No physical control press, route change, visible LED response or receiver-side MIDI was witnessed.

### Change a route

In normal **Patch** view, a mapped matrix pad directly toggles that route. Scene buttons select/highlight source rows and Track buttons select/highlight destination columns; selecting them first is optional. Wait for the complete current page before acting on a route. A refused or stale update needs fresh readback and a fresh press.

To assign or replace a placement:

1. Press **Stop All Clips** to enter **Arrange**. This firmware does not drive an indicator lamp for Stop All Clips.
2. Press top-left **Assign** (`0x20`). Press a Scene button to choose the source row, then use Track 3/4 (left/right) to browse eligible source ports as needed. Candidate pads are indicators; do not press them. Press bottom-right **Confirm** (`0x07`).
3. Press **Assign** again. Press a Track button to choose the destination column, browse candidates with Track 3/4 as needed, then press **Confirm**.
4. Press **Stop All Clips** to return to Patch. Wait for the full current page. Only then inspect or deliberately toggle a mapped crosspoint.

Assign changes placement, not route state. To move a placement, choose **Move** (`0x21`), select its existing edge and another edge on the same axis, then Confirm. **Learn** (`0x22`) selects a Scene row and learns from a real source attack; that MIDI attack can pass through already-active routes. Confirm the selected source after the correct candidate is indicated.

Source-coded route feedback is steady green for Active, alternating amber for enabled Pending, dim for compatible Off with both endpoints available, and dark for empty, incompatible or unavailable Off. Arrange previews use blue for the selected action/candidate; Confirm is green when ready and red for error/ambiguity. This run did not return LED bytes or verify physical lamp appearance.

## 6. Panic and Audition

### Audition

The source-defined APC sequence requires an assigned, connected output. Enter Arrange with **Stop All Clips**, select **Audition** (`0x23`), choose the Track for the connected output, then make a fresh held **Audition** press. Release Audition or press Stop All Clips to end it. The source describes one bounded C3–G3–C4–G4–C5 phrase. The output must be available; the current run showed Computer MIDI OUT3 unavailable. No physical Audition gesture, receiver Note On/Off or audible result was tested.

### Panic

The source defines the CLI command `panic` to start CC123 All Notes Off on eligible outputs; `panic status` reads the current job. The final image's status was `PANIC_STAGE CC123 NONE 0`; no Panic command was invoked, and no receiver-side silence was measured.

On the physical APC, the exact image source maps holding **Shift** followed by a fresh **Record** press in Patch mode to Panic. This gesture was not tested on a physical APC in the final run. Do not read command availability or source mapping as proof that Panic was sent or that attached instruments stopped sounding.

See the [Routing contract](../api/routing.md) for the source-defined Patch, Assign, Learn, Audition and Panic controls.

![Physical controls in source; hardware gestures unverified.](images/final-pico/source-gesture-key.svg)

*Source-defined gesture order only; no hardware gesture or result is depicted.*

## 7. Verified recovery

The exact image passed its release recovery check: cooperative CDC BOOTSEL returned the same selected board to RP2040 ROM, the image verified, and normal startup returned without an additional flash write. This verifies the tested BOOTSEL return path. It is not a tested recovery for the native output-readiness fault described above. Use the [CLI serial framing and BOOTSEL reference](../frontends/cli/README.md#serial-framing) for the exact command format and follow the approved maintenance procedure for any firmware recovery.

## 8. What this run did and did not verify

| Verified in the gen33 mounted run | Not verified in that run |
|---|---|
| Read-only mounted volume and five matching package files | Human-operated browser permissions or direct-workstation use |
| Home, Web APC and FM pages opened from the mounted files | Web APC-to-FM operation without an external instrument |
| FM native input, Web APC Panel TX and LED RX ports opened | Any MIDI TX/RX event, periodic LED bytes or physical APC gesture |
| Inventory showed Computer MIDI In connected and Computer MIDI Out unavailable | FM audio graph, PCM, notes, browser audio signal or speaker output |
| Volume unmounted cleanly without writes | Physical Routing, Panic or Audition procedure |

Separate from the gen33 mounted-browser run, the final image passed CDC help, status, paged Routing readback, stale-page refusal and `panic status`. The cooperative CDC BOOTSEL return to ROM and normal startup without another flash write also passed. These do not verify physical Panic or a recovery action for the output-readiness fault.
