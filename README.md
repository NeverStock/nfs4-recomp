<p align="center">
  <img src="assets/banner.jpg" alt="Need for Speed: High Stakes Recomp" width="100%">
</p>

# Need for Speed: High Stakes (PSX) – Recompiled

This project recompiles the US PlayStation release of *Need for Speed: High Stakes* (SLUS-00826). The bundled [RecompOne](external/RecompOne/README.md) fork translates the game's MIPS code to C# ahead of time for desktop builds and provides the PlayStation hardware, window, audio and input support.

The game widens the camera for widescreen displays, uses PGXP by default to steady polygons and textures, and supports [texture packs](packs/README.md). You can race with up to four players over a local network.

[Downloads](https://github.com/NeverStock/nfs4-recomp/releases/latest) · [LAN play](#lan-play) · [Race graphics](#race-graphics) · [Building](#building) · [Changelog](CHANGELOG.md)

## Installation

**Bring your own US disc image (SLUS-00826).** The game data is separate from the downloads. All platforms share the [same version](VERSION) and [GitHub release](https://github.com/NeverStock/nfs4-recomp/releases/latest).

| Platform | Download | First steps |
| --- | --- | --- |
| Windows x64 | `NFS4-win-x64-Setup.exe` or `NFS4-win-x64.zip` | Run Setup for a Start menu shortcut. For portable use, extract the ZIP and run `nfs4.exe`. |
| Linux x64 | `NFS4-linux-x64.zip` | Extract the ZIP to a writable folder and run `./nfs4`. Run `sh Install.sh` to add a launcher to your applications menu. |
| macOS 14 or later on Apple Silicon | `NFS4-osx-arm64.zip` | Extract the app and move it to a writable Applications folder. Keep the app's original name for updates. The app is signed locally and has no Apple notarization. |
| PS Vita | `NFS4-Vita.vpk` | Install with VitaShell and launch once. Copy your BIN to `ux0:data/nfs4hs/disc.bin`. See [installation and recovery](vita/README.md#install-the-release). |
| Nintendo Switch | `NFS4-Switch.zip` | Extract to the SD card root. Copy your BIN to `/switch/nfs4hs/disc.bin` and start the game in application mode. See [Switch installation](switch/README.md#install). |

On desktop, select the CUE file on first launch. Keep the matching BIN in the same folder. You can also use a lossless CHD v5 made from the same disc.

### Disc compatibility

Use an unmodified US PlayStation disc (SLUS-00826). The raw BIN has one MODE2/2352 data track, exactly **733,165,440 bytes** and SHA-1 `72E5FC9254903797A08D56BABBEF689E30514FB8`. This checksum applies to the BIN, even if you play from a CHD.

The game checks the image locally before starting. On desktop, the check covers the BIN named by the CUE or the raw sectors decoded from the CHD. The game remembers a successful CHD check by the checksum of the compressed file. If the check fails, correct the file names or select another image. The previous working path stays in your settings.

On PS Vita and Switch, leave the memory card inserted during the first check. The game checks the full BIN again if its size or timestamps change. To force a fresh check, remove `disc.bin.verified` beside the image.

### Updates

Open **Game Setup → Updates**. Toggle **Auto On** or **Auto Off** to control automatic checks. **Check Now** works in either mode. When a new version appears, choose **Update Now** to download, verify and install it, **Later** to defer it, or **Cancel** to stop a download. Desktop builds restart automatically. On consoles, reopen the game after installation.

For maintainers, see [release preparation and update signing](packaging/RELEASE.md).

## Controller vibration

The game sends its original effects to compatible controllers during races and in the controller setup preview.
The game remembers **Effects** and **Impact** separately for each player, including changes made in the pause menu. Setting a slider to zero disables that effect. Preferences are stored in `interface.ini` on desktop and `graphics.cfg` on handhelds.

- Windows, Linux and macOS use SDL rumble for each assigned gamepad.
- Nintendo Switch uses both Joy-Con in handheld or paired mode, or a Pro Controller. Enable controller vibration in System Settings.
- PS Vita and PlayStation TV use the first paired DualShock 3 or DualShock 4. The handheld's built-in controls have no vibration motors.

## Race graphics

Open **Game Options → Display → Race Graphics**. Use Left and Right to change a setting. The game saves preferences to `interface.ini` on desktop and `graphics.cfg` on consoles.

| Platform | Anti-aliasing options |
| --- | --- |
| Windows and Linux | Off, FXAA Fast, FXAA, FXAA High |
| macOS | Off, FXAA, FXAA High |
| Nintendo Switch | Off, FXAA Fast, FXAA |
| PS Vita | Off, SSAA 2X |

Anti-aliasing starts **Off**. With the Modern interface and HD filtering, FXAA smooths the race scene before the game draws the HUD. The timer, speedometer and pause menu retain their original edges. Vita's **SSAA 2X** renders at twice the output width before downsampling.

- **Draw Distance** controls detailed roads, markings, trees and other static objects. Choose 75%, 100% (default), 125%, 150%, 200%, 300%, 400% or Unlimited. The original full-detail road distance is 100%. Large objects and track sections appear as soon as their bounds touch the selected radius. Unlimited removes the distance cutoff. In every mode the renderer follows bends and keeps crossings marked as visible in the track data. Cars, animations and effects remain capped at 200%.
- **Fog Distance** controls daytime haze. Choose 75%, 100% (default), 125%, 150%, 200% or Off. Use 200% or Off to see farther. Nighttime headlights still work.
- **Rival Models** defaults to Auto. Max gives rivals and Hot Pursuit police cars the player's level of detail, including wheels and interiors. Cars keep their paint and markings but share interior textures to save video memory. This change takes effect when the race loads. Higher detail and longer draw distances can reduce frame rates.
- **Race HUD** opens the original speedometer, map and other race display settings.

### Windows upscaling

Choose **Game Options → Display → Race Graphics → Upscaler**. The default is **Off**. Changes apply immediately and persist in `interface.ini`. Upscaling affects races only. The game fits the image to the output area while preserving its aspect ratio. If either dimension needs downsampling or both dimensions already match, the game skips upscaling. The internal `RenderScale` stays the same.

| Mode | How it works |
| --- | --- |
| FSR 1 | Spatial upscaling and sharpening (EASU and RCAS) of the frame, including the HUD. |
| Temporal | Built-in OpenGL reconstruction using depth and motion. |
| FSR 2, FSR 3, FSR 4 | AMD FidelityFX upscaling modes supported by the selected GPU, driver and SDK. |
| DLSS | NVIDIA DLSS Super Resolution, with a profile chosen from the input and output resolutions. |

Temporal modes use previous frames to reconstruct the scene, then draw the HUD separately. Camera cuts reset the history. FSR and DLSS frame generation are disabled. FSR 2 or later and DLSS require texture sharing and synchronization between OpenGL and Direct3D 12 on the same adapter. The menu lists available modes. Set `NFS4_UPSCALE_TRACE=1` to log mode, dimensions, processed frames and history resets.

### Nintendo Switch upscaling

Under **Game Options → Display → Race Graphics**, choose **Upscaler** and **Scale Quality**. Off (default) renders at 1280 × 720. Bilinear, Bicubic and FSR 1 upscale the race scene before the game draws the HUD at 1280 × 720. Menus and movies are unaffected. The game saves your choices in `graphics.cfg` and uses them in the next race. See the [Switch resolution table](switch/README.md#race-upscaling) for all four quality levels.

### macOS display and MetalFX

Open `Need for Speed 4꞉ High Stakes.app` in Finder. The game uses **Metal**. Press F11 (Fn + F11 on some keyboards) to toggle fullscreen. The app keeps the macOS display mode, Retina scale and refresh rate and fills the space on either side of the MacBook camera.

Under **Game Options → Display**, change values with Left and Right. **Window Size** uses points. The race camera follows the screen aspect ratio. In fullscreen, **Fill Screen** stretches menus and movies by default. Choose **Off** to keep their original 4:3 proportions. **Colors** defaults to **Vivid (Display P3)** for higher contrast and saturation. Choose **Reference (sRGB)** for the original colors. Both profiles use SDR with macOS color management.

**Race Graphics → MetalFX** lists the modes your Mac supports. Menus, movies and notifications bypass MetalFX.

- **Off** uses standard output. **Spatial** (the default on supported Macs) upscales the completed image, including the HUD.
- **Temporal** uses depth, camera and vehicle motion, and previous frames. The game adds the HUD afterward and resets history on camera cuts and window resizes. Split screen and devices without Temporal support fall back to Spatial or standard output.
- **Temporal + FG** inserts a generated frame between rendered frames. On supported Macs running macOS 26 or later, enable **VSync** and set **120 FPS** on a 120 Hz display. The engine renders 60 frames per second for up to 120 displayed frames per second. Simulation speed stays the same. Frame generation can increase input latency.
- Generation needs VSync and an even target of at least 100 FPS after applying the display limit. **Temp (FG Off)** means Temporal is running without frame generation. The settings in `interface.ini` are `Metal.Spatial`, `Metal.Temporal` and `Metal.FrameGeneration`.

The game stores memory cards, preferences, `mods` and `packs` in `~/Library/Application Support/NFS4 High Stakes/`. You can put your CUE and BIN in its `disc` subfolder. Set `NFS4_DATA_DIR` to use a separate profile for testing.

## LAN play

Two to four players can race together on a local IPv4 network. Each player needs a US disc image (SLUS-00826) and the same LAN 5 build. LAN 4 and the experimental Netplay mod use different protocols. Leave the mod disabled for LAN races.

**Update everyone together.** Early LAN 5 releases used different traffic and police data. On Windows, replace `nfs4.exe` and `nfs4-renderer.dll` together. On Linux, replace `nfs4` and `libnfs4-renderer.so` together. On macOS, replace the entire app. On Vita, install the new VPK. On Switch, update the NRO. Keep your disc image, settings and memory cards.

1. In **Game Setup**, press Up from the first row and open **LAN Game**. Choose **Host LAN** on one device and **Join LAN** on the others. Discovery is automatic. **Cancel** stops a search and **Leave** exits the room.
2. The host checks **Players** and opens **Race Type** to choose a mode, track and race settings. In a tournament or special event, the stage determines the track. **High Stakes** has its own room entry.
3. Guests open **Select Car** to go straight to the car selection screen. Each player picks a car and color. In Single Race, a host with an empty garage can choose a stock car.
4. Select **Race**. The menu shows **Ready** and a player count while others choose cars. Go back to change cars. Once everyone is ready, the game loads the race and waits for all cars to reach the start.
5. After the finish, continue to the next race in the same room. If the host leaves the race, create a new room.

**Connection.** Allow UDP on your trusted local network. The host uses port 7614. Guests take the first free port from 7615 through 7617. If discovery fails on PC, supply the host's LAN address, for example `nfs4.exe --lan 192.168.1.25`. Use `--lan host` or `--lan join` to select a role at launch, then open **LAN Game**. Direct play over the public internet is unavailable.

The menu shows connection status in its own rows. **Network Error** means the game could not open a socket. **Host Lost** means the connection dropped. **Invalid Race** means the game could not load the selected settings.

**Race rules.** The host sets conditions, laps, opponents, traffic and police. Modes include Test Drive, Single Race, Hot Pursuit, Tournament, Special Event and High Stakes. LAN High Stakes lasts two laps and leaves both players' saved cars on their own memory cards. The host keeps tournament progress and the garage. Be The Cop cycles through each player's arrest totals. In other results tables the local player stays in the first column while the second cycles through opponents.

**Synchronization.** Each player controls their car. The host sends the state of computer-controlled vehicles and resolves collisions involving players. The game smooths remote motion on simulation ticks and synchronizes lights, turn signals, horns and damage. The host controls music selection and track changes. Volume is local. During packet loss, a remote car coasts briefly and then brakes. If a guest leaves, the remaining players can continue while they have someone to race.

**Traffic.** The host controls where and when traffic appears and disappears. Guests receive positions, headings, speeds, colors and headlights. Each network tick covers two physics steps. Guests calculate both positions, including the intermediate frame on bends and slopes. Cars keep moving through short delays. After 350 ms without an update, guests hide that car until data resumes.

**Hot Pursuit.** In Solo and Duel, the host selects patrol targets, handles collisions and places roadblocks and spike strips. Everyone receives warnings, penalties and arrests. The driver who gets stopped sees the original citation notice. Be The Cop keeps separate rules for human police drivers.

## Build requirements

- a disc image of Need for Speed: High Stakes, US version (SLUS-00826), as .cue + .bin
- [.NET 10 SDK](https://dotnet.microsoft.com/download)
- Python 3
- Git
- On Linux, install [PowerShell 7](https://learn.microsoft.com/powershell/scripting/install/installing-powershell-on-linux)
  (`pwsh`), since the build script is a PowerShell script

The desktop build scripts check the [US disc image](#disc-compatibility) before generating game code.
To check your image, run `Get-FileHash -Algorithm SHA1 disc\*.bin` in PowerShell or `sha1sum disc/*.bin` on Linux.
To run the same check as the desktop game, use `dotnet run --project tools/disc-checks -c Release -- "disc/game.cue"` with your own path. To test both readers, run `python3 tools/check_disc_compatibility.py "disc/game.bin"` with a C++17 compiler and at least 1 GB of temporary storage.

## Building

```
git clone https://github.com/NeverStock/nfs4-recomp.git
cd nfs4-recomp
```

The repository includes the matching RecompOne recompiler and runtime in `external/RecompOne/`. A regular clone or a complete source archive contains both.

Put the game's .cue and .bin in `disc\`. The file names don't matter. The build reads the game's code from it
and copies the .cue and .bin to `build\<runtime>\disc\`.

### Windows

```
.\build.ps1
```

The local build uses the .NET SDK, Python and NuGet packages under `build\.tools`. The script recompiles the game into `generated\`, applies the patches and publishes the result to `build\win-x64\`.

Use an x64 MinGW C++17 compiler with D3D12 and OpenGL headers. The Windows build was
tested with llvm-mingw `clang++.exe`. The first build downloads the pinned AMD FSR
SDK 2.4.0 and NVIDIA Streamline 2.14.16 files. Subsequent builds verify the SHA-256
hashes and reuse the cache in `build\pc-upscalers\`. To rebuild only the upscalers,
run `.\pc\build_upscalers.ps1 -OutputDir build\win-x64`.

Keep `nfs4-upscale.dll`, both `amd_fidelityfx_*_dx12.dll` files, `sl.interposer.dll`,
`sl.common.dll`, `sl.dlss.dll`, `nvngx_dlss.dll` and their license files
(`amd-fsr-license.md`, `amd-fsr-3rdpartynotice.md`, `streamline.license.txt` and
`nvngx_dlss.license.txt`) beside `nfs4.exe`. For an offline build without these SDKs,
use `.\build.ps1 -SkipVendorUpscalers`.
This skips download, compilation and deployment of these libraries and leaves existing copies in the output directory in place.

To check the Display menu, run `python tools/check_display_menu.py build/win-x64/nfs4-renderer.dll`.
To check temporal jitter on a Windows GPU with OpenGL 4.5 and Direct3D 12, run
`python tools/check_upscale_jitter.py build/win-x64` with 64-bit Python. It renders
a stationary edge at 32 sample positions on both axes for each available SDK,
then repeats the measurement with intentionally reversed offsets. The expected
offset must reduce motion by at least half. For an in-game check use the same
camera and render scale, observe the horizon and car at rest, then accelerate
and check that HUD elements remain stable. Look for `[Upscale]` in the trace to
confirm that the selected mode is actually processing frames.

The script compiles through `csc.cmd` instead of the normal C# compiler, because `csc.exe` crashes on some older
Windows builds. `csc.cmd` uses SDK 10.0.401 under `DOTNET_ROOT`, which the local build script sets to the bundled SDK.

### Linux

```
pwsh ./build.ps1 -Runtime linux-x64
```

The output goes to `build/linux-x64/`. On Linux use GCC or Clang. To cross-compile from Windows,
install Zig (tested with 0.14.1) on PATH or pass `-NativeCompiler C:\path\to\zig.exe`.
The build generates both `nfs4` and `libnfs4-renderer.so` for x86-64 Linux with glibc.
Keep both files together and run `chmod +x nfs4` if the copy lost its executable bit.

### macOS (Apple Silicon)

Use an Apple Silicon Mac running macOS 14 or later with Command Line Tools, the arm64 .NET 10 SDK, Python 3 and this project's RecompOne checkout. Frame generation requires the macOS 26 SDK or later. Place your CUE and BIN in `disc/` and run these commands from the repository root.

```sh
bash macos/build.sh
open "build/osx-arm64/Need for Speed 4꞉ High Stakes.app" --args "$PWD"/disc/*.cue
```

The script runs the recompiler, applies the game patches and builds the track renderer, LAN and Metal libraries. It signs the self-contained app locally. Players do not need to install .NET. If `generated/` is already up to date, use `bash macos/build.sh --use-generated`. For distribution or a cross-build kit, see [Apple Silicon packaging](packaging/README.md#apple-silicon).

The adapters in `macos/managed/` connect RecompOne primitives to `MetalRenderer.mm` and the shaders in `Nfs4.metal`. The build applies `macos/RecompOne.patch` to a copy of the runtime in `build/macos/`. This leaves the bundled source files untouched for the other platforms. Check patch compatibility whenever you update RecompOne.

Run `python3 -I macos/smoke.py` for a windowed Test Drive with Metal API Validation and a temporary profile. The test checks architecture, signature, both color profiles, scene loading, HUD and timing. The GPU tests check motion vectors, depth, HUD separation and whether the generated frame differs from both neighboring frames.

- Add `--fullscreen` to check resolution and display scaling on the main monitor.
- Add `--metalfx off`, `--metalfx on`, `--metalfx temporal` or `--metalfx fg` to check a mode. To exercise upscaling, use a window larger than the internal race image.
- For a tournament on a 120 Hz display, run `caffeinate -di python3 -I macos/check_pacing.py --metalfx fg` and keep the window visible for 90 seconds.

### Build options

| Option | What it does |
|---|---|
| `-Runtime <rid>` | target platform: `win-x64` (default) or `linux-x64` |
| `-Recompiler` | rebuild the recompiler |
| `-NativeCompiler <path>` | C++ compiler for native libraries (defaults to `NFS4_CXX` or automatic discovery) |
| `-SkipVendorUpscalers` | skip the optional AMD and NVIDIA SDKs on Windows |

## Running

Desktop builds include [the original cover and print artwork](assets/branding/SOURCES.md)
in `Artwork`. Local Windows builds place a shortcut beside the executable. On Linux run
`python3 install-launcher.py` from the finished game directory to add
**Need for Speed 4: High Stakes** to the applications menu. Repeat after moving it.
The Windows shortcut filename and Mac bundle filename use `꞉` in place of
the reserved colon. The display title uses the normal colon.

Start `nfs4.exe` (or `nfs4` on Linux) in `build\<runtime>\`. The game uses the disc the build copied to its
`disc\` folder. If it can't find one there, it asks you to pick a .cue or .chd.

Windows and Linux use **Native OpenGL**. macOS uses **Metal**. You can pass a .cue or .chd path directly.
Remove `--renderer ps1` from old shortcuts and scripts. The game rejects that option with exit code 2.
Existing scripts can keep `--renderer native`. The game ignores `NFS4_NATIVE_SCENE`.

On Windows and Linux, settings, key bindings, memory cards (`carda.sav`, `cardb.sav`) and `interface.ini` are kept in the folder you
start the game from. F11 toggles fullscreen.

Open **Game Options → Display**. Select a row with Up and Down. Left and Right apply and save changes immediately. Fullscreen refresh rates depend on the selected resolution. Windowed mode follows the desktop. Monitor and refresh choices appear when alternatives are available. Open **Race HUD** for the original speedometer, map and race information settings. Use Backspace to return.

On every platform, **UI Style** comes first under **Game Options → Display**. Platform-specific display settings follow. Open **Race Graphics** for upscaling where available, then antialiasing, draw distance, fog distance, rival models and Race HUD.

| UI Style | Interface rendering |
| --- | --- |
| **Classic** | Original bitmap graphics, button symbols and animated controller. |
| **Classic Smooth** | Classic with filtered bitmap graphics. |
| **Modern** | Device-specific prompts and static controller diagrams with point-sampled sprites. |
| **Modern Smooth** | Modern with filtered bitmap graphics. |
| **Modern HD** (default) | Modern with fitted text outlines and edge-aware filtering for menu and HUD sprites. |

HD draws Latin letters and numbers from three sets of outlines fitted to the menu labels, titles and race font.
The game controls spacing, placement and colors. HD also redraws menu arrows, scroll controls, panel borders, selection markers and audio sliders.
Confirmation dialogs use HD text over the original translucent panel. The game still controls the layout, animation and selection colors.
With smoothing enabled, bitmap loading screens and their progress indicators are filtered together at the original image resolution.
Race captions include accented letters. Unsupported characters keep their original bitmaps.
In races, HD also draws the speed and position digits, gear, units, dial, timer badges, start lights, radio and driver labels, and replay prompt at higher resolution.
The track map follows the course geometry and uses the same projection as the car markers. Unrecognized sprites and unsupported map layouts keep the original textures.
The radar has separate close and wide range rings. Its contact positions follow the car heading, zoom and mirrored track setting.
HD also covers the pause menu, race results, warning symbols, replay camera controls and playback speeds.
With race upscaling enabled, the renderer keeps the HUD separate from the moving scene where supported.
It composites text and translucent panels after upscaling, including on MetalFX generated frames.
Custom texture and palette packs keep their own sampling path.
Existing profiles with smoothing disabled keep the unfiltered version of their selected interface.

On [PS Vita](vita/README.md#display) and [Nintendo Switch](switch/README.md#display), open **Game Options → Display → UI Style**. Choose **Modern HD** for sharper menu text, arrows, dialogs, gauges, track maps, radar and replay controls.
**Modern** and **Modern Smooth** also show platform-specific button prompts and a static controller diagram. **Classic** and **Classic Smooth** keep the original graphics and controller animation.
The **Smooth** variants filter the original bitmap graphics. Changing the style preserves your driving layout and starting camera.

New handheld installations start in **Modern HD**. If you already have a `graphics.cfg`, the previous **Smooth UI** setting maps to **Classic** when off or **Classic Smooth** when on. You can switch styles at any time.

With multiple displays, **Monitor** selects the screen. In fullscreen, **Refresh Rate** appears when the resolution supports multiple rates. **Frame Rate** sets the target. With VSync on, **CAP** shows the display limit. The left stick steers. Move the right stick down for the rear view, sideways or diagonally to look around, and up or back to center to face forward. In an external view, looking back places the camera in front of the car.

On PC and macOS, choose **Game Options → Unlocks → All** to make all cars and tracks available, or **Career** to restore normal progression. The port stores this preference separately from the memory card. Track and vehicle detail levels switch at twice the original distance.

For the experimental Windows C++ build, see [the native race renderer](vita/README.md#windows-native-race-renderer).

### Native race rendering on PC

The race simulation keeps its 64 Hz input and physics clock. In the desktop
native renderer, the frame rate selected in the display settings controls
presentation. With a target of 50 FPS or higher, compatible race views
interpolate camera motion and tracked vehicle transforms between game ticks.
Selecting Native (`display.fps=0` in `interface.ini`) presents source frames
without intermediate poses. Camera cuts, changes of track or viewport and
frames without matching poses can use the current pose directly.

Keep `nfs4.exe` and `nfs4-renderer.dll` from the same build together. The
desktop bridge submits a batch of object transforms per view. The simulation
and OpenGL threads own separate snapshots. The original game callbacks can
still update the live car data between physics calls.

The PC build generates explicit C# layouts in `generated/DesktopSimulation.cs`
for the car, AI, road, collision, physics and schedule modules. The compiler
also covers the unnamed callbacks within each module. Every load and store
in those routines must have a binding. Each reference uses the current
pointer so callbacks, overlapping fields, mirrored addresses and redirected
stacks share one copy of the data. The runtime checks the field boundaries
and retains dispatcher invalidation and drawing audits. Registers and PGXP
tags still follow the game's calling convention. Memory watchpoints and
frozen-memory debugging can use the original methods.

Rebuild with `build.ps1` after editing `tools/desktop_simulation.py`. The
generator verifies source block hashes before inserting fixed-point routines
from `patches/DesktopSimulation.cs` and `patches/DesktopVehicles.cs`.
The runtime checks reconstruct the address, width and value of every
generated reference and exercise both packed and ordinary fields.

At display rates below 64 Hz the presentation clock schedules occasional
source ticks without a swap. It accounts for the time already spent in the
queue and reserves time to draw the next sample. If it would miss the
deadline, it can present the current endpoint and defer the skip. The
correction is bounded to keep the simulation clock independent.

On the results screen, the native PC build submits audio preload requests
during reset and retries unfinished sound requests once per frame. Music
buffers while the scoreboard is visible. The game thread restores its CPU
registers and PGXP tags after servicing the pending requests.

For diagnostics, set `NFS4_RENDER_TRACE` to a writable log path before launch
and redirect standard output to a second file. Each `[Race timing]` line
summarizes 120 source frames. The reported p95, p99 and maximum intervals
are in milliseconds between application render calls completing. They do
not measure physical scanout. Run `tools/check_pc_runtime.ps1` after a Windows
release build to compare the native arithmetic against the generated source
and check queue ownership, timing, camera cuts and projection handling.
The first successful use of each new kernel emits a `[Simulation]` entry.
`[Long frame]` reports intervals exceeding 125% of the requested period.
The source and queue timings refer to publication and acquisition. The draw,
wait and swap values measure work on the presentation thread. The phases of
the two threads overlap.

Run `python tools/pc_frame_times.py path/to/stdout.log` to summarize a race.
Use one output rate per log. The script calculates FPS from completed
presentations and elapsed time, and reports the median of the per-window
percentiles. Long-frame events include the final partial window.

### Driving controls and start camera

Open **Game Options → Driving**. Use Up and Down to select a value, then Left or Right to change it. **Gamepad** defaults to **Classic** and **Start View** defaults to **Original**. The game saves each choice independently in `interface.ini` on Windows, macOS and Linux or `graphics.cfg` on [PS Vita](vita/README.md#driving-controls-and-start-camera) and [Nintendo Switch](switch/README.md#driving-controls-and-start-camera).

- **Gamepad → Modern** applies the following layout during races, including both local gamepads on desktop. Choose **Classic** to use the game's A/B/C layouts. Keyboard controls, menu navigation and replay controls keep their existing bindings.
- **Start View → Chase** starts each race behind the car after the introduction. Use the camera button as usual to change views. Choose **Original** to restore the game's starting view.

| Driving action | Xbox | PlayStation | Nintendo Switch | PS Vita |
| --- | --- | --- | --- | --- |
| Accelerate | RT | R2 | ZR | R |
| Brake, then reverse | LT | L2 | ZL | L |
| Handbrake | A | Cross | B | Cross |
| Look behind | B | Circle | A | Circle |
| Police menu (hold) | X | Square | Y | Square |
| Change camera | Y | Triangle | X | Triangle |
| Shift down / up | LB / RB | L1 / R1 | L / R | D-pad Down / Up |

The layout follows the physical button positions. Analog triggers provide proportional acceleration and braking. Digital triggers give full input when pressed. In automatic transmission, hold the brake after stopping to reverse. PS Vita uses only physical controls and leaves the rear touch pad unused.

When driving a police car, hold the police menu button and use **Shift down** to request backup, **Handbrake** for a roadblock or **Change camera** for a spike belt. The triggers remain active while the menu is open.

With the modern interface active, open **Game Options → Controller** to view the selected layout. On desktop, use a gamepad to bring up the controller diagram. On all platforms, choose **M** for modern driving or **A**, **B** or **C** for a classic preset. You can also review and change the preset under **Options → Controller Settings** while paused. The driving and camera settings work with either interface style.

### Button prompts

On PS Vita and Nintendo Switch, all three modern styles show platform-specific buttons in menu help, inline hints, police radio commands and replay controls.

On desktop with a modern UI style enabled, these prompts follow the active keyboard, Xbox, Nintendo or PlayStation controller.
Press a bound key or use a gamepad to switch prompts during play. **Game Options → Controller** shows a static illustration of the active device alongside the bindings for the selected driving configuration.
The illustrations represent controller families. The exact model and finish may differ from the connected hardware.
These features work in all three modern styles. Switching styles leaves input bindings and vibration unchanged.

Outside the modern driving layout, labels follow the bindings in `settings.json`. For example, the default keyboard uses Enter to confirm a menu choice and W to accelerate. Both keys are bound to Cross. The game uses the controller type reported by SDL. A controller connected through an Xbox emulation mode will show Xbox labels.

### Keyboard controls

| PlayStation | Keys |
|---|---|
| D-pad | arrow keys, or A / D for left and right |
| Cross (accelerate, confirm) | W or Enter |
| Square (brake) | S |
| Circle | Space |
| Triangle (back) | C or Backspace |
| L1 / R1 | Q / E |
| L2 / R2 | Z / X |
| Start (pause) | Escape |
| Select | Right Shift |

Desktop keyboard bindings are stored in the `Keys` section of `settings.json`. Gamepads work too.

### Environment variables

| Variable | Effect |
|---|---|
| `NFS4_WIDE=0` | turns widescreen off and keeps the original 4:3 |
| `NFS4_TRACE=1` | logs CD and SDK calls to the console |
| `NFS4_RENDER_AUDIT=1` | reports guest packet arena and cursor writes, order-table writes and clears, legacy submissions, and native commands outside a registered pass for each 120 game frames |
| `NFS4_INPUT` | runs scripted input. `12:cross:150,15:down:150` presses Cross 12 seconds after launch for 150 ms, then Down at 15 seconds |

## Project layout

| Path | Contents |
|---|---|
| `config/` | recompiler config and function maps for the game's executables |
| `tools/apply_patches.py` | applies the widescreen and PGXP texture fixes to the generated code |
| `patches/` | C# switches and runtime patches for the game |
| `mods/` | mods that are copied next to the executable and compiled at startup |
| `packs/` | texture packs |
| `external/RecompOne/` | the bundled RecompOne recompiler and runtime |
| `generated/` | the recompiled game, created by the build (git ignored) |

## Credits

- [mayhem](https://github.com/mayhemdotcpp) for the [original recompilation project](https://github.com/mayhemdotcpp/nfs4-recomp/tree/ae8517ac3504aec781b6d55539e2cac046ad0b6c).
- [RecompOne](https://github.com/BlackLabelHQ/RecompOne) for the recompiler and runtime. The bundled version includes local changes based on [the upstream fork at 4c95f55](https://github.com/mayhemdotcpp/RecompOne/tree/4c95f556b54a706bf27909f081043899f00ba71f). See the [MIT license](external/RecompOne/LICENSE).
- [NFSHS-PSX decomp project](https://github.com/Caesar0007/NFSHS-PSX-decomp), whose function names and boundaries went into the function maps

Need for Speed: High Stakes is a trademark of Electronic Arts. This project is not affiliated with or endorsed by
Electronic Arts.
