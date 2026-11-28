# Gridpico Pico manual

This guide is tied to the installed DEV Pico image below. It separates read-only mounted browser observations, Web APC controls, CDC results, and earlier operator evidence. Web APC here means the browser control surface, not a physical APC keypress.

**Installed image:** UF2 SHA-256 `f17dde017f9a21d7e20de0f2b6febd0e78699931b2406cad50deaaf6b893504b`. Physical whole-flash readback: `07164c1db876136ab74433e74ed900541a6591d748a8b90a85fb640e10178914`.

## Contents

1. [Start from the mounted drive](#1-start-from-the-mounted-drive)
2. [Open the browser tools](#2-open-the-browser-tools)
3. [Final mounted session](#3-final-installed-image-and-mounted-browser-session)
4. [Diagnostics and Pico CLI](#4-diagnostics-and-pico-cli)
5. [Physical APC controls](#5-physical-apc-controls)
6. [Panic and Audition](#6-panic-and-audition)
7. [Verified recovery](#7-verified-recovery)
8. [Evidence and remaining checks](#8-evidence-and-remaining-checks)

## 1. Start from the mounted drive

1. Connect the Pico to the Pi and wait for its `GRIDPICO` application volume.
2. Open `HOME.HTM`. Its tiles open Web APC (`INDEX.HTM`), Diagnostics (`DIAG.HTM`), FM Instrument (`FM.HTM`) and Pico Manual (`MANUAL.HTM`).
3. On `f17dde01`, the IF4/LUN0 FAT mounted kernel- and VFS-read-only. All six files matched the sealed manifest. The owner unmounted it and verified the media again without writes.

![Mounted HOME.HTM showing Web APC, Diagnostics, FM Instrument and Pico Manual tiles.](images/final-pico/mounted-home.png)

*Visible tiles: Web APC · Diagnostics · FM Instrument · Pico Manual.*

On `f17dde01` gen6, the Home tile opened the bundled `MANUAL.HTM` from the mounted volume. The screenshot below shows that page and its embedded historical `a56bcafd`/gen33 provenance. That older label is not the currently installed image identity. This GitHub revision was not staged to the mounted drive.

![Mounted MANUAL.HTM open from HOME.HTM, showing its title and contents.](images/final-pico/mounted-manual.png)

*Visible heading: “Gridpico Pico manual.” Its body shows historical `a56bcafd`/gen33 provenance; the running image for this capture was `f17dde01` gen6.*

## 2. Open the browser tools

Select and connect each MIDI role needed by the page. A port listing or open state does not prove that messages reach an instrument.

On the Pico's native USB MIDI device, **cable 0** is the musical pair: Web APC **Keybed TX** uses the Pico's cable-0 MIDI input, and FM **System MIDI input** selects the Pico's cable-0 MIDI output. **Cable 1** is the APC surface pair: Web APC **Panel TX** uses the cable-1 MIDI input, and **LED RX** listens to the cable-1 MIDI output. Cable numbers are separate from Gridpico's logical inventory IDs. Web APC key presses reach FM only when the managed **Computer MIDI In (2) → Computer MIDI Out (3)** route is Active. In the held observer snapshot, **Computer MIDI Out (3)** was connected but had no assigned Patch Track. The only Auto routes to it were **6→3, 8→3 and 10→3**. They were Active while the observer was held and became Pending after it was released; 2→3 was absent. No route or keybed note was sent.

### Web APC

Open **Web APC** from Home. The browser page exposes **Keybed TX**, **Panel TX** and **LED RX**. Select each role's transport and direction, then use its **Connect** control. The page also provides the virtual APC keybed, Patch controls, Capture and Monitor.

### FM Instrument

Open **FM Instrument** from Home. Choose **System MIDI input** and connect the intended source. The mounted screenshot below shows the literal status `Connected to Gridpico RP2040 Router Keybed.` This confirms the input opened in that session; it does not establish a note or audio output.

![Mounted FM Instrument showing “Connected to Gridpico RP2040 Router Keybed.”](images/final-pico/mounted-fm-connected.png)

*Visible status: “Connected to Gridpico RP2040 Router Keybed.”*

## 3. Final installed image and mounted browser session

The installation receipt identifies `f17dde01` and a full physical readback. On normal startup the named inventory reported **20 Active routes**, with the physical APC at Panel 12 bound and LED 13 reserved. The six mounted files were checked read-only. The Home-to-Manual navigation is shown in §1.

The later browser session opened FM **System MIDI input** on native cable 0, plus Web APC **Panel TX** and **LED RX** on cable 1. **Computer MIDI Out (3)** was connected but had no assigned Patch Track. The only Auto routes to it were **6→3, 8→3 and 10→3**, Active while the observer was held and Pending after release; **2→3** was absent. No manual route edit, Audition or musical stimulus occurred. The FM input opened, but its terminal recorded zero MIDI TX and zero MIDI RX; no PCM was measured. The visible FM status is connection evidence only.

In Web APC, the mounted page entered **Arrange**, returned to **Patch**, and rendered orange and green route cells from LED feedback. The browser receive checkpoint counted **53 LED RX events**. No mapped route cell was toggled. These are colors painted in the Web APC page, not a physical APC lamp observation.

![Mounted Web APC after entering Arrange.](images/final-pico/mounted-web-apc-arrange.png)

*Mounted Web APC capture after the Arrange transition.*

![Mounted Web APC after returning to Patch, with orange and green route cells visible.](images/final-pico/mounted-web-apc-patch-feedback.png)

*Mounted Web APC capture after Patch returned and LED feedback painted the page.*

Panel TX recorded two **Stop All Clips** down/up pairs for Arrange entry and exit: `90 51 7F`, `80 51 00`, repeated once. The mouse **Shift** control then produced `90 62 7F` followed by `80 62 00`. The held and released screenshots show the visible control cue. This records the mouse modifier's down/up pair; it does not show another control being operated while Shift was held.

![Mounted Web APC with mouse Shift held.](images/final-pico/mounted-web-apc-shift-held.png)

*The Web APC Shift control is visibly held.*

![Mounted Web APC after mouse Shift was released.](images/final-pico/mounted-web-apc-shift-released.png)

*The Web APC Shift control is visibly released.*

The physical APC enumerated during this installed image's checks, but the mounted browser session did not include a physical APC button press. The source-defined physical controls are described separately in §5.

## 4. Diagnostics and Pico CLI

The mounted browser session did not open the Diagnostics page or its Web Serial chooser. For direct browser CDC, open **Diagnostics** (`DIAG.HTM`), select **Web Serial CDC**, click **Connect**, choose the same Pico, then enter one supported command per line in **Pico terminal input**. Disconnect when finished. This is USB CDC, not MIDI.

The live Panic result in §6 came from a separate plain CDC terminal, not from a Diagnostics browser action. Use `help` and `inventory` to inspect current commands and ports. See the [Diagnostics browser contract](../api/browser-midi.md#shared-in-page-adapter) and [CLI framing reference](../frontends/cli/README.md#serial-framing).

## 5. Physical APC controls

The following physical actions describe the installed source mapping. The latest mounted screenshots show the **Web APC browser page**, not physical APC button presses. Although the APC enumerated, this session did not record a physical control press or verify the physical APC's lamps.

### Change a route

In normal **Patch** view, a mapped matrix pad directly toggles that route. Scene buttons select/highlight source rows and Track buttons select/highlight destination columns; selecting them first is optional. Wait for a complete current page before acting. A refused or stale update needs fresh readback and a fresh press.

To assign or replace a placement:

1. Press **Stop All Clips** to enter **Arrange**. The firmware does not drive an indicator lamp for Stop All Clips.
2. Press top-left **Assign** (`0x20`). Press a Scene button to choose the source row, then use Track 3/4 to browse eligible source ports as needed. Candidate pads are indicators; do not press them. Press bottom-right **Confirm** (`0x07`).
3. Press **Assign** again. Press a Track button to choose the destination column, browse with Track 3/4 as needed, then press **Confirm**.
4. Press **Stop All Clips** to return to Patch. Wait for the complete current page before inspecting or deliberately toggling a mapped crosspoint.

Assign changes placement, not route state. To move a placement, choose **Move** (`0x21`), select its existing edge and another edge on the same axis, then Confirm. **Learn** (`0x22`) selects a Scene row and learns from a real source attack; that MIDI attack can pass through already-active routes.

Source-defined feedback is steady green for Active, alternating amber for enabled Pending, dim for compatible Off with both endpoints available, and dark for empty, incompatible or unavailable Off. Arrange previews use blue for the selected action/candidate. Confirm is green when ready and red for error/ambiguity. In the mounted browser run, LED RX events painted the Web APC page; this is not evidence that the physical APC lamps were seen.

### Source-defined controls map

![Source map of the physical APC control locations; it is not a live hardware screenshot.](images/final-pico/physical-apc-map.svg)

*Source mapping only. Physical controls were not pressed in the mounted browser session.*

## 6. Panic and Audition

### Audition

The source-defined APC sequence requires an assigned, connected output. Enter Arrange with **Stop All Clips**, tap and release **Audition** (`0x23`), choose the Track for the connected output, then make a fresh held **Audition** press. Release Audition or press Stop All Clips to end it. The source describes one bounded C3–G3–C4–G4–C5 phrase. Audition was not performed in the mounted browser session; no receiver note or PCM was measured.

### Live combined Panic · CDC · `f17dde01`

A single bare `panic` command in the separate live CDC trial was accepted with exact `OK\r`. The combined job finished partially: **3 of 4 outputs** completed in **624.088 ms**. USB MIDI Interface Out (4) had 16 requests, but its accepted count was unconfirmed; the other three outputs reported 16/16 complete. The USB MIDI Interface later appeared disconnected. The receipt does not establish why, and no receiver or acoustic result was measured. The CLI `panic status` reports CC123 status. The separate bench timing trace supplies the partial combined-job result above. Transport completion is not proof that an instrument stopped sounding.

### Separate earlier operator and host evidence

In an earlier image/run, Jill reported a physical CC123 action silenced Circuit Tracks while MicroFreak remained sounding. HAL's separate, one-time host-driven sweep of **2,048 explicit Note Off messages** later silenced MicroFreak. This is evidence of that host recovery action, not an installed sweep procedure. Neither listening result is time-correlated with the separate 64-message CC123 transport receipt.

The installed source also maps holding physical **Shift** followed by a fresh **Record** press in Patch mode to Panic; release Record, then Shift. The Web APC mouse Shift press/release captured in §3 is a separate browser control. The current mounted run did not record a physical Shift+Record action.

See the [Routing contract](../api/routing.md) for source-defined Patch, Assign, Learn, Audition and Panic controls.

## 7. Verified recovery

The exact `f17dde01` image passed cooperative CDC BOOTSEL recovery: the same selected board returned to RP2040 ROM, the image verified, and normal startup returned without another flash write. This verifies the tested BOOTSEL return, not an output-specific recovery for the later disconnected USB MIDI Interface. See the [CLI serial framing and BOOTSEL reference](../frontends/cli/README.md#serial-framing) and use the approved maintenance protections for any firmware recovery.

## 8. Evidence and remaining checks

| Verified evidence | Still unverified |
|---|---|
| `f17dde01` installed and full physical readback matched | Human-performed musical audition or instrument response |
| Six files matched hashes on read-only IF4/LUN0; Home opened the mounted predecessor Manual | This GitHub manual revision staged on the Pico volume |
| Mounted Web APC entered Arrange, returned to Patch and displayed LED-fed colors | Physical APC button presses or physical lamp appearance |
| Web APC mouse Shift visibly held/released with the captured Panel TX pair | A shifted action on another control, physical Shift+Record or live route edit |
| FM cable-0 input opened; OUT3 was connected. Auto routes 6/8/10→3 were Active while held and Pending after release; 2→3 was absent. FM TX/RX were zero. | Audition, keybed notes, PCM or speaker output |
| Live CDC `panic` was accepted; 3/4 outputs completed in 624.088 ms | Receiver-side or acoustic Panic success, or the cause of the USB MIDI Interface result |
| Cooperative CDC BOOTSEL return and restart passed without another write | Any broader recovery guarantee |

The browser screenshots are actual mounted captures. Home opened the mounted manual, whose visible body retains historical `a56bcafd`/gen33 provenance; this revision itself was not staged. Web APC mouse and LED feedback are browser evidence, not physical APC gesture or lamp evidence. The live combined Panic result is a separate CDC trial.