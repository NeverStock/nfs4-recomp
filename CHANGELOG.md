# Changelog

## 0.3.0

- Restore tire marks on Windows, Linux and macOS by matching their depth to the road surface. PS Vita and Nintendo Switch already use the correct depth.

See the [release notes](packaging/releases/v0.3.0.md) for installation and update instructions.

## 0.2.9

- Reduce work for daylight track lighting and vehicle parts on desktop and handhelds. Reuse Metal render state and discard temporary depth data on Vita.
- Save both vibration levels for each player, including changes made from the pause menu.
- Align display settings across platforms and offer five UI styles. Fix the Modern HD name entry font and CLK-GTR label.
- Remove the redundant Back entry from the LAN menu.

See the [release notes](packaging/releases/v0.2.9.md) for installation and update instructions.

## 0.2.8

- Synchronize camera and vehicle interpolation across desktop and handheld builds when frame times vary.
- Improve high-refresh presentation on desktop and right-stick camera response on handhelds.
- Apply FXAA before the Modern HD HUD on Windows, Linux, macOS and Switch. Preserve the HUD when switching to the pause menu.
- Improve small HD glyphs and race presentation on Switch. Reduce drawing work on Vita at the starting grid and during races.

See the [release notes](packaging/releases/v0.2.8.md) for installation and update instructions.

## 0.2.7

- Smooth right-stick camera turns and the return to centre on Vita and Switch. Prevent small stick movements from toggling free look near the dead zone or reversing the camera as it passes the rear view.
- Apply the current camera angle after interpolating vehicle motion and respect camera limits near walls.
- Add a scripted camera test and a trace checker for both handhelds.

See the [release notes](packaging/releases/v0.2.7.md) for installation and update instructions.

## 0.2.6

- Smooth camera and vehicle motion on Vita and Switch while keeping physics at 64 Hz. Keep wheels, lights and shadows in sync with the car.
- Service pending race timers sooner and prevent an audio counter from wrapping during a nested interrupt.
- Restore the dark background behind the gear indicator in the Modern HD gauge.
- Submit Switch texture uploads during sound loading to reduce work on the first race frame.

See the [release notes](packaging/releases/v0.2.6.md) for installation and update instructions.

## 0.2.5

- Fix a Nintendo Switch startup failure in v0.2.4 that returned players to HOME before the first screen. Global destructors now share one exit handler, leaving room for the game workers to shut down safely.
- Rebuild all five platforms under the same version for the signed update feed.

See the [release notes](packaging/releases/v0.2.5.md) for Switch recovery instructions and downloads.

## 0.2.4

- Add five interface styles on PS Vita and Nintendo Switch under **Game Options → Display → UI Style**. Choose **Modern HD** for sharper menus, instruments, maps, radar and replay controls.
- Show platform-specific button prompts and controller diagrams in the modern styles. The controller screen now offers the modern driving preset alongside A, B and C.
- Preserve the previous filtering preference for existing handheld installations. New installations use Modern HD.

See the [release notes](packaging/releases/v0.2.4.md) for upgrade instructions and downloads.

## 0.2.3

- Add independent gamepad layout and starting camera options on all five platforms. Classic controls and the original camera remain the defaults.
- Add an optional HD interface on Windows, Linux and macOS, with sharper menus, race instruments, maps and replay controls. Button prompts follow the active keyboard or controller.
- Keep the HUD steady during race upscaling on supported desktop renderers, including MetalFX frame generation. Fix a brief glitch in the trophy animation when switching events at high refresh rates.
- Add optional Bilinear, Bicubic and FSR 1 race upscaling on Nintendo Switch with four quality settings and a native 720p HUD.

See the [release notes](packaging/releases/v0.2.3.md) for the new controls, settings and downloads.

## 0.2.2

- Restore controller vibration in races and in the controller setup preview on all five platforms.
- Send the game’s motor effects to each assigned desktop controller independently. Stop vibration when the window loses focus, the game stalls or the controller disconnects.
- Add HD rumble on Switch and support for a paired DualShock 3 or 4 on PS Vita and PlayStation TV.

See the [release notes](packaging/releases/v0.2.2.md) for controller compatibility and downloads.

## 0.2.1

See the [release notes](packaging/releases/v0.2.1.md) for disc requirements and installation instructions.

- Check disc compatibility before boot on all five platforms. Desktop builds can retry with another CUE or CHD without replacing the last working path. Console releases show progress while verifying a new BIN.
- Validate the source disc before generating game code in the desktop build scripts.

## 0.2.0

- The [release notes](packaging/releases/v0.2.0.md) cover installation and updates on Windows, Linux, macOS, PS Vita and Nintendo Switch.
- All five platforms share one version and a signed update feed. Open **Game Setup → Updates** to check for and install updates.
- The Apple Silicon build uses Metal, with MetalFX upscaling and optional frame generation on supported Macs. Windows includes GPU-dependent upscaling options.
- LAN 5 supports two to four players, with synchronized traffic and Hot Pursuit patrols. Use the same build on all devices.

## PC development history

The following results describe earlier development builds. Some comparisons used a reference renderer that is no longer available in the desktop release.

### December 13, 2026

#### Final checks after the shadow fixes

- Tested eight daytime and nighttime impacts. Signs fell on Dolphin Cove, Route Adonf and Celtic Ruins. The bus shelter broke apart on Durham Road. The tests recorded screenshots, positions and rotations.
- Fixed disappearing car shadows in motion. Shadows and tire marks now use a bounded depth offset to account for differences between the visible road and the collision surface. Before the bridge on Celtic Ruins, the largest brightness change under the car fell from 67.1 to 12.1 on a 0–255 scale. The reference run measured 13.8. These were separate runs over the same section.
- Redrawing a camera now clears depth and stencil within its viewport. Six two-camera tests matched the single draw pixel for pixel. Three additional split-screen races covered 1,185 frames near the Snowy Ridge tunnel. The road stayed visible. The original screenshot was insufficient to identify the cause of the earlier white flash.
- Fixed synchronization when reusing renderer jobs. Three more High Stakes races on Landstrasse reached results for both players. The cause of the earlier hang remains unknown. Closing a video preview now checks audio block references. The [queue and audio test](tools/check_pc_runtime.ps1) ran 120,000 jobs, including 240 deliberate exceptions.
- Retested all 131 combinations across ten tracks using `build/win-x64/nfs4.exe --renderer native`. Drivers finished all scheduled laps in 111 races. Arrests ended the other 20 pursuits. Tournament and series tests covered the selected stage. Each run included the first 60 results frames. All nine legacy pipeline counters stayed at zero across 21,893 intervals. Motion checks covered 109,491 framebuffer samples and 3,107 frame sequences.
- Two wet races on Dolphin Cove and six additional split-screen races brought the total to 139. The final series included every attempt. Reviewers checked every results screen and selected frame sequences.

#### Before the depth and shadow fixes

- Fixed brief bright streaks when raindrops reset on Dolphin Cove. Both line endpoints now use the same pixel grid as the previous drop position. With matching rain motion, the mean difference in frame-to-frame RGB changes against the reference fell from 0.193 to 0.026 by day and from 0.256 to 0.042 at night. Each comparison used 17 images of the area above the car with a fixed camera.
- All 131 combinations on ten tracks reached results on one native build. Drivers finished all scheduled laps in 110 races. The game ended 21 pursuits. Tournament and series tests covered one selected stage. All nine legacy counters stayed at zero for 15,036 intervals. The tests saved 2,192 frame sequences and covered two more wet races and six civilian-car runs on Dolphin Cove, including daytime and nighttime rain.
- The road turned white once before the Snowy Ridge tunnel in split screen. Ten additional passes did not reproduce it. One High Stakes run on Landstrasse stopped before results and was repeated in full.

#### Earlier checks that day

- Improved filtering on distant and angled surfaces. Samples stay within the texture and active palette, reducing color noise on fences, stands and transparent edges. Fixed dark spots in the centers of light halos on Route Adonf at night.
- Restored scrolling for two textures on Snowy Ridge and six on Dolphin Cove. The [scroll test](tools/check_texture_scroll.cpp) covers all 32 phases in both layout directions, wraparound and malformed input. The vertex format changed, so update `nfs4.exe` and `nfs4-renderer.dll` together.
- Across 40 fixed-camera comparisons at frame 135, mean RGB channel error fell from 3.57 to 2.96 out of 255. It improved in 39 cases. On wet daytime Dolphin Cove it rose from 2.83 to 2.90. At frame 160 the overall mean fell from 3.58 to 3.15. The method differed from the December 12 tests.
- Fifty runs covered 40 track variants, eight impacts, a split-screen pursuit and two laps on Raceway through the results screen. All nine legacy counters stayed at zero over 570 audit intervals.

### December 12, 2026

- The renderer now receives each track object's current position, rotation and scale. Signs rotate and fall after impact, and destructible objects break apart. Eight impacts on four tracks included two at night.
- Restored 16 depth-based palette levels, vertex lighting, fog, headlights and police lights. Beams and light halos now respect foreground depth. Fixed transparent texture edges.
- Tested 40 track variants, a split-screen pursuit and two laps on Raceway through results. Across 564 audit intervals the native renderer emitted no PS1 packets, ordering table writes or clears. At ten daylight starts the mean absolute RGB channel difference against the reference fell from 18.82 to 10.87 out of 255.
- The geometry and lighting interface changed. Keep the executable and `nfs4-renderer.dll` together when updating.

### December 5, 2026

- Fixed stretching in clouds and panoramas during camera movement, turns and tilt. Cloud position error on Landstrasse fell from a peak of 23.45 pixels to less than 0.001 pixels in a 320 × 240 frame. Tests covered Landstrasse at sunset and Route Adonf at night.
- Fixed terrain coordinate overflow that produced long streaks across roads and the sky. Tests covered 40 variants on ten tracks. The old build reproduced the issue on six tracks. The fixed build showed no streaks in the same sections.

### Earlier changes

- Light halos now keep the color and radius set by the game across frames.
- Fixed the McLaren F1 headlight housing showing through with headlights on or off.
- Removed vertical seams from continuous menu backgrounds.
- Added analog steering on the left stick and rear, side and diagonal views on the right stick.
- Doubled the distance at which cars and tracks switch detail levels. Added an [unlock setting](README.md#running) for all cars and tracks.
