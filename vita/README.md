# Need for Speed 4: High Stakes on PS Vita

## Install the release

1. Download `NFS4-Vita.vpk` from the [project releases](https://github.com/NeverStock/nfs4-recomp/releases/latest). Transfer it to your Vita and install it with VitaShell. Keep your existing game bubble when upgrading.
2. Open **High Stakes** once to create `ux0:data/nfs4hs/`. Copy your own US PlayStation disc image (SLUS-00826, raw BIN) into that folder as `disc.bin`. The game files are separate from the installer.
3. Reopen the game. Settings, memory cards and reports stay under `ux0:data/nfs4hs/`.

The release checks your [US disc image](../README.md#disc-compatibility) before boot. Keep the memory card inserted until the check completes. A split image must include every part in order. To recheck an unchanged file, remove `ux0:data/nfs4hs/disc.bin.verified`.

VitaShell may report extended permissions for the separate offline installer.
The game uses a safe SELF. After confirmation, the installer writes only the
inactive update slot for this title. If your system disallows that helper,
you can still play offline and update by installing a newer VPK.

## Updates

The game checks GitHub Releases in the background when you first reach
**Game Setup**. Open **Updates** and select **Auto On** or **Auto Off** to
toggle automatic checks. **Check Now** runs a manual check at any time.
The game offers a new release in this same menu. Choose **Update Now**
to download and install it or **Later** to continue playing. Choose
**Cancel** to stop a transfer. Reopen the game after installation.
Disabling automatic checks creates `ux0:data/nfs4hs/updates.off`.
The game still verifies installed updates locally when offline.

Both game and installer verify the release signature and download hash.
The installer writes a new slot under `ux0:app/NFSH00004/` and publishes its
signed manifest last. A partial update fails validation and the previous
version remains usable. Hold **L + R** when opening the game to run the
original bundled version for one session. Use a newer complete VPK to refresh
the installer, security key or LiveArea artwork.

## Build the release

Run the project translation and the release signing header preparation first.
The following commands use the VitaSDK and SDL2 setup described below.

```powershell
& build/.tools/python/python.exe vita/build.py --output build/vita/arm --projected-precision --direct-gxm --independent-sim
& build/.tools/python/python.exe vita/devbuild.py --release --output build/vita/arm --package build/vita/NFS4-Vita.vpk
```

Publish both `NFS4-Vita.vpk` and the adjacent `nfs4.self` with the release's
signed manifest. The first packaging step fetches SHA-256 pinned VitaSDK
libcurl, Mbed TLS, zlib, Zstandard, their notices and Mozilla root certificates.
Subsequent builds reuse the verified cache under the ARM build directory.
These release commands compile with `-O2`. To experiment with link-time
optimization, use a separate output directory and add `--lto` to the first
command. On Windows, the build places the discovered GNU Make executable on
the build process's PATH so the linker can schedule four partitions at once.
On a Windows host with PowerShell 7 and LLVM-MinGW, run
`./vita/check_release.ps1 -Compiler C:/path/to/clang++.exe` to test
signature rejection, downgrade protection and interrupted updates using
a throwaway key and simulated storage.

## Development builds

This target builds the three game modules from the patched PC
recompilation in `generated/` into ARMv7 code. It targets the US PlayStation
disc with boot executable `SLUS_008.26`. Game data stays on the original disc
image. The game modules and the platform runtime are linked into the same SELF.

Run from the root of the PC port. Use the VitaSDK in the bridge checkout or
set `VITASDK` to another installation. The native target links the SDL2 GXM renderer
statically. Set `NFS4_SDL_ROOT` to the SDL2 Vita install prefix containing
`include/SDL2` and `lib/libSDL2.a`. The build also finds the SDL2 toolchain
in the adjacent Redriver2 project. The optional Windows graphics reference
uses GLES headers under `NFS4_PVR_ROOT/PVR_PSP2/include`.

```powershell
& build/.tools/python/python.exe vita/build.py --lto --projected-precision --direct-gxm --independent-sim
& build/.tools/python/python.exe vita/devbuild.py
```

The installable development package is `build/vita/NFS4-High-Stakes-dev.vpk`
and the title ID is `NFSH00004`. Missing translated entry points cause the build
to fail. Unimplemented platform calls stop the diagnostic title and record
the service and guest return address. The generated
`build/vita/dev/unimplemented.txt` checks link coverage only.

VPK 00.02 supplies the LiveArea name, icon, background and gate. Updating the
old bootstrap in place can leave the default LiveArea background and gate.
If that happens, back up the memory cards in `ux0:data/nfs4hs/` and verify
the VPK outside the application directory before a clean reinstall. Removing
the bubble also deletes its system-managed save data. The port stores its
memory cards separately. An executable-only update does not refresh LiveArea.

## LAN game

Use a direct GXM build and the same LAN 5 update on all two to four devices.
Connect to the same local IPv4 network with broadcast and UDP ports 7614–7617
available. From the top row of **Game Setup**, press Up to open **LAN Game**.
Choose **Host LAN** on one device and **Join LAN** on the others. Check the
player count before selecting the event. The host chooses the race and track.
Guests use **Select Car** and each driver confirms their own vehicle.
During the loading handshake, hold Select and press Down to cancel.

The host controls traffic and Hot Pursuit patrols, including collision
corrections, targets, roadblocks, spike strips, tickets and arrests.
The direct build checks the translated LAN calls before compilation.
To repeat that check, run `python vita/check_lan_hooks.py build/vita/generated`
with the generated folder from the build you are testing.

## Driving controls and start camera

Open **Game Options → Driving**. Use Up and Down to select a setting,
Left, Right or Cross to change it, and Triangle to go back. The game saves
both choices independently in `ux0:data/nfs4hs/graphics.cfg`.

- **Gamepad** defaults to **Classic**. Choose **Modern** for the race controls
  below. The rear touch pad stays unused.
- **Start View** defaults to **Original**. Choose **Chase** to start behind
  the car after the introduction. You can still change views during the race.

| Modern controls | Action |
| --- | --- |
| R / L | Accelerate / brake (hold after stopping to reverse in automatic) |
| Cross / Circle | Handbrake / look behind |
| Square / Triangle | Hold for police menu / change camera |
| D-pad Up / Down | Shift up / down |
| Square + Circle | Horn |

In a police car, hold **Square** and press **D-pad Down** for backup,
**Cross** for a roadblock or **Triangle** for a spike belt.

## Display

In **Game Options → Display**, choose a row with Up or Down. Press
Left, Right or Cross to change its value. Triangle goes back.
**Race Graphics → Race HUD** opens the eight original display controls. Triangle there
returns to the graphics settings.

| Setting | Default | Alternative |
| --- | --- | --- |
| UI Style | Modern HD | Classic, Classic Smooth, Modern, Modern Smooth |
| Menu Size | Original (4:3) | Stretch |
| HUD Position | Wide | Center |
| Smooth Movies | On | Off |
| Movie Size | Original (4:3) | Stretch |
| 3D Filter | Linear | Point |
| Race Graphics → Antialiasing | Off | SSAA 2X |
| Race Graphics → Draw Distance | 100% | 75%, 125%, 150%, 200%, 300%, 400%, Unlimited |
| Race Graphics → Fog Distance | 100% | 75%, 125%, 150%, 200%, Off |
| Race Graphics → Rival Models | Auto | Max |

**Classic** keeps the original interface and **Modern** adds Vita button
prompts to menu help, inline hints, police radio commands and replay controls.
**Classic Smooth** and **Modern Smooth** enable filtering for their respective
styles. Choose **Modern HD** for sharper text, menu arrows, confirmation
dialogs, gauges, track maps, radar and replay controls.

In all three modern styles, **Game Options → Controller** shows a static
Vita diagram and the bindings for the selected preset. Use Left or Right
to cycle through **A**, **B**, **C** and **M**. Choosing **M** enables
**Driving → Gamepad → Modern**. Choosing **A**, **B** or **C** returns to
classic driving. Changing **UI Style** preserves the driving layout and
starting camera.

New installations start in **Modern HD**. When upgrading, **UI Style**
replaces **Smooth UI**. The game reads your existing `graphics.cfg` and
selects **Classic** for `smooth_ui=0` or **Classic Smooth** for `smooth_ui=1`.
Once you choose a style, the saved `ui_style` takes precedence.

The preferences are stored separately from the memory cards in
`ux0:data/nfs4hs/graphics.cfg`. Movie size and menu size are independent.
SSAA 2X renders the race at 1920 × 544 and downsamples it to 960 × 544.
If allocation fails, the game logs the fallback to native resolution.
At 100%, Draw Distance matches the game's original full-detail road range.
Every percentage applies to detailed roads, markings, trees and
static roadside props. Unlimited removes their distance cutoff. The renderer
follows the road through bends and keeps crossings explicitly visible from
the current section. Trees and signs can remain visible around bends even
where the pavement is hidden. Cars, animations and effects remain capped at 200%.
Set Fog Distance to 200% or Off to see farther in daylight.
Max loads player models for racers and patrol cars at race start, with
shared interior textures. Higher settings can lower the
frame rate. The 3D filter also controls the
rotating car, even when it shares a texture page with the menu.
The first line of `startup.log` identifies this build as `Vita graphics rev 9`.
The registration version stays at 00.02 for executable-only bridge updates.

## Annotated screenshots

In a direct GXM build, hold both top corners of the front touchscreen for a
second. A green debug badge appears at the top right. Press R + D-pad Down
to capture a clean frame. Enter the description and collapse the keyboard
or press Enter. The draft stays on the review screen. Press Cross to save,
Triangle to edit the description, Square to edit reproduction steps, or
Circle twice to discard. You can also tap the corresponding buttons. A green confirmation shows the capture time. R + D-pad Right
opens or closes the saved list. Use Up/Down to select an entry and Cross to
toggle its screenshot. Repeat the corner gesture to turn reporting off.
Reports stay on the device under `ux0:data/nfs4hs/reports/`.
Use `tools/Get-VitaReports.cmd` on the paired PC, or run
`vita/media/fetch_reports.py --host <Vita IP>` using the project Python.
See [capturing and sharing a graphics report](REPORTS.md) for the full workflow.

## Independent simulation and GXM submission

Use `--independent-sim` for the independent input loop. This option excludes
`--scene-jobs` and `--vehicle-jobs`. Keep a separate build directory for each
configuration. The packager reads the selection from `arm-options.txt`.

```powershell
$python = "build/.tools/python/python.exe"
$dir = "build/vita/independent"
& $python vita/build.py --lto --independent-sim --output $dir
& $python vita/devbuild.py --output $dir --package "$dir/independent.vpk"
```

The game thread owns input, timers, game RAM, simulation and display swaps.
The input loop drains pending steps on the original interrupt clock, including
replay and catch-up steps. It can advance while the render worker consumes the
previous camera. Only one frame can be in flight. The producer can fill the next
HUD command buffer before it waits for camera storage. Camera reuse, VRAM writes,
presentation and race exit wait for retirement. On worker creation failure the
owner consumes the same commands synchronously. The reference host consumes the
sealed view on the GLES thread after the game has had a chance to change RAM.

`vehicle_state.hpp` holds the live fleet in native fixed-point structs. The
position integrator and local velocity projections operate on these values.
Collision response, AI, resets and sound still use the game layout, so the
native routines reconcile state at call boundaries and retain the translated
path for unsupported inputs. This flag also caches the shared sound archive
when present (at most 256 raw sectors) during loading. The CD callbacks and
sound data are unchanged. During a race an ordinary CD data callback can
wait for an in-progress read on the I/O worker. Each poll rechecks readiness
without advancing the FIFO or the sector deadline. At eight sector periods
of debt, normal synchronous fallback applies. XA and synchronous bank loads
use their existing timing. Coplanar halo vertices share the depth calculation
with separate saturation, projection and precision history for every vertex.

For a paired Vita, set `$ip` to its address. The benchmark installs the VPK
and runs two laps with traffic through 60 results frames on each course.
Use an empty output location for each new run. For existing captures use
`--recheck` on the benchmark command without the IP address.

```powershell
$slots = 0,7,6,2,3,4,5,8,9,10
& $python tools/bench_vita_trials.py $ip --package "$dir/independent.vpk" --output "$dir/hardware" --tracks @slots
& $python tools/analyse_vita_pipeline.py "$dir/independent.vpk" "$dir/hardware/independent" --tracks @slots --require-60
```

The second command writes `pipeline.json`, `pipeline.csv` and a per-event
`display-events.csv` before failing on a missed or repeated refresh or a
cadence outside the target window. The start covers scenes 2 through 470.
Driving ends at the finish line. The remaining intervals are split at the
first results scene.
Use display callback intervals for delivered frames. The CPU columns in the
frame trace measure main-thread run clocks. The separate renderer column
averages worker run clocks through the last sample. A concurrent tick began
with an outstanding render job. This includes queued work. The HUD overlap
counter records starts of the next scene while the previous job was pending.
Do not sum overlapping durations or infer per-core use from those counts.

## Race work on PS Vita

Build with `--scene-jobs` to prepare the world in parallel. This publishes
a read-only camera, chunk list and object poses.
The list worker can prepare opaque and blended world commands during car
capture. The owner waits before swapping camera storage and resolves texture
scroll, fog grades, GXM buffers and draw submission. The first view of a new
size can build its commands synchronously. Cars and the HUD still depend on
live game data.

The experimental `--vehicle-jobs` option includes `--scene-jobs` and adds
isolated vehicle physics and AI. Both experiments are off by default.
Hardware tests on Snowy Ridge showed additional missed refreshes.
Use a separate output directory so the production package remains available.
Set `$compiler` to the Windows LLVM-MinGW clang++ executable and `$disc` to
the US disc image for the host checks.

```powershell
$python = "build/.tools/python/python.exe"
$scene = "build/vita/scene-jobs"
& $python vita/build.py --lto --scene-jobs --output $scene
& $python vita/devbuild.py --output $scene --package "$scene/scene-jobs.vpk"
$jobs = "build/vita/vehicle-jobs"
& $python vita/build.py --lto --vehicle-jobs --output $jobs
& $python vita/devbuild.py --output $jobs --package "$jobs/vehicle-jobs.vpk"
& $python vita/devbuild.py --output $jobs --host $compiler
& $python tools/check_vita_vehicle_kernel.py $jobs --compiler $compiler
& $python tools/check_vita_simulation.py $jobs $disc --compiler $compiler --tracks 0 2 7 --frame 5400 --verify-visibility --finish
& $python tools/check_vita_simulation.py $jobs $disc --compiler $compiler --tracks 0 2 7 --frame 5400 --opponents
```

The scheduler lends read-only game memory to two independent groups. Each
keeps private scalar registers, dirty words, input masks and interrupt costs.
The second group can commit after checking every dependency against the
first group. Unsupported calls and pending interrupts resume ordinary game
dispatch. The test driver runs on the owner before the tire force calculation.
The arithmetic and control flow come from the patched game functions.

In the audit build each accepted group is replayed against the original
calls. The audit compares RAM, scratch memory, projection tags, registers
and the interrupt countdown. With `--finish`, the screenshot at `--frame`
is an intermediate checkpoint. The audit continues through two laps and
60 results frames in a separate output directory.
The regular endurance fixture drives with
traffic. The host-only `--opponents` option in both simulation and replay
checks uses three AI racers. It does not change normal race setup or save
data. Use the hardware display traces to assess performance.

## Device

The registered development title can be updated over the paired bridge. The VPK
contains its executable with the graphics backend linked in.

The default build enables projected precision and direct GXM commands.
The game translates the shared native drawing sites in the menu, 3D previews,
HUD, map, radar, tachometer, sky, weather and car material passes.
Each view keeps vertices, materials and depth keys in native memory. The
renderer sorts and submits them around the indexed track pass. The game
still uses its texture pages, palettes, fixed-point math and movie decoder.

The direct build ignores the old `native-race-scene` switch. It reports a
failed startup probe, unsupported target or missing track in the journal
and stops before trying the legacy path. To build the old renderer separately
for comparison, use `--no-direct-gxm` with a different output directory.

The resident scene uses the game's visibility and object animation calls.
It snapshots the pose of each active sign and each part of a destructible
object before the game's temporary stack is reused. Terrain and object indices
stay on the GPU. A separate stream supplies per-view lighting, fog and
headlight colours. Moving texture windows select precomputed UV ranges.
Cars reuse indexed part meshes, including parts with overlays and reflection
maps. The game supplies the active variant, plate offsets, tint and pose.
The renderer streams changing colours and reflection UVs separately. It
retains the original reset function and random sequence for weather particles.
The snow projection uses a common divisor for all four corners while the
weather transform is active.
The depth and stencil buffers protect car surfaces from tyre marks and shadows.
Leaving a race retires its assets so a restart with other weather reloads them.

In the front end, hold both shoulder buttons and press Select to toggle access to
all cars and tracks. This preference persists across launches in the title's
data directory. Normal progression is the default on a fresh installation.
From the project root, update and launch the registered title with
`python vita/media/deploy.py <vita-ip> --launch`. Add `--test-drive` for a
one-shot hardware driving test. The updater checks the installed title and
the package, verifies each file on the Vita and submits the launch request.
Supply the 2352-byte-sector US BIN to
`ux0:data/nfs4hs/disc.bin`. The loader can also read consecutive
`disc.bin.000`, `disc.bin.001`, … files made by `vita/disc_parts.py`.
A first-part-only transfer suffices for the initial loader check.
Movies, menus and races need later sectors.

Use the paired `pc/vita_bridge.py` from the bridge checkout for device status,
installation verification, title launch and retrieving
`ux0:data/nfs4hs/startup.log`. The development build writes the two memory
cards to `ux0:data/nfs4hs/carda.sav` and `cardb.sav`.

## Card menu regression test

The one-shot flag `--test-drive --track 3 --save-test --launch` on
`vita/media/deploy.py` uses only `test-carda.sav` and `test-cardb.sav`
in the game's data directory. It can overwrite the test slot. Run it twice
to cover creation and replacement. The script navigates Game Options,
Memory Card, Save with the pad and confirms replacement when requested.
Check `startup.log` for `Save test result 1 payload 5376 readback 1` and
zero arena writes, order writes, packets and OT. The readback compares the
entire re-opened card with the committed image. The three captures are
`test-card-menu.ppm`, `test-save-prompt.ppm` and `test-save-result.ppm`.
On an empty card the second capture can show a status message instead.

For the host, run `python tools/check_vita_cards.py <nfs4-host.exe> <image.bin>`
with the ANGLE DLLs on PATH. This test also blocks the temporary file on the
last attempt and verifies rollback in a disposable working directory.

## Verification

The development entry point exercises the original race fixed-point arithmetic
and fractional GTE projection before booting from the image. A host trace runs
the same generated game code and platform services with a Windows C++ compiler.
With the ANGLE `libEGL.dll` and `libGLESv2.dll` on PATH, set
`NFS4_TRACE_GLES=1` to exercise the Windows GLES reference renderer. The handheld uses GXM. Set `NFS4_TRACE_AUDIO` to
a file path for the signed 16-bit stereo mix.
Run `vita/devbuild.py --host <path-to-clang++.exe>` after the native build, then
run `build/vita/host/nfs4-host.exe <path-to-bin>` from the project root.
`NFS4_BOOT_TRACE_SECONDS` bounds the run, `NFS4_TRACE_START=1` pulses the
controller Start button, and `NFS4_TRACE_FRAME` selects an optional PPM capture.
Set `NFS4_TRACE_SCENE` to a race scene number for one reproducible capture.

For a direct build with projected precision, add `--verify-simulation` to
the host build command. Run `host-simulation/nfs4-host.exe` with the same
disc and scene options. The audit replays each accepted ground quad, camera
slope, fixed division, sine/cosine, rotation copy, axis matrix, slice
visibility, circle clip and vehicle vector calculation against the translated
routine on the same input. The pose loop checks registers and skipped slots
up to the next visible part or interrupt boundary. Scheduler checks cover
the slot fetch and the advance after the callback. The callback executes
once and may update its own schedule. It checks CPU state, the interrupt
countdown, affected memory and precision tags. It also checks that rejected
calls left the input intact. An error stops the run. The first successful
comparison and each subsequent multiple of 1,000 are logged per routine.
These totals are lower bounds. Use the regular host for rendering checks.

On a development console the presence of `ux0:data/nfs4hs/test-drive.once`
enables the same Start and accelerator inputs for one launch. The title
consumes the marker, releases synthetic input when a physical button is
pressed or a physical stick is moved. It exercises steering and instant look-back, and captures two race frames under its data directory. The journal
counts unique rendered scenes per measurement interval.
Host saves are isolated under `build/vita/host/`.

The right stick uses the desktop angle immediately outside a radius of 21
input units and recentres on release. Add `--rivals 7 --look-test quick` to
an offline full race test to check the maximum grid and two rear-view taps.
Each AI driver uses the loaded player model. The journal records the moving
opponents and the projected shadow relative to the body.

For the portable camera test, add `--look-test` to
`--launch --test-drive --track 3 --native-scene --full-race --laps 1 --night 0 --weather 0`.
This writes `look_test=1` to the one-shot marker. During the drive, 820
scripted right-stick samples exercise the centre threshold, both directions
of rotation, shallow rear deflection and release. Run
`python tools/check_look_trace.py startup.log` to compare the final camera
and car poses. The synthetic samples do not measure physical stick drift.

Use `--look-test parked` to add a standing start (`look_test=3`). The car
stays still during two camera turns before the regular drive begins.
Run `python tools/check_look_trace.py --parked startup.log` to check the
camera, projected car position and shadow. Both variants also simulate
uneven polling after the moving turns. The parked test also records 3,600
driving frames with a neutral right stick. All inputs are local to the test.

To inspect motion on the device, add `--motion-capture` to a deployment with
`--launch --test-drive --track 6 --native-scene`. Choose a track explicitly.
The development build writes four menu images and six driving images as
`ux0:data/nfs4hs/motion-00.ppm` through `motion-09.ppm` (960 x 544). Read
the `Visual frame` entries in `startup.log` to identify the actual scene
numbers. Each `Race capture` entry confirms a completed file, numbered
from one. Up to two writes can overlap, so adjacent file numbers do not
guarantee consecutive frames. Save the files before the next capture run.
For timing, repeat the run without `--motion-capture` and measure after
the two regular test-drive captures. Combining both flags with
`--full-race` instead captures five pairs during automatic driving. A second
nearby vehicle material table triggers a pair, with a timed fallback on
empty roads. Check the images to identify traffic. This diagnostic replaces
the results image. Run the endurance suite separately without motion capture.

For the Landstrasse graphics reports, use the following one-shot run on a
paired development Vita. This replaces the ten motion captures, so copy any
previous set to the PC first.

```powershell
python vita/media/deploy.py <vita-ip> --launch --test-drive --track 6 --weather 0 --night 0 --full-race --laps 1 --native-scene --motion-capture --defect-capture --impact-car 11
```

The test records the rear view, wheel arches, traffic and hood in motion.
The final pair follows a deliberate steering input toward the roadside.
`--impact-car` uses a stock menu index (0 for the SLK and 11 for the Diablo
in the tested catalog). The game restores the previous selection as soon as
it has built the player record. Adding `--traffic-capture` steers toward
traffic instead and waits for a nonzero material selection on a traffic
panel. Read `Contact effect nearby` or `Traffic panel nearby` in the log.
A value of zero on both frames can mean the timer reached scene 6000.
Confirm the contact visually. These readbacks do not measure frame pacing.

Use `--track 3 --native-scene --full-race --motion-capture --defect-capture
--impact-car 8 --arch-capture --contact-capture --curb-capture` with
`--test-drive --launch` to inspect the first town on Route Adonf. The car
crosses the kerb under braking. Compare the rear lights and body between
pairs of displayed scenes. In `Tyre` log entries, `hits` is the bitmask of
individual road samples in use, in FL, FR, RL, RR order. The remaining
wheels fall back to the central plane. The logged residual can be negative
at the suspension limit. Body orientation is never corrected by this pass.

To check the in-race audio menu, run `deploy.py` with
`--test-drive --launch --track 8 --native-scene --full-race --motion-capture
--defect-capture --impact-car 0 --arch-capture --contact-capture --audio-settings-test`.
The test presses Start, enters Options and Audio Settings, moves the Music
slider left and right, visits the other four sliders and resumes with Start.
Check `motion-00.ppm` for the selected Music row. In `startup.log`, look for
`Audio test` entries for items 1 through 6, a change in the Music value,
and `Pause resumed at scene` followed by advancing race frames. All five
native draw audit counters should stay at zero. On the host, use
`NFS4_TRACE_AUDIO_SETTINGS_TEST=1` with the contact capture flags.

For the other pause commands, replace `--audio-settings-test` with one
sequence below. Start is pressed automatically at scene 620. Each character
lasts 24 display fields, with a press for six fields. Use `UDLR` for the
D-pad, `X` for Cross, `T` for Triangle, `S` for Start and `-` to wait.
`P` requests the first screenshot. Lowercase `l` and `r` hold the D-pad for
the entire slot. Consecutive identical lowercase keys extend the hold.
Input stops when the game accepts an
action. These pause runs use the test memory cards from initial load.

| Scenario | Options | Evidence in startup.log |
| --- | --- | --- |
| Controller Settings, back twice and Continue | `--pause-sequence DDX-DX-RLDLPRDLR-T-T-X` | Labels 21, 27 and 28 change values, result 1, scene 900 |
| Decline both confirmations with No, then restart | `--pause-sequence DX--X--UX--X--DX-UPX` | Result 2, simulation restarted, scene 900 |
| Cancel both confirmations with Triangle, then quit | `--pause-sequence DX--T--UX--T--UX-UPX --return-menu` | Result 4, 60 results frames and 120 menu frames |
| Forfeit Race in mode 6 | `--pause-forfeit --pause-sequence UX--T--UX--X--UX-UPX --return-menu` | Result 5, 60 results frames and 120 menu frames |

The exit runs capture `test-pause-results.ppm` and `test-menu.ppm`. On
the host, set `NFS4_TRACE_PAUSE_SEQUENCE` to the same keys, with
`NFS4_TRACE_RETURN_MENU=1` for exit runs and `NFS4_TRACE_PAUSE_FORFEIT=1`
for mode 6. Check that the game accepted the intended command and kept
advancing, since a successful launch alone cannot establish either.

#### Pause slider repeat

Tapping the D-pad changes one of the 15 visible cells. After 20 display
fields, holding a direction steps once every 8 fields. The pause loop may
poll multiple times in one field. The menu still handles clamping, sound
and per-player selection. Choice rows retain the original edge detection.

With the same capture options, check the `Pause test menu` log entries
using these `--pause-sequence` values.

* `DDX-X-RLDLPRDLRDLRDLRDLR-T-T-X` checks all five audio sliders (labels
  12 through 16). From the default 85, one left tap sets 77, then right
  restores 85.
* `DDX-DX-RLDLP-R-ll-rr-DLR-ll-rr-T-T-X` checks Effects and Impact
  (labels 27 and 28). The 48-field holds move five cells in each direction.
* `DDX-X-DLR-ll-rr-lllll-rrrrrr-ll-T-T-X` covers both end stops on Music.
  The displayed position is `floor(value * 15 / 127)`.

Build `tools/test_vita_pause_slider.cpp` with a C++17 compiler and assertions
enabled to exercise poll timing, direction changes, wraparound and the full
range of saved slider values without a device.

### Windows native race renderer

Build the C++ host from the patched C# files in `generated/`. A separate output
directory lets the host translate these files without VitaSDK or an ARM build.
The compiler is llvm-mingw `clang++.exe`. The build uses the EGL and GLES2 headers
from `NFS4_PVR_ROOT/PVR_PSP2/include` and the host loads the x64 ANGLE libraries at
runtime. Put the compiler's `bin` directory and the ANGLE DLL directory on PATH.

```powershell
& build/.tools/python/python.exe vita/devbuild.py --output build/pc-renderer --host <path-to-clang++.exe>
$env:NFS4_TRACE_NATIVE_SCENE = '1'
$env:NFS4_TRACE_START = '1'
$env:NFS4_TRACE_TRACK = '6'
$env:NFS4_BOOT_TRACE_SECONDS = '120'
$env:NFS4_TRACE_SCENE = '240'
$env:NFS4_TRACE_FRAME = 'build/pc-renderer/landstrasse.ppm'
& build/pc-renderer/host/nfs4-host.exe (Get-ChildItem disc -Filter '*.bin' | Select-Object -First 1).FullName
```

The host renders offscreen at 960 × 544. It uses the same track and car meshes
and material selection as GXM, with persistent GLES vertex and index buffers.
The default host exercises the direct command builders through GLES.
The final GXM shaders and presentation still need a physical Vita.
Set `NFS4_TRACE_MENU_FRAME=1` to select frames from the menu instead of
the race. `NFS4_TRACE_HOLD_PREVIEW=1` pauses the automatic Start button
presses when the rotating car is displayed.

Set `NFS4_TRACE_WEATHER` and `NFS4_TRACE_NIGHT` to `0` or `1` to select
conditions before the game loads the track and effect textures.
`NFS4_TRACE_SCENE=498,499,500,501` writes one PPM per scene using
`NFS4_TRACE_FRAME` as the filename prefix. Set
`NFS4_TRACE_STOP_AFTER_CAPTURE=1` to exit successfully after the last file.
For one-shot tests on the device, pass
`--test-drive --track 2 --native-scene --weather 1 --night 1` to the updater.
The same weather options are
available in `vita/media/bench_race.py`.

After building the Windows host, these tests run locally. Keep the compiler
and ANGLE directories on PATH for the contact test. The test driver supplies
steering and pedal inputs and checks the changing transforms passed to the
renderer after the game reports a contact.

```powershell
clang++ -std=c++17 -O2 -Ivita tools/check_vita_graphics.cpp vita/memory.cpp -o build/vita/check-vita.exe
& build/vita/check-vita.exe
clang++ -std=c++17 -O2 -fno-access-control -DNFS4_DIRECT_DRAWS -Ivita tools/check_car_materials.cpp vita/scene_geometry.cpp vita/scene_meshes.cpp vita/memory.cpp -o build/vita/check-cars.exe
& build/vita/check-cars.exe
& build/.tools/python/python.exe tools/check_vita_direct.py build/vita (Get-ChildItem disc -Filter '*.bin' | Select-Object -First 1).FullName
& build/.tools/python/python.exe tools/check_vita_contacts.py build/vita (Get-Command clang++).Source (Get-ChildItem disc -Filter '*.bin' | Select-Object -First 1).FullName --tracks 2 3 5 7
```

The hardware acceptance target is a race drawn at 960 × 544 with 60 distinct
scene updates per second. A display refresh count, a scaled boot image, a host
trace or an empty symbol report cannot establish that result.

Run the moving race suite through the paired bridge from the project root.

```powershell
& build/.tools/python/python.exe vita/media/bench_race.py <vita-ip> --package build/vita/NFS4-High-Stakes.vpk --tracks 2 --weather 1 --night 0 --windows 2 --output build/vita/race-check --require-direct
```

The suite pins the package for the whole run, checks the loaded track asset and car
positions, then records two consecutive sets of 300 distinct scene intervals after
the acceleration and camera checks. The 60 FPS check requires 59.5–60.5 FPS in
every interval set, with one new scene per measured display refresh.
The device also records the wall time spent building world and car geometry and
processing the command list. Nested work is counted once per interval set.

`--require-direct` checks the device journal for menu, preview, HUD, map,
tachometer and effect draws. It requires zero for `packets`, `OT`, `clears`,
`arenaWrites`, `orderWrites` and `offscreen`. The first three count attempts
to submit a legacy primitive, traverse an ordering table or clear one.
The memory checks cover writes to registered frame and view regions.
`offscreen` counts unsupported draw targets. A nonzero counter stops the
direct build and records the failing operation and return address.
Add `--require-60` to enforce the performance target separately.

For the benchmark car with both environment maps, check that each measured
window includes a moving car, submitted part transforms and reflection layers.
The offline check writes the measured timing even when the cadence test fails.

```powershell
& build/.tools/python/python.exe vita/media/check_race_pacing.py build/vita/race-check/track-02.log --windows 2 --output build/vita/race-check/pacing.json --require-60
```

The test waits for the opening camera to release player zero before requesting
the exterior view. Timing starts at scene 470. To test beyond the start, pass
the same larger `--windows` value to both tools. Each window has 300 intervals.
The strict check requires 59.5–60.5 FPS and zero skipped or repeated display
refreshes in every window. The `other` time includes waiting for presentation.

Leave the controls untouched until the windows finish. Manual input cancels
automated driving. A view with no visible player car cannot verify this
workload. Compare the same track, camera, weather, time of day, resolution
and clock settings across builds.

### Two-lap runs on the console

Use a fresh output directory on a paired development kit with the game
data already present. Keep the console powered during a complete suite.

```powershell
& build/.tools/python/python.exe vita/media/bench_full_races.py <vita-ip> --package build/vita/NFS4-High-Stakes.vpk --output build/vita/full-races --tracks 2 6 0 3 4 5 7 8 9 10 --profile-frames --require-60
```

Each launch consumes a one-shot test flag. The driver steers, accelerates,
brakes and uses reverse to get unstuck. Physical input cancels the test.
Normal launches leave the race configuration and controls to the player.
Add `--return-menu` to `bench_full_races.py` to check all ten loading
updates, confirm results and wait for 120 subsequent frontend frames.
The test saves three display readbacks under `ux0:data/nfs4hs/` as
`test-loading-start.ppm`, `test-loading-end.ppm` and `test-menu.ppm`.
These snapshots are synchronous. Exclude transition times from benchmarks.
The standalone `deploy.py --test-drive --track 6 --full-race --return-menu`
also accepts `--laps 1` to reproduce a single lap. The suite still uses two.
For the host set `NFS4_TRACE_RETURN_MENU=1` alongside the full race flags.

The suite runs a forward single race per slot, with rain on Dolphin Cove,
Kindiak Park and Celtic Ruins, snow at night on Snowy Ridge, dry night
conditions on Route Adonf and Durham Road, and dry daylight elsewhere.

For each race the script checks the installed executable, track variant,
progress through all four quarters of each lap, finish state, 60 rendered
statistics frames and direct renderer counters. It saves the journal,
timings and a 320 × 181 thumbnail read from the 960 × 544 surface after
measurement. The whole-race timer includes the opening and the final
partial timing window. The separate 300-interval windows start at scene
470. With `--require-60` the script checks cadence after running all races.
Any missing scene, skipped refresh or repeated refresh fails the target.

To recheck a saved suite without connecting to the console, omit the host
and add `--recheck`. Use the same VPK, track list and output directory.
This verifies the hashes, parses the original logs again, checks each
result thumbnail and compares the data with the saved reports before
writing `verified.json`. It also works on a subset of completed tracks.
In `windows.csv` each row links to a journal line. The scene, lap and
track slice identify the last driving sample logged during that window.
Those fields stay empty when the journal has no such sample. The main
thread time overlaps the wall-time breakdown in the next four columns.

### Audio output timing on PS Vita

The mixer resamples 294 stereo frames at 44.1 kHz into each 320-frame
output block at 48 kHz. The final stereo sample carries into the next
period. Two aligned buffers alternate so the mixer does not rewrite the
previous block while preparing its successor. The mixer can run on any
user core. For normal play it requests one priority step above the game
workers. An unavailable priority change leaves output enabled.

To compare scheduling on the console, use a one-shot run with the same
buffering and rate in both conditions.

```powershell
& build/.tools/python/python.exe vita/media/deploy.py <vita-ip> --package <package.vpk> --test-drive --native-scene --full-race --laps 2 --track 6 --weather 0 --night 0 --return-menu --audio-compare --launch
```

The special marker requests normal, raised, normal and raised priority
in four successive 30-second periods. It keeps the raised priority from
then on. Do not use synchronous motion readbacks in this run. Save
`ux0:data/nfs4hs/startup.log` before launching the game again.

```powershell
& build/.tools/python/python.exe tools/check_vita_audio_timing.py <startup.log> --compare --output <timing.json>
```

Each complete window spans 750 output intervals. Times are in microseconds.
`maxGap` measures the interval between submissions, `maxMix` measures the
wall time spent producing a block, `late` counts intervals over 10 ms,
and `overruns` counts production times above 6667 µs. `empty` counts
zero remaining samples at the port immediately before a submission.
`errors` counts failed port queries. The timing summary checks sequence,
priority, output calls and query errors. These indicators alone cannot
establish that a sound was missing or that the game selected the correct
sound. Compare long runs as well as individual windows. Menu loads and
contact events can differ between intervals.

The game also logs one `Audio mix` record alongside each complete timing
window. The counts cover all sources. `silent` counts all-zero blocks and
`repeated` counts exact consecutive matches of nonzero output before the
port. The voice counters count individual SPU key requests, including
restarts and stops while a start is still pending. A simultaneous request
can be intentional. Register counters are sampled when the game receives
a window and may cross the boundary by one poll.

In debug mode use R + Down as soon as a sound problem occurs. The report
saves the last four completed windows and the most recent partial window
(updated every 100 ms during normal play) in `audio_windows`. These are
numeric diagnostics, with no audio recording. The local gallery displays
a summary when these fields exist. Older reports remain readable.

### Per-frame timing on PS Vita

The portable renderer resamples camera and vehicle poses at the display
cadence while simulation continues at 64 Hz. In automated races,
`Motion eye` and `Motion car` compare the distance travelled during an
isolated two-tick frame to the two adjacent one-tick frames. Check the
saved journal with `python tools/check_motion_trace.py startup.log`.
The raw and displayed ratios are stored in thousandths. The jump counters
use a threshold of 1.7 times the adjacent mean. Use the flip trace below
to check for missed refreshes separately.

For a daylight track 3 test with `look_test=3`, run
`python tools/check_look_trace.py --parked startup.log`. Leave the right
stick centred after the automatic turns to include the hands-off segment.
The test measures the height of the projected body and the vertical
distance between its pivot and the shadow. A common height correction
uses the four suspension contacts and leaves their relative slopes intact.
`Offscreen batches skipped` counts fully clipped groups per 600 views.

In a full direct GXM driving test, the game stores timestamps in process
memory and writes `frame-times.bin` after the last measured results frame.
Manual launches do not start the observer or replace the SDL display callback.
Use `--profile-frames` to reject a run with missing trace records. The runner
verifies the installed EBOOT, the remote trace SHA-256 and the original
submission totals for the same scene range. Offline verification uses the
same checks against the saved files.

```powershell
& build/.tools/python/python.exe vita/media/bench_full_races.py --recheck --profile-frames --package build/vita/NFS4-High-Stakes.vpk --output build/vita/full-races --require-60
& build/.tools/python/python.exe tools/analyse_vita_frames.py build/vita/NFS4-High-Stakes.vpk build/vita/full-races
```

Each race has `frames.csv` with one row per interval and `frames.json` with
percentiles. The first raw frame establishes the starting point. Timing
columns are microseconds. `cpu` is main-thread runtime. The wall times for
`world`, `cars` and `commands` overlap CPU time. Records from 96 bytes onward
include elapsed times for `scheduler` (Sim_ProcessSimSchedules),
`physics` (Physics_SimCar), `camera` (Camera_GetViewInfo) and `skidmarks`
(Draw_kCtrlSkidmark). The integer `steps` counts scheduler calls in the
interval. These wall times include callees and interruptions. Physics may
run inside the scheduler, so adding these columns double counts work.
The 108-byte layout records pose construction wall time (`pose`), the
change of the thread run clock over scheduler calls (`scheduler_cpu`) and
the number of skidmark segments processed by the native projector before
clipping (`skid_quads`). The clock can remain unchanged between the two
samples, even for a non-empty call. Treat `scheduler_cpu` as a raw counter
delta for diagnostics only. It cannot establish per-call CPU cost or wait
time. Use `scheduler` for elapsed time and `flip_ticks` for display cadence.
The decoder accepts the earlier
76-byte and 96-byte layouts and omits unavailable columns.

In `display-profile.json`, `slowest_300_drive` is the slowest sliding window
of 300 display intervals within each driving period. `simulation_drive`
groups the same driving intervals by scheduler count, main-thread CPU
budget and number of display ticks. The groups describe correlations.
For example, a late frame can itself cause more work on the next tick.

With the direct renderer, full race tests also record nested main-thread
timers for interrupt processing, disc callbacks, synchronous disc reads,
game callbacks, scene preparation, idle waits and the terrain lighting
join. The join measures only the time the main thread waits for unfinished
lighting. The worker can start when the world is collected, before car
processing. It reads resident vertices and a snapshot of the palette, fog
and camera depth coefficients. At night the snapshot also holds the active
headlight and police lamp tables, weather remap, lamp poses and object
transforms. The game thread validates these inputs, the lens, vertex ranges
and light overrides before using the colours. Changed inputs force fresh
shading. Oversized or unmappable lamp tables use the usual later pass
while game memory is read-only. Only the game thread copies colours into
the graphics pool, in the original draw order. Every 600 early views the
journal records the reused and requested vertex counts.

The list worker projects tyre endpoints from a copy of the coordinates and
transform. Two slots let it prepare the adjacent strip while the game draws
the current one. The game still performs the slice and distance tests and
checks the actual pose, endpoints and links before using a prediction.
Each batch shares projected endpoints between linked segments. If a
prediction is late or stale, the game thread projects the missing pairs
from live memory into private storage. The last segment runs the normal
loop to preserve the final geometry registers and interrupt timing.
The journal counts matching predictions and prepared vertices separately
in blocks of 2,048 strips. Prepared vertices include locally computed
pairs. To test worker timing, run `tools/check_vita_skid_runs.py` first
with normal scheduling, then with `--ready` and `--no-preview` separately.

The same worker prepares car visibility while the direct renderer builds
the world. The main thread verifies the view and all memory words read by
the worker before committing the result. It runs the original calculation
if the inputs changed or the worker is busy. `Car list visibility` reports
accepted entries and total lookups over 120 views.

The decoder puts the measurements in
`frames.json` under `latency_windows`. The first complete sample covers
scenes 771–1070. The preceding sample includes startup, and any sample that
extends past the finish is excluded. The `timers` summary in
`display-profile.json` reports the number of measured intervals, maximum
call time and number of calls over 8 ms. Its means divide total elapsed
time by the number of intervals, including intervals with zero calls.
A single slow disc read can contribute to several enclosing timers.

The optional `audio` timer measures waits for a contended sound lock on the
game thread. Mixing runs independently. The timer excludes uncontended
acquisitions and mixer execution time outside those waits. The mixer
releases the SPU lock every 21 source frames so register changes can be
observed between slices. It still mixes all 294 stereo source frames at
44.1 kHz and resamples the whole block to 320 frames at 48 kHz. During
race interrupt dispatch the first game SPU access takes the mutex, then
the remaining register accesses and DMA use it in order. The game drops
it at dispatch exit or before re-entering interrupt processing. The mixer
never accesses the game thread's dispatch scope. Use
`python tools/check_vita_sound.py <clang++>` to compare the mixer output,
SPU state, DMA wrap and XA interpolation with their reference paths.

Race audio reads use a background sector cache when available.
`Race disc` logs cumulative requests, cached sectors and synchronous fallback
sectors. The decoder subtracts consecutive readings for each complete
sample. During `AudioTrk_PreLoad`, the game can request effect bank data
at one sector per poll. Regular stream pacing resumes before the music
buffer check. The `Race audio preload` duration measures the bank refill
alone. `fills` counts sectors fetched through the disc reader on a miss in
the 96-sector sound bank cache. Opening a new image invalidates the cache.
On a reset after the first scene, `Shared audio preload` measures the earlier
wait for common effects. Only sectors in `ZZZZWZZZ.VIV` are eligible for early
delivery during this phase. The disc directory supplies the sector range.
`Music buffer wait` measures the subsequent wait for the streaming buffer.
For the full transition to results use the display interval at
`results_scene`, including all callbacks and waits.

For race simulation, the port prepares the four contact points and working
track quad using 32-bit wrapping arithmetic. Car part selection uses the
current model codes, flags and jump tables to fill 57 visibility bytes.
Both paths validate spans, scalar tags and the remaining poll budget first.
The translated code handles a pending interrupt, a tagged input or an
unknown part selector. Non-expiring polls decrement the same counter inline.
The road search reads the strip prefix once per slice, tests the corners in
local coordinates and charges the original poll count for each candidate.
Both directions return to the translated loop for the last candidate.
Stack coordinates use halfword stores so an adjacent projected value
survives stack reuse. The camera can batch consecutive linear probes
within one quad as well as the two angular sweeps.

Lamp angles, steering and car poses share the integer angle table. The
fast path reads both interpolation entries and the octant jump target
from game memory. A pending interrupt within the division keeps the
original loop. The halo caller alone can discard the temporary precision
of the division remainder and comparison. It replaces both before use.
The halo rotation also evaluates three matrix columns together. Run
`tools/check_vita_flare_basis.py` on the independent host to replay
the original angle calculation and rotation blocks, then compare the
matrix data, registers, precision tags, poll phase and images.

After building the Windows direct host, run
`python tools/check_vita_simulation.py BUILD_DIR DISC_BIN --compiler CLANGXX`.
The test builds a separate executable under `simulation-audit`. It checks
the register file, changed memory, precision tags and interrupt phase on
identical inputs before continuing with the translated results. Counts in
`summary.json` are lower bounds from the periodic progress messages.
Add `--verify-visibility` to replay the worker's accepted car calculations
and check their registers, stack and visibility flags. The audit also
checks object clipping, matrix setup and camera wall searches. Use
`--finish` for a full race per selected track. The results in
`simulation-audit-full/summary.json` include separate counts for
`quadForward`, `quadReverse` and `cameraLinear`.

Run `python tools/check_vita_light_queue.py --compiler CLANGXX` to compare
the deferred untextured lights and rain lines with the regular mesh path.
It checks vertices, bounds, clipping, depth and blending on the host.
`tools/check_vita_effect_stream.py` compares the submitted geometry and
captures of two GLES hosts using identical synthetic clocks. Neither
host test measures physical display cadence or verifies every GXM pixel.

The Vita matrix path uses integer NEON multiplication. Each term keeps the
low 32 bits and shifts before summation. The startup comparison covers
48 matrix and 48 vector cases against the translated implementation.
The native draw list keeps vertex storage in submission order and sorts
only depth keys. For long lists the stable radix passes preserve command
order on depth ties. `tools/check_vita_graphics.cpp` checks this ordering,
indexed texture borders, lighting and projection division. The standalone
`tools/check_vita_disc_cache.cpp` exercises sector failures and eviction.

The two GXM passes report
time from the call to end the scene until an observer sees each vertex or
fragment notification. These values include scheduling and queue latency.
They overlap one another and are upper bounds on the time to observe
completion. The scene pass can include compatible effects and the HUD.
The screen pass composites the final 960 × 544 image.

`queue` runs from entry to the display queue call through the return from
SDL presentation. `pending` ends at the start of the display callback.
`wait_vblank` spans the callback including its sync wait. `flip_ticks`
counts panel refresh periods between completed callbacks. `present_ticks`
counts refresh periods between submissions. The strict test checks both.
These measurements observe the software display queue and VBlank counter.
They cannot detect a physical panel fault or measure exact GPU busy cycles.

The aggregate `display-profile.json` separates all measured intervals from
scenes 471 through the finish. It classifies missed refreshes by the first
late observation relative to the previous completed callback, using a
nominal 16,683 µs period. A late queue entry can reflect earlier waits.
The categories alone cannot determine the responsible hardware component.

To compare two runs, keep each VPK in its own build directory with
the race folders in `hardware/endurance`. For example, from the project root

```powershell
& build/.tools/python/python.exe tools/compare_vita_races.py build/vita/cpu-race build/vita/race-core --output build/vita/race-core/hardware/endurance/comparison.json
```

The comparison rechecks each VPK, log and results image and requires the same
asset, weather, lap count and hardware clocks. Whole-race FPS uses the sum
of all measured intervals divided by their total duration. The driving
sample includes complete windows from scene 470 up to the finish. It keeps
all manoeuvres by the driver, including attempts to reverse out of collisions.
Positions and traffic may differ between runs. Use the first 600 intervals,
the slowest windows and the main-thread times alongside whole-race FPS.

### Car materials

The native scene stores part vertices and indices in GPU buffers. Each
material variant uses the game's current overlay selection, plate offset
and winding. The vertex shader transforms those positions with the live
part matrix. A second stream supplies changing UVs and tint for the two
reflection maps. Both maps share the same positions, indices and depth test.
Layer offsets apply to details such as lamps and plates. Recessed parts
retain their physical depth where the tyres meet the road.

The startup log reports part counts and reflection layers every 120 scenes.
On Vita a background writer flushes the records in batches. If the worker
cannot start, logging falls back to synchronous writes.

## Performance builds

To run at the frequencies selected by the system, pass `--system-clocks` to
`vita/devbuild.py` when packaging either a test binary or a local VPK. This
omits all game clock requests, including at startup. It leaves external clock
profiles unchanged. Compare live CPU, GPU, bus and crossbar samples across
runs. A boot reading alone cannot detect a profile change during a race.

In `frames.csv`, `producer` measures microseconds between the previous
present return and the next enqueue. `flip_age` measures microseconds from
that frame's start to completion of its own display callback, including
queue time. Compare mean and tail values alongside missed refreshes. These
measurements exclude time between physical input and the start of the frame.

`vita/build.py --lto` enables link-time optimization of the translated overlays.
Use the same `--output` directory for the archive and VPK steps. The optional
`--profile-functions` flag samples the race while the one-shot controller test
is active. Builds without this flag measure frame pacing without the sampling thread or per-primitive phase markers. Sample IDs index the lines of `generated/profile-names.txt` starting at zero.

`--direct-gxm` also builds the game's perspective vertex program against the SDL2
GXM backend. Set `NFS4_SDL_SOURCE` to the source checkout used to build the linked
SDL2 library. At startup the game draws two overlapping quads into a separate GPU
target and reads three pixels. The test checks perspective interpolation, texture
coordinates, color modulation and depth occlusion. The result is in the device log.
A failed probe stops the direct build and records a diagnostic.
The resident buffer probe also reads back a patch with separate vertex colours
and, when stencil ownership is available, a closer decal drawn over it.
Look for `Resident scene buffers probe passed` in the device log.

`--projected-precision` tracks which registers and RAM words carry projected
geometry. The translator can elide precision hooks for proven scalar operations within a basic block. Operations on projected values still use the PC port's subpixel arithmetic.

The checked-in vertex program can be regenerated from `gxm/compile_mesh.cpp` with
the [open-shacccg compiler](https://github.com/frangarcj/open-shacccg/tree/26da8eb).
Compile that source with the compiler's `src` and `include` directories and its
`libopenshacccg_core` library. Run the resulting tool with a vertex output filename and an optional fragment output filename.
`gxm/mesh_program.inc` and `gxm/coverage_program.inc` hold the two programs.
The second program tests filtered alpha before writing depth and ownership for cutout textures. A startup draw checks both sides of a cutout before enabling depth writes for this material.

The direct GXM path prepares immutable batches of race vertices on a second thread.
Texture uploads, rendering and display submission stay on the SDL render thread.
The render thread drains pending vertices before changing targets or retiring an atlas.

## CPU utilisation and repeatable race checks

The full-race diagnostic samples system idle clocks on cores 0 to 2 and the
main thread's run clock every 15 frames. Each 300-frame block reports the
peak of those samples in permille and the count at or above 99 percent.
System load includes other processes. The game thread can migrate between
its allowed cores, so its peak does not identify a particular core. Core 3
is recorded separately in the longer system measurements.

Run these commands from the project root with the Python and compiler used
for the development host. Use a new directory for each run.

```sh
python tools/analyse_vita_cores.py <verified-endurance-directory>
python tools/replay_vita_stress.py <build> <disc> --compiler <clang++> --reference <previous-build> --reference-native <previous-vita-sources> --tracks 0 7 6 2 3 4 5 8 9 10 --finish --output <replay-directory>
python tools/check_vita_music_refill.py <build> <disc> --compiler <clang++> --output <music-directory>
```

The first command reads the verified frame CSV files and device logs.
It checks log hashes, window alignment and runtime totals before writing
`cores.csv`, `cores.json` and `core-stalls.json`. A missed refresh counts
toward `missed_after_cpu_over` if the current or preceding main thread
interval exceeded 16,683 microseconds. This is an association. Stage timers
can overlap and GPU notifications include time spent waiting.

The replay records controls from the start on a fixed-clock GLES host and
checks ten state words for each car at each input sample before applying
the recorded input on the candidate. With `--finish`, both runs must agree
on the finish and on 60 results frames. Set `--first`, `--last` and
`--step` to select frames for byte-level image comparisons. The refill
test simulates delayed buffer status only in a temporary host and checks
that results keep advancing through readiness and timeout. These tests do
not measure device scanout or check audible playback.

For a device comparison, add `--geometry-workers 1` or `--geometry-workers 2`
to `vita/media/bench_full_races.py` and use separate output directories.
Pass the same option to `--recheck` to verify the actual count in the startup
log. This only changes the one-shot driving test.
