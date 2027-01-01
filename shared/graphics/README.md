# Shared rendering rules

This directory contains the C++17 rules used by both race renderers. All headers depend only on the standard library and each other. The Windows renderer exports the existing DLL entry points. The Vita build compiles the same rules into its ARM executable. There is no new runtime dispatch table or intermediate command buffer.

## Frame timing

`frame_timing.hpp` supplies the simulation rate, bounded phase adjustment, interpolation fractions and recovery rules. Switch and Vita compile it directly. Windows and macOS compile its scalar expressions into the managed runtime through `emit_surface_rules.py`. No cross-language call or allocation is needed to choose a display time.

* `FrameSchedule` consumes every published scene in a queue. It keeps an integer remainder and writes up to eight fractions to caller-owned storage. Each composed frame uses one fraction for its camera and transforms. Presentation deadlines stay in the host's clock domain.
* `FramePhase` consumes tick counts when the display drives sampling and an intervening simulation tick may have no recorded scene. `presentation_clock.hpp` selects and caches the actual pair of ticks once per frame. A sparse vehicle or secondary camera searches its own history for the same instant if either endpoint differs. A camera cut bypasses stale samples. Live right-stick input stays outside the simulation history.

Run `python tools/check_frame_timing.py path/to/RecompOne.Runtime.dll` with .NET 10 and a C++17 compiler on the test host. It checks cadence against absolute tick counts, compares cached and independent history lookups, and compares binary timing traces from the built runtime and native headers. A trace comparison does not measure device performance or swap latency.

## Ownership

- `scene_view.hpp` owns per-camera data, the projection and the packed visibility record shared with gameplay. The caller first reads the camera, then calls `begin`, copies each live object with `add_object` and finishes collection before submission. World and vehicle translations use different units.
- `scene_passes.hpp` traverses visible geometry for early lighting, inline submission and optional worker recording. It selects the same ground LOD and scenery for all three. `prepare_world` applies the line bias and supplies immutable ranges to its caller. `ScenePasses` draws opaque batches immediately and stably orders transparent batches after the vehicle reflection pass. The job path stores ranges in `WorldPlan` only when enabled.
- `track_geometry.hpp` owns decoded chunk and object types, visibility flags, level-of-detail decisions, camera transforms and object animation. The view copies the axes of breakable objects with `orient_object` before the source matrix can be reused.
- `mesh_batches.hpp` builds atlas coordinates, groups compatible faces, aligns index ranges and expands animation phases at load time. The caller supplies the vertex type and a packing function. The GL path adds a tile rectangle and a scroll ID. The GXM path uses its compact vertex format.
- `surface_rules.hpp` contains the scalar decisions for livery and damage overlays, plate UVs, environment maps, inner liners and shadow depth. A shifted skin takes precedence over plate coordinates even when the shift is zero. The PC projector recesses the scratch copy of a liner while the Vita adjusts the resident mesh. Both apply contact bias to the depth after ground bias, only for contact shadows.

- `track_lighting.hpp` computes lamp projections, palette selection, fog and daylight for a view. The game supplies the memory reader, vertex fields and lighting registers. Each view, including a mirror, must capture its own lamp state.
- `scene_scroll.hpp` indexes the animation records during level loading. The loaded track owns a vector of windows. ID zero means static UVs. Each view records a row for each window before the game can advance the next tick. The desktop shader uses packed offsets. GXM selects a resident phase. Neither needs an atlas upload per animation tick.
- `vehicle_presentation.hpp` starts a fresh pose for the first submitted part of every vehicle and camera. `prepare<true>` collects a resident transform. `prepare<false>` reads only the transforms needed by the desktop face projector. Slots 3 and 5 select the liner and arch corrections. Slots 47 through 56 use the wheel contact solution, depth slope and clip plane. Other parts keep their authored depth. A false return from `present` means the transform did not move. Depth and clipping may still have changed.
- `wheel_contact.hpp` and `wheel_depth.hpp` operate on visual transforms. The simulation and the sprung body are read-only. The current game adapter is `vita/vehicle_source.hpp`. Both builds use it. It delegates matrix reads to the existing scalar or ARM NEON implementation.

The shared code understands this game's memory layout. It does not create GPU resources, own the game memory, start threads, present frames, or depend on a windowing API. The game adapter in `vita/race_scene_render.hpp` still owns game hooks, model collection, scene replacement and scheduling. The accelerated lighting cache for resident buffers lives in `vita/resident_lighting.hpp`. GPU submission, shaders, fences and display remain backend responsibilities.

## Effects and interface

- `pause_input.hpp` supplies the pause menu state machine. The PC compiles the generated C# version. Vita uses the header directly. Sample directions on the display clock and consume them in menu logic. Reset the state on entry and exit. Slider steps follow the 15 visible cells.
- Both renderers expand the small static train panels before upload. The desktop atlas stores the expanded extent for shader clamping and premultiplies fractional coverage. GXM uses straight alpha.

- `effect_rules.hpp` selects horizon endpoints, dome shading, halo and ring parameters, lamp depth and bias, weather streaks, splash intensity, smoke and spark blends, visibility and skid palettes. GXM stores reciprocal depth. OpenGL stores the depth and bias separately. The adapter must save and restore the active light across nested game calls. Mirror views capture their own lights. Preserve the final particle's register side effects even when using a faster projection.
- `ui_rules.hpp` selects the two video panels, glyph rows, reflected glyph positions, map and radar mirroring, tachometer needle, menu skin variant and preview reflection coordinates. All calculations use logical coordinates before screen fitting. Loading and results reuse these drawing primitives. Screen transitions and prefetch scheduling still belong to the game adapters.
- `ui_sampling.hpp` selects the half-texel correction for axis-aligned interface shapes. OpenGL tests projected triangles and adjusts the sample bounds. The Vita corrects the original quad before splitting it. Leave inclusive spans alone. Mirrored texture coordinates reverse the sign.

## Track preparation and graphics resources

`track_builder.hpp` takes a decoded track, a read-only view of game memory and inline conversion and publishing functions. It binds texture pages, lines, horizon tiles, scroll windows and depth grades, then emits meshes in stable order. `TrackLayout` selects shader scrolling or resident phases and optional panel expansion. The game adapter retires the old scene only after successful upload. The staging mesh and any input references expire on return.

`scene_atlas.hpp` and `atlas_layout.hpp` manage shelf packing, texture ownership and scratch storage. A cache belongs to one loaded track with immutable palette rows. Its key includes the pass, blend, window and expansion mode. A cache miss performs one ordered lookup and creates a tile in place. The scalar decoder samples each interior pixel once and replicates the gutter. Consecutive identical palettes reuse the decoded tile. The destination still receives every required palette upload. The PC uses one 4 by 4 palette grid and the Vita separate textures with base-grade fallback. A driver consumes any borrowed pixels before returning from upload. Each atlas has a single writer. Finish outstanding work and retire GPU readers before destroying a scene.

`preview_material.hpp` derives a triangle's texture rectangle, palette, blend and number of passes from byte UVs. The GXM material warm-up and draw paths must agree on this key, including the 64-texel reflection window. The first face establishes the render target and scissor. Later faces may reuse this state while the target, clip and draw mode still match. Any unsupported case uses the general drawing path.

## View and batch lifetimes

The desktop emitters and Vita share `CommandRules` from `command_rules.hpp`. Check the owner, depth mode, decal mode, clip rectangle and capacity before sharing a vertex stream. Individual backends also check their target, attachments and material bindings. Sharing storage preserves every draw boundary that affects depth, coverage, stencil or blending. When adding a range field, update the C# record, `macos/MetalPass.hpp` and the single-draw and grouped tests together.

OpenGL and Metal consume the same ordered car ranges. Each range ends at an exclusive vertex index. The managed arrays stay pinned through encoding. Metal copies vertices once and passes each material window independently. GXM uses resident car vertices and borrows constant tint prefixes within one view. Larger draws allocate new storage. Invalidate the auxiliary stream on every vertex program switch and at scene start.

Desktop visibility transfers have a single owner on the presentation thread. A request owns 25 RGB5 words until completion. The game publishes those words with a separate padding word. The Vita samples the displayed surface directly at the original half-texel positions. Capture movement separately from display timing.

A camera owns its object poses. A submitted batch may borrow axes from those poses, a clip plane from a car and geometry from the loaded track. Keep all three alive through `flush`. Never append objects after publishing a view, and wait for its worker before recycling the camera or releasing the track. A recorded plan is single-use. Its generation and projection dimensions must match, otherwise encode again. The independent Vita simulation consumes immutable lighting and material snapshots. It does not start an extra world job.

The desktop backend supplies palette parameters and shader scroll offsets. The Vita backend selects resident phases and palette pages. The PC game still projects individual car faces in C# and submits them through the managed renderer. GXM uses resident car meshes. These adapters share the pose, wheel contact and material rules. The indexed world command comparison does not cover managed vehicle faces.

## Managed code generation

The PC face collector runs in C#. The MSBuild import `managed_rules.targets` invokes `tools/emit_surface_rules.py` for both the game and its runtime. The runtime receives the texture sampling methods in its own namespace. Keep scalar methods in the common C++ and C# subset. The generator changes declarations only. There is no per-element managed-to-native call. Keep the build inputs, generator header list and compiled equivalence cases in sync when adding a header.

## Adding a target

Use the same per-view lighting and material IDs, the existing game reader or an equivalent adapter, and the same part sequence. Keep texture residency, vertex packing, clip-space conventions, shader compilation and frame fences in the target backend. A future Metal or Switch backend can use the headers without importing the current video drivers. A new port still needs its own SDK integration and device measurements.

## Regression checks

Run from the repository root with assertions enabled.

```sh
c++ -std=c++17 -O2 tools/check_scene_atlas.cpp -o check-atlas
c++ -std=c++17 -O2 tools/check_scene_pipeline.cpp -o check-scene
c++ -std=c++17 -O2 tools/check_scene_passes.cpp -o check-passes
c++ -std=c++17 -O2 -fno-access-control -DNFS4_DIRECT_DRAWS -Ivita tools/check_car_materials.cpp vita/scene_geometry.cpp vita/scene_meshes.cpp vita/memory.cpp -o check-cars
c++ -std=c++17 -O2 tools/check_shared_graphics.cpp -o check-shared
c++ -std=c++17 -O2 -Ivita -DNFS4_DESKTOP_MESH tools/check_texture_scroll.cpp -o check-scroll
c++ -std=c++17 -O2 -Ivita -DNFS4_DESKTOP_MESH tools/check_wheel_contact.cpp vita/scene_meshes.cpp vita/scene_geometry.cpp -o check-contact
c++ -std=c++17 -O2 -Ivita -DNFS4_DESKTOP_MESH tools/check_wheel_depth.cpp vita/scene_meshes.cpp vita/scene_geometry.cpp -o check-depth
c++ -std=c++17 -O2 -Ivita tools/check_vita_graphics.cpp vita/memory.cpp -o check-graphics
./check-atlas && ./check-scene && ./check-passes && ./check-cars && ./check-shared && ./check-scroll && ./check-contact && ./check-depth && ./check-graphics
```

The desktop build checks adapter calls after generation. On a native host it also compares the compiled rules and the pause input sequence, then checks the result of the build. Run `python tools/check_surface_equivalence.py --adapters-only` for a fast check of consumers. An intentional backend exception belongs in the named exception list with a reason. The check rejects stale exceptions.

Compare the compiled managed methods with the header on a little-endian host. Pass the assembly produced by the same build as the tested PC executable. Keep its matching RecompOne.Runtime.dll in the same directory. This checks for stale generated code too. Use `--cxx` to select the host GCC or Clang driver.

```sh
python tools/check_surface_equivalence.py bin/Release/net10.0/win-x64/nfs4.dll
```

Use two desktop libraries with the same scene ABI to compare every track variant in a local game image.

```sh
python tools/check_scene_equivalence.py game.bin previous/nfs4-renderer.dll current/nfs4-renderer.dll --report scenes.json
```

The comparison covers vertices, indices, the fallback texture atlas and four directions from each chunk. It hashes the ordered draw calls, matrices, depth and palette parameters, vertex colors and two synthetic poses of the first loaded object. The two camera slots alternate daylight fog and night lighting. It does not exercise game-linked VRAM or GPU rasterization.

On the PC, run `nfs4.exe` and confirm that the log contains `[Renderer] native`. Compare identical settings and input on Dolphin Cove (six animated materials) and Route Adonf (body motion, lighting and occlusion). On the Vita, verify the running executable hash and collect a full lap through results. Check the display intervals, missed refreshes, frame trace errors and direct rendering counters. Record motion in a separate pass so framebuffer reads do not distort performance measurements.

For stock McLaren F1 comparisons select catalog entry 13 (model 15) and leave upgrade overrides unset. This includes `MATRIX_KIT` in the PC audit mod and `--impact-upgrades` on Vita. Check the wing and supports from the rear and the side. The game selects slots 8 and 9 before either renderer runs. Forcing all upgrade bits sets the race mask's 0x04 bit and suppresses both parts, so label that run separately as a synthetic test.
