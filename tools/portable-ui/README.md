# Handheld interface artwork

The Vita and Switch direct renderers use the same menu and HUD artwork as
the desktop renderer. The handheld diagrams and physical button names are
defined in `Handheld.cs`.

Run this from the repository root with the .NET 10 SDK after changing the
desktop artwork, HUD lookup tables or handheld diagrams.

```sh
dotnet run -c Release --project tools/portable-ui -- .
```

Keep the four generated files together in source control.

- `switch/font.a8.z` contains the 1216 × 1368 Switch coverage mask. Each 72 × 72 glyph has two texels of padding on every side.
- `vita/portable.rgba.z` contains the 1024 × 1024 RGBA sheet.
- `vita/portable_layout.hpp` maps glyphs, sprites and device-specific controls.
- `vita/portable_hud_layout.hpp` maps race descriptors to cells.

The handheld build scripts embed the required sheets in each executable. A single-file
update therefore carries the same artwork as a fresh installation. The map
uses a separate texture generated from the active track at runtime.

Run the host checks in `tools/check_portable_hud.cpp`,
`tools/check_portable_prompts.cpp` and `switch/display_check.cpp` with each
platform configuration. `switch/portable_ui_check.py` exercises the GLES
shaders and blending against the packed artwork.
