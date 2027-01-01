# Need for Speed 4: High Stakes for Nintendo Switch

Experimental AArch64 homebrew build. The renderer targets 1280 × 720 with
vertical sync. The game runs on the shared C++ runtime with direct GLES
draws, libnx input and 48 kHz stereo audio. Use a complete race log to
check performance on a given console. Suspend and resume, LAN and save
persistence need separate testing.

## Display

Open **Game Options → Display**. Use Up and Down to select a row, Left
and Right to change it, A to advance and B to return. Each change takes
effect immediately and is saved to `sdmc:/switch/nfs4hs/graphics.cfg`
when the card is writable. **Race Graphics → Race HUD** opens the original eight in-race
display settings. Press B there to return to graphics.

| Setting | Choices | Default |
| --- | --- | --- |
| UI Style | Classic, Classic Smooth, Modern, Modern Smooth, Modern HD | Modern HD |
| Menu Size | Original aspect ratio or Stretch | Original |
| HUD Position | Wide or Center | Wide |
| Smooth Movies | On or Off | On |
| Movie Size | Original aspect ratio or Stretch | Original |
| 3D Filter | Linear or Point | Linear |
| Race Graphics → Antialiasing | Off, FXAA Fast, FXAA | Off |
| Race Graphics → Draw Distance | 75%, 100%, 125%, 150%, 200%, 300%, 400%, Unlimited | 100% |
| Race Graphics → Fog Distance | 75%, 100%, 125%, 150%, 200%, Off | 100% |
| Race Graphics → Rival Models | Auto or Max | Auto |
| Race Graphics → Upscaler | Off, Bilinear, Bicubic, FSR 1 | Off |
| Race Graphics → Scale Quality | Ultra, Quality, Balanced, Performance | Quality |

**Classic** keeps the original interface and **Modern** adds Nintendo button
prompts to menu help, inline hints, police radio commands and replay controls.
**Classic Smooth** and **Modern Smooth** enable filtering for their respective
styles. Choose **Modern HD** for sharper text, menu arrows, confirmation
dialogs, gauges, track maps, radar and replay controls.

In all three modern styles, **Game Options → Controller** shows a static
Switch controller diagram and the bindings for the selected preset. Use Left
or Right to cycle through **A**, **B**, **C** and **M**. Choosing **M** enables
**Driving → Gamepad → Modern**. Choosing **A**, **B** or **C** returns to
classic driving. Changing **UI Style** preserves the driving layout and
starting camera.

New installations start in **Modern HD**. When upgrading, **UI Style**
replaces **Smooth UI**. The game reads your existing `graphics.cfg` and
selects **Classic** for `smooth_ui=0` or **Classic Smooth** for `smooth_ui=1`.
Once you choose a style, the saved `ui_style` takes precedence.

With Modern HD, FXAA filters the 3D scene after upscaling and before the
HUD is drawn. Other styles use the final race frame. Draw Distance scales the track visibility
range and Fog Distance adjusts daytime haze. At 100% the radius matches the
game's original full-detail road range. Every percentage applies to
detailed roads, markings, trees and static roadside props. Unlimited removes
their distance cutoff. The renderer follows the road through bends and
keeps crossings explicitly visible from the current section. Trees and signs
can remain visible around bends even where the pavement is hidden.
Cars, animations and effects remain capped at 200%. Set
Fog Distance to 200% or Off to see farther in daylight. Max loads player
models for racers and patrol cars at race start, with shared interior
textures. Higher settings can reduce the frame rate.

Movie and race options affect the next matching scene. The output stays at
1280 × 720 with vertical sync. Graphics preferences are independent of the
two game memory cards.

### Race upscaling

Choose **Game Options → Display → Race Graphics → Upscaler**. Off keeps the
race at 1280 × 720 and ignores Scale Quality. With a filter enabled, the game
renders the race scene at the selected size and upscales it before drawing
the HUD at 1280 × 720. Menus and movies keep their own display settings.
You can change filters before the next race without restarting the game.

| Scale Quality | Race scene |
| --- | --- |
| Ultra | 992 × 558 |
| Quality | 854 × 480 |
| Balanced | 752 × 423 |
| Performance | 640 × 360 |

Bilinear has the lowest filter cost. Bicubic uses Catmull–Rom interpolation.
FSR 1 reconstructs edges and sharpens the image in a second pass (EASU and
RCAS). It uses only the current frame. A smaller scene reduces pixel work,
but the filter also takes GPU time. If a filter fails to initialize, the
game logs the failure and renders the race at native resolution.

## Install

1. Extract `NFS4-Switch.zip` at the root of the SD card. The executable
   should be at `/switch/nfs4hs/nfs4.nro`.
2. Copy your own original US disc image to `/switch/nfs4hs/disc.bin`.
   It must be a raw BIN with 2352-byte sectors containing `SLUS_008.26`.
   Game data and memory cards are separate from the archive.
3. Start **Need for Speed 4: High Stakes** from the homebrew menu in application mode.
   Keep the SD card inserted during play.

The game verifies the [US disc image](../README.md#disc-compatibility) before boot. Wait for the first check to finish. To recheck an unchanged file, remove `/switch/nfs4hs/disc.bin.verified`.

## Software updates

Open **Game Setup → Updates** and select the **AUTO ON** or **AUTO OFF**
row to toggle automatic checks. **CHECK NOW** works in either mode.
Automatic checks run in the background when you reach Game Setup, at
most once a day after a successful check. Internet access is optional.

When **NEW UPDATE** appears, select **UPDATE NOW** to install or **LATER**
to keep playing. The menu shows the percentage complete and lets you
select **CANCEL** during download. The game verifies the signed release
information and downloaded file before replacing `/switch/nfs4hs/nfs4.nro`.
When **RESTART** appears, close and reopen the game.

For manual recovery, close the game and rename `nfs4.previous` to
`nfs4.nro` in the same folder, keeping a copy of the newer NRO elsewhere.
You can also extract a fresh release ZIP over the SD card. The ZIP
contains no saves, settings or disc image.

## Switch Bridge tests

Save `/switch/nfs4hs/startup.log` before each launch. The paired resident
service can read it and take screenshots while the game is running. For one
test with a virtual Pro Controller assigned to another player, put the line
`all_controllers=1` in `bridge-pad.cfg` beside `nfs4.nro`. The game consumes the file on
input initialization and accepts all full controllers for that session.
Normal launches use player one or the handheld controls.

On a loader-provided heap, the game checks the page permissions before
newlib allocates its first block. The log records the largest contiguous
writable range and the first excluded range relative to the heap start.
For a restart test, collect the log after a clean exit, then launch again
from the same hbmenu session. Compare the first run's `Heap exit` with the
second run's `Heap launch`. A zero exit count concerns the range used by
the game. Other applications may change the layout before the next launch.
The desktop check in `switch/heap_check.cpp` exercises the range selection
with simulated page boundaries, including the 0.1.6 failure offset.

For a one-lap test, place an ASCII file named `race-test.cfg` beside the NRO.
The following example runs Landstrasse with seven AI drivers using the player model.

```ini
track=6
rivals=7
night=0
weather=0
```

The track must exist on the mounted disc. Optional fields default to zero.
Rivals accepts 0 through 7, night and weather accept 0 or 1. The game removes
the file before the automated drive, isolates both memory cards, and exits
after 60 frames of results. It ignores steering and menu input during the
test. Hold Plus and Minus to stop early. Normal launches need no test files.

The right stick uses the desktop direction immediately outside a radius of
21 input units and returns directly to the chase view at or inside it.
Use `look_test=4` for a rear-view tap at rest and while driving. The journal
also reports the actual grid, moving opponents and projected shadow motion
in 300-frame windows. Run `python tools/check_look_trace.py startup.log`.

Add `look_test=1` for a right-stick check during the drive. Use track 3 in
daylight for the reference run. The game injects 8-bit right-stick samples
for 820 frames, including the centre threshold, two complete turns in
opposite directions and small movements around the rear view. Run
`python tools/check_look_trace.py startup.log` to check the rendered angles
relative to the moving car. This test does not measure controller hardware.

Use `look_test=3` to start with two turns around the parked car. Run
`python tools/check_look_trace.py --parked startup.log` to check the
camera, projected car position and shadow as well as the drive. Both
variants simulate uneven polling after the moving turns. With `look_test=2`
(moving) or `look_test=3` (parked first), frames 2340 through 5939 also
record the connected controller's right stick while the game drives.
On an untouched controller the checker also measures vertical motion of
the body and its shadow separately for that minute. Keep the trace from
the uneven polling segment, which crosses a change in road gradient.

For a host check of conservative clip rejection, 4-bit and 8-bit effects,
palette changes and wrapping at the VRAM boundary, compile and run
`tools/check_console_visibility.cpp` with a C++17 compiler. In the race
log, `Expanded effect triangles` reports reuse of expanded palette pages.
The expanded path uses the same blend and filtering code as indexed draws.

The portable scene producer samples camera and vehicle motion together.
Physics still runs at 64 Hz. Each view uses the same sampled pose for the
body, suspension, wheel contacts, shadows and attached lights. The game
restores the inputs before the next view or simulation step.

Run `python tools/check_motion_trace.py startup.log` on the saved race log.
It checks distance travelled on isolated two-tick frames against the adjacent
single-tick frames. The `Motion eye` and `Motion car` records are cumulative
within a continuous run. A value of 1000 means equal displacement. This
check complements the swap and audio checks in `switch/race_check.py`.

The log separates movie, menu, car preview and race presentation intervals.
Focus changes and resume start a new sample. The maximum pre-swap and swap
durations may come from different frames. Swap time includes VSync.
The worst scene in each sample has a separate breakdown for that interval.
Call gaps measure intervals between the starts of consecutive swaps.
The main interval counter measures the time between their returns.
On race entry a fade may already carry the first scene number. Keep the
loading image until the camera submits the first native view. The first
view has a separate begin-to-swap timer. A full test with N native views
then covers N−1 swap intervals. The final sequence report counts every
swap through results, including the last partial reporting window.
The loading log includes the number of environment maps and grid parts
prepared in advance. Camera visibility only applies when drawing. When a
material variant first appears, the early scene log reports new models
and atlas pages. Slow scene lines split preparation, command submission,
flush, resolve and swap. Texture upload time overlaps preparation.
The effects counter compares eligible textured primitives with consecutive
draw groups in the same order. Mixed subtractive materials retain both
passes per primitive. The effects timer covers commands after the scene
meshes, with the final pending batch included in the separate flush time.
Wait covers explicit VSync and simulation sleeps. Other includes game logic, idle polling,
command preparation and driver calls outside the swap. The background
writer publishes checkpoints on the SD card and joins at shutdown.
Jitter counts intervals exceeding the target period by more than 1 ms.
Late counts intervals over 25 ms in gameplay or over 83.34 ms during movies.
These are software presentation times. They do not measure panel scanout.
The 256 × 240 NTSC intro streams advance at 15 pictures per second.

Run `python3 switch/race_check.py startup.log` on a complete automatic
race journal. It checks the selected track, conditions, grid, native
resolution, renderer counters, scene progression, finish and results.
When a loader heap is present, it also checks that the full writable range
is available again after the game workers stop. It rejects incomplete
timing coverage, any race window below 59.9 FPS and gaps over 17.67 ms.
Add `--preview` to also require a full second of rotating car preview
with the same frame pacing limits. This checks the preview and race
separately from synchronous loading screens and movies.
Add `--audio` to check the 128 Hz music timer, 48 kHz output cadence
and stereo stream consumption. The check reports missed deadlines,
stalls, repeated blocks and overwrites of unread music sectors.
It requires a race with music enabled.
Use `--host` only to check game progress in a desktop test. It skips the
console and timing requirements. Review visual output separately.

The game uses `carda.sav` and `cardb.sav` in the same folder. Keep both
files when updating. If startup fails, collect `startup.log` before the
next launch, which overwrites it. If the disc message appears, check the
filename and disc format and press A or Plus to return.

## Optional HOME shortcut

Installing an unofficial HOME title can put access to Nintendo online
services at risk. The NRO works from the homebrew menu without a shortcut.

If you use [Sphaira 1.1.6](https://github.com/NaGaa95/sphaira/releases/tag/1.1.6),
select **Need for Speed 4: High Stakes** in **Homebrew**. Press **X** for **Options** and
choose **Install Forwarder**. Check the NFS icon and name in the preview.
Choose **Create Forwarder** to install the shortcut, or **Save as NSP**
to keep a local installer. Keep `/switch/nfs4hs/nfs4.nro` at the same
path when updating. The shortcut starts this file from the SD card.

The HOME shortcut stores its own title and artwork. For a cosmetic update
remove only the old NFS forwarder, retain save data and recreate the shortcut
from the updated NRO. On HOS 21.1.0 installing over the old shortcut left
an empty tile. Normal game updates only require replacing the NRO.

For the NFS shortcut with program ID `056F4AA9E2F69000` the game asks
libnx to return directly to HOME after cleanup. The first line of
`startup.log` includes `HOME exit` for this path. Other program IDs
keep the normal loader return so a launch from hbmenu can return there.

## Controls

The following bindings apply in menus and when driving with **Classic** selected.

| Switch | Game |
| --- | --- |
| A, B, X, Y | Cross, Triangle, Circle, Square |
| Left stick | Steering and menu navigation |
| Right stick | Right analog stick |
| D-pad | Directional buttons |
| L, R, ZL, ZR | L1, R1, L2, R2 |
| Plus, Minus | Start, Select |
| Hold Plus and Minus together for one second | Exit |

In the front end, hold L and R and tap Minus to toggle the car roster.

### Driving controls and start camera

Open **Game Options → Driving**. Use Up and Down to select a setting,
Left, Right or A to change it, and B to go back. The game saves both
choices independently in `sdmc:/switch/nfs4hs/graphics.cfg`.

- **Gamepad** defaults to **Classic**. Choose **Modern** for the race controls below.
- **Start View** defaults to **Original**. Choose **Chase** to start behind
  the car after the introduction. You can still change views during the race.

| Modern controls | Action |
| --- | --- |
| ZR / ZL | Accelerate / brake (hold after stopping to reverse in automatic) |
| B / A | Handbrake / look behind |
| Y / X | Hold for police menu / change camera |
| R / L | Shift up / down |

In a police car, hold **Y** and press **L** for backup, **B** for a
roadblock or **X** for a spike belt.

## LAN game

Connect two to four devices to the same local IPv4 network. Use matching
builds and allow UDP ports 7614–7617 and local broadcasts between devices.

1. Open **Game Setup → LAN Game**. One driver selects **Host LAN**.
   The other drivers select **Join LAN**. Wait for **Players** to show the
   expected number of drivers.
2. The host chooses **Race Type** or **High Stakes**, then selects the
   event and track. Each guest opens **Select Car**. Every driver picks
   their own car and confirms the selection.
3. Use **Back to Car** to change a selection, **Cancel** to stop searching
   or **Leave** to leave the room. During the loading handshake, hold
   Minus and press D-pad Down to cancel.

The host sends traffic, patrol cars, pursuit targets, penalties, roadblocks
and spike strips to the other drivers. Each console renders the race from
its own driver's view. For a connection problem, check `startup.log` for
`LAN sockets ready` or the socket initialization error code.

## Build from the project root

Prepare the desktop translation and apply the project patches first.
Use Python 3 and a devkitPro installation with devkitA64, libnx,
switch-tools, switch-mesa, switch-libdrm_nouveau, switch-curl and
switch-zlib. Set `DEVKITPRO`
to the SDK root or pass `--sdk` explicitly.

```sh
python3 switch/build.py
```

The script generates the C++ sources, checks the translated LAN calls,
builds and checks the NRO and writes
`build/switch/nfs4.nro` and `build/switch/NFS4-Switch.zip`. The optional
`--compiler` argument takes the root of a matching standalone Arm GNU
AArch64 bare-metal compiler. The target headers, runtime and libraries
still come from devkitPro. The Windows build used Arm GNU 15.2.

Run `python3 switch/graphics_check.py --help` for host GLES regression
tests. Use `switch/upscale_shader_check.py` for filter accuracy and
`switch/presentation_check.py` for the race surfaces and native HUD across
all twelve filter and quality combinations. These tests use a desktop
graphics driver. The NRO itself needs a separate console test.
