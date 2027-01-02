using RecompOne.Runtime.Hardware;
using Nfs4Port;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;

static void Check(bool condition, string message)
{
    if (!condition) throw new InvalidOperationException(message);
}

// Query writes interface.ini. Keep this test independent of the player's profile.
var cwd = Environment.CurrentDirectory;
var profile = Directory.CreateTempSubdirectory();
try
{
    Environment.CurrentDirectory = profile.FullName;
    var options = HostWindow.GraphicsOptions.Query(-1, 0);
    string[] styles = ["CLASSIC", "CLASSIC SMOOTH", "MODERN", "MODERN SMOOTH", "MODERN HD"];
    Check(options[0] == "UI STYLE|MODERN HD", "Display must start with UI Style");
    Check(options[^4].StartsWith("ANTIALIASING|") && options[^3].StartsWith("DRAW DISTANCE|") &&
          options[^2].StartsWith("FOG DISTANCE|") && options[^1].StartsWith("RIVAL MODELS|"),
          "Shared Race Graphics order");
    foreach (int step in new[] { 1, -1 })
    for (int i = 1; i <= styles.Length; ++i)
    {
        int next = (4 + step * i + styles.Length) % styles.Length;
        options = HostWindow.GraphicsOptions.Query(0, step);
        Check(options[0] == "UI STYLE|" + styles[next], "UI Style order or wrap");
        bool modern = next >= 2, smooth = next is 1 or 3 or 4;
        Check(GlCore.ModernInterface == modern && GlCore.SmoothInterface == smooth &&
              GlCore.HdInterface == (next == 4) && HudArt.Enabled == (next == 4), "Incorrect live UI style");
        ConfigManager.Load();
        var view = ConfigManager.View;
        Check(view.GetBool("ModernInterface", !modern) == modern &&
              view.GetBool(modern ? "SmoothInterface" : "ClassicSmoothInterface", !smooth) == smooth,
              "Style selection lost");
        if (modern) Check(view.GetBool("HdInterface", next != 4) == (next == 4), "HD setting lost");
        if (i == 1 && step == 1) Check(view.GetBool("HdInterface", true), "Classic changed HD preference");
    }
    var ram = new PSMemory();
    const uint front = 0x80115c11, race = 0x8011454c, presets = 0x80114504;
    const uint controllerItem = 0x80021900, iterator = controllerItem + 64, player = iterator + 32, scratch = player + 4;
    ram.WriteU32(controllerItem + 0x1c, iterator);
    ram.WriteU32(iterator + 4, front);
    ram.WriteU32(iterator + 16, player);
    ram.WriteU8(player, 1);
    ram.WriteU8(front + 1, 85);
    uint previous = ControllerSettings.FrontSlider(ram, controllerItem);
    ControllerSettings.FrontChanged(ram, previous);
    ControllerSettings.RaceChanged(ram, race - 4);
    Check(ConfigManager.View.GetInt("ShockEffects2", -1) == -1, "Captured an untouched slider");
    ram.WriteU8(front + 1, 0);
    ControllerSettings.FrontChanged(ram, previous);
    ram.WriteU32(race + 8, 127);
    ControllerSettings.RaceChanged(ram, race + 8);
    ram.WriteU32(race + 8, 128);
    ControllerSettings.RaceChanged(ram, race + 8);
    ConfigManager.Load();
    ConfigManager.View.SetInt("ShockImpact2", 128);
    for (uint i = 0; i < 4; ++i) ram.WriteU8(front + i, 85);
    ControllerSettings.Restore(ram);
    Check(ram.ReadU8(front) == 85 && ram.ReadU8(front + 1) == 0 &&
          ram.ReadU8(front + 2) == 127 && ram.ReadU8(front + 3) == 85, "Vibration levels after profile reload");
    ram.WriteU32(controllerItem + 4, 21);
    ram.WriteU32(iterator + 12, player);
    ram.WriteU32(iterator + 4, presets);
    ram.WriteU32(presets + 4, 2);
    Check(ControllerSettings.Step(ram, iterator, true) && ram.ReadU32(presets + 4) == 2, "C to M");
    ControllerSettings.PauseChoice(ram, controllerItem, scratch);
    Check(ram.ReadU16(scratch) == 'M', "Modern pause label");
    Check(ControllerSettings.Step(ram, iterator, true) && ram.ReadU32(presets + 4) == 0, "M to A");
    ControllerSettings.PauseChoice(ram, controllerItem, scratch);
    Check(ram.ReadU16(scratch) == 0 && !ControllerSettings.Step(ram, iterator, true), "Classic pause fallback");
    Console.WriteLine("Verified per-player vibration persistence and pause preset selection.");
    DrivingPadChecks.Run();
}
finally
{
    Environment.CurrentDirectory = cwd;
    profile.Delete(true);
}
Console.WriteLine("Verified classic and modern UI selection, independent filters and persistence.");

var atlas = Nfs4Port.MenuFont.Atlas;
int cell = atlas.CellSize, width = cell * atlas.Columns;
var image = atlas.Rasterize();
Check(image.Length == width * cell * atlas.Rows * 4, "Incorrect atlas size");
var indices = new HashSet<int>();
foreach (int space in new[] { 3, 6, 9 })
{
    foreach (char c in "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789?!:;.,-/+%$&()[]<>=")
    {
        int i = Nfs4Port.MenuFont.Index(c, space);
        Check(i >= 0 && i < atlas.Columns * atlas.Rows && indices.Add(i), $"Missing or duplicate {space}/{c}");
        int ink = 0;
        for (int y = 0; y < cell; y++)
        for (int x = 0; x < cell; x++)
        {
            int offset = (i / atlas.Columns * cell + y) * width + i % atlas.Columns * cell + x;
            int coverage = image[offset * 4 + 3];
            if (x < 2 || x >= cell - 2 || y < 2 || y >= cell - 2)
                Check(coverage == 0, "Ink leaked into an adjacent cell");
            ink += coverage;
        }
        Check(ink > 0, $"Empty {space}/{c}");
    }
    foreach (int invalid in new[] { -1, 0, 32, 127, 255, 65535 })
        Check(Nfs4Port.MenuFont.Index(invalid, space) == -1, "Unknown glyph should keep the bitmap path");
}
Check(Nfs4Port.MenuFont.Index('A', 4) == -1, "Unknown font should keep the bitmap path");
foreach (char c in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")
    Check(MenuFont.Index(c, 5) == MenuFont.Index(c, 3), $"Missing name entry glyph {c}");
int dash = MenuFont.Index('-', 6);
int dashPixel(int y) => image[4 * ((dash / atlas.Columns * cell + y) * width +
    dash % atlas.Columns * cell + cell / 2) + 3];
Check(dashPixel(cell / 6) > 200 && dashPixel(cell / 2) == 0 && dashPixel(cell * 5 / 6) == 0,
    "The CLK-GTR hyphen must occupy only one of the three sprite rows");
Console.WriteLine($"Verified {indices.Count} letter, digit and punctuation cells, atlas padding and bitmap fallback.");

static void CheckArtwork(GlyphAtlas art, int count)
{
    var pixels = art.Rasterize();
    int size = art.CellSize, stride = size * art.Columns;
    Check(pixels.Length == stride * size * art.Rows * 4, "Bad sprite atlas size");
    for (int i = 0; i < count; i++)
    {
        int offset = size * (i % art.Columns + i / art.Columns * stride);
        bool visible = false;
        for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
        {
            int j = 4 * (offset + y * stride + x);
            byte a = pixels[j + 3];
            Check(pixels[j] <= a && pixels[j + 1] <= a && pixels[j + 2] <= a, "Bad premultiplied color");
            if (x < 2 || y < 2 || x >= size - 2 || y >= size - 2) Check(a == 0, "Bad sprite gutter");
            visible |= a > 0;
        }
        Check(visible, $"Empty HUD cell {i}");
    }
}

CheckArtwork(HudArt.Atlas, 36);
CheckArtwork(HudLabels.Atlas, 38);
CheckArtwork(HudDial.Atlas, 1);
var memory = new PSMemory();

static uint Define(PSMemory ram, int id, int w, int h)
{
    uint address = HudArt.Templates + 20u * (uint)id;
    uint key = 0x1e820000 + (uint)id;
    ram.WriteU32(address, key);
    ram.WriteU16(address + 16, (ushort)w);
    ram.WriteU16(address + 18, (ushort)h);
    return key;
}

for (int i = 0; i < 10; i++)
{
    uint key = Define(memory, 44 + i, 18, 14);
    PrimFlags speed = default, place = default, timer = default;
    HudArt.Apply(ref speed, HudArt.Template(HudArt.Templates + 20u * (44u + (uint)i)));
    HudArt.Element(memory, 37, key, 18, 14, ref place);
    Check(speed.Atlas == HudArt.Atlas && speed.Cell == i && place.Cell == i && place.Atlas == speed.Atlas,
        $"Speed and position digit {i}");
    memory.WriteU32(0x80111f34 + 4u * (uint)i, key);
    HudArt.Element(memory, 12, key, 10, 9, ref timer);
    Check(timer.FontGlyph && timer.Atlas == MenuFont.Atlas && timer.Cell == MenuFont.Index('0' + i, 3),
        $"Timer digit {i}");
}
foreach (int id in Enumerable.Range(132, 36).Concat(new[] { 72, 73 }))
{
    PrimFlags label = default;
    HudArt.Apply(ref label, id);
    Check(label.Atlas == HudLabels.Atlas && label.Cell == HudLabels.Index(id), $"Caption {id}");
}
foreach (int id in Enumerable.Range(26, 10))
{
    int slot = id < 28 ? id + 23 : id + 13;
    PrimFlags sprite = default;
    HudArt.Element(memory, (uint)slot, Define(memory, id, 13, 5), 13, 5, ref sprite);
    Check(sprite.Atlas == HudArt.Atlas, $"Instrument {id}");
}
foreach (var (slot, id) in new (uint, int)[] {
    (0,77), (4,106), (5,125), (7,125), (9,125), (11,125), (51,108), (52,109), (52,110),
    (53,63), (54,0), (55,111), (56,114), (56,117), (57,3), (57,13), (67,21), (70,25)
})
{
    PrimFlags copied = default, expected = default;
    HudArt.Apply(ref expected, id);
    HudArt.Element(memory, slot, Define(memory, id, 7, 7), 7, 7, ref copied);
    Check(copied.Atlas != null && copied.Atlas == expected.Atlas && copied.Cell == expected.Cell,
        $"Copied sprite {slot} from template {id}");
}
PrimFlags unknown = default;
HudArt.Element(memory, 37, 0xfee82234, 18, 14, ref unknown);
Check(unknown.Atlas == null && HudArt.Template(HudArt.Templates + 1) < 0, "Unexpected HUD match");

// A reused RAM address must not leave the previous course on screen.
const uint gp = 0x800b0000, road = 0x80020000, shape = HudArt.Templates + 20 * 120;
Define(memory, 120, 48, 48);
Check(!HudMap.TryGet(memory, gp, shape, out _), "Missing course should retain the game texture");
memory.WriteU32(0x8013dab4, road);
memory.WriteU32(0x8013dabc, 4);
memory.WriteU32(gp + 0x1418, 100);
memory.WriteU32(gp + 0x141c, 100);
memory.WriteU32(gp + 0x13ec, 65536);
memory.WriteU32(road + 32, 300);
memory.WriteU32(road + 64, 300);
memory.WriteU32(road + 72, 300);
memory.WriteU32(road + 104, 300);
Check(HudMap.TryGet(memory, gp, shape, out var route), "Projected course missing");
CheckArtwork(route, 1);
Check(HudMap.TryGet(memory, gp, shape, out var same) && ReferenceEquals(same, route), "Route cache miss");
memory.WriteU32(road + 104, 280);
Check(HudMap.TryGet(memory, gp, shape, out var other) && !ReferenceEquals(other, route), "Stale route");
Console.WriteLine("Verified HUD artwork, live template selection, captions and course cache.");

foreach (int id in Enumerable.Range(54, 6))
{
    PrimFlags field = default;
    HudArt.Element(memory, 39, Define(memory, id, 13, 10), 13, 10, ref field);
    Check(field.Atlas == HudArt.Atlas && field.Cell == id - 53, $"Field size {id - 53}");
}
var start = HudMap.Rasterize([new(20, 20), new(23, 20), new(23, 23), new(20, 23), new(17, 23), new(17, 20)]);
int side = (int)Math.Sqrt(start.Length / 4);
int MapByte(int x, int y) => start[4 * ((y * ((side - 4) / 48) + 2) * side + x * ((side - 4) / 48) + 2)];
Check(MapByte(20, 18) > 180 && MapByte(20, 15) < 40, "Start line orientation or length");
Console.WriteLine("Verified race position totals and timing line.");

PromptInputChecks.Run();
PromptTextChecks.Run();
MenuArtChecks.Run();
RadarChecks.Run();
RaceCameraChecks.Run();
RaceControlsChecks.Run();
Check(ButtonPrompts.MenuButton(12) == Controller.Cross && ButtonPrompts.MenuButton(53) == Controller.Circle &&
    ButtonPrompts.MenuButton(55) == Controller.Square && ButtonPrompts.MenuButton(30) == 0,
    "Front-end help dictionary");
Check(ButtonPrompts.RaceButton(168) == Controller.Triangle && ButtonPrompts.RaceButton(169) == Controller.Circle &&
    ButtonPrompts.RaceButton(170) == Controller.Square && ButtonPrompts.RaceButton(174) == Controller.Up &&
    ButtonPrompts.RaceButton(171) == 0 && ButtonPrompts.RaceButton(167) == 0, "Radio and replay symbols");

foreach (var family in Enum.GetValues<PromptFamily>())
{
    string[] labels = family switch
    {
        PromptFamily.Keyboard => ["ENTER", "BACK", "SPACE", "ESC", "UP", "DOWN", "LEFT", "RIGHT", "S", "7", ";", ""],
        PromptFamily.PlayStation => ["CROSS", "CIRCLE", "TRIANGLE", "SQUARE", "L1", "R2", "OPT"],
        PromptFamily.Nintendo => ["A", "B", "X", "Y", "+", "-", "ZL", "ZR"],
        _ => ["A", "B", "X", "Y", "MENU", "VIEW", "LB", "RT"]
    };
    foreach (string label in labels)
    {
        var key = new InputPrompt(family, label);
        var art = PromptArt.For(key);
        Check(art.AlwaysVisible && ReferenceEquals(art, PromptArt.For(key)), "Prompt cache or filter");
        CheckArtwork(art, 1);
        if (ButtonPrompts.Compact(key) != key) CheckArtwork(PromptArt.For(ButtonPrompts.Compact(key)), 1);
    }
}
const uint help = 0x80150000;
memory.WriteU32(ButtonPrompts.HelpShapes, help);
var vertices = new HleVertex[4];
foreach (uint pointer in new[] { help + 53 * 32, help + 53 * 32 + 1, help + 30 * 32, help - 32 })
{
    PrimFlags icon = new() { Textured = true };
    vertices[0].X = vertices[2].X = 14;
    vertices[1].X = vertices[3].X = 26;
    vertices[0].Y = vertices[1].Y = 215;
    vertices[2].Y = vertices[3].Y = 223;
    ButtonPrompts.Menu(memory, pointer, vertices, ref icon);
    Check((icon.Atlas != null) == (pointer == help + 53 * 32), "Unrelated shape replaced");
    Check(vertices[0].X >= 0 && vertices[1].X <= 27, "Legend overlaps help text");
}
Console.WriteLine("Verified device-specific help, race prompts and filter-independent artwork.");

for (int preset = 0; preset < 3; preset++)
{
    ushort[] controls = [Controller.L1, Controller.L2, Controller.R1, Controller.R2,
        Controller.Up, Controller.Left, Controller.Down, Controller.Right, Controller.Select, Controller.Start,
        Controller.Triangle, Controller.Circle, preset == 1 ? Controller.Cross : Controller.Square,
        preset == 1 ? Controller.Square : Controller.Cross];
    for (uint line = 0; line < controls.Length; line++)
        Check(ButtonPrompts.GuideButton(line, preset) == controls[line] &&
            ButtonPrompts.GuideButton(line + 14, preset) == controls[line], "Controller preset mismatch");
    Check(ButtonPrompts.GuideButton(29, preset) == Controller.Select &&
        ButtonPrompts.GuideButton(30, preset) == Controller.Start &&
        ButtonPrompts.GuideButton(34, preset) == 0, "Controller diagram action");
}
foreach (var family in Enum.GetValues<PromptFamily>())
{
    var view = ControllerArt.For(family);
    Check(view.AlwaysVisible && ReferenceEquals(view, ControllerArt.For(family)), "Controller image cache");
    CheckArtwork(view, 1);
    var bounds = ControllerArt.Bounds(family);
    Check(bounds.X > 200 && bounds.X + bounds.W < 512 && bounds.Y + bounds.H < 128, "Device bounds");
}

const uint screen = 0x80011000, item = 0x80011400;
memory.WriteU8(screen + 0x6e, 4);
memory.WriteU8(screen + 0x6d, 1);
uint entries = ButtonPrompts.Layouts + 10 * 32;
byte[] actions = [15,14,17,16,18,255,19,21,22,23,24,255,25,26,27];
var occupied = new HashSet<(int, int)>();
for (uint i = 0; i < actions.Length; i++)
{
    memory.WriteU8(entries + 2 * i + 1, actions[i]);
    ButtonPrompts.GuideCaption(memory, item, screen, i);
    if (actions[i] == 255)
        Check(memory.ReadU16(item) == 156, "Multiline caption failed to join");
    else
    {
        var (x, y) = ButtonPrompts.Row(actions[i]);
        Check(occupied.Add((x,y)) && x != 0 && memory.ReadU16(item) == x + 24 &&
            memory.ReadU16(item + 2) == y - 3, "Misaligned or overlapping controls");
    }
    ButtonPrompts.CaptionEnd(81, 73);
}

memory.WriteU8(screen + 0x6e, 5);
for (uint i = 0; i < 3; i++)
{
    memory.WriteU8(ButtonPrompts.Layouts + 13 * 32 + 2 * i + 1, (byte)(i == 0 ? 31 : 255));
    ButtonPrompts.GuideCaption(memory, item, screen, i);
    Check(memory.ReadU16(item) == 66 && memory.ReadU16(item + 2) == 147 + i * 12, "Analog stack");
}
GlCore.ModernInterface = false;
memory.WriteU16(item, 354);
memory.WriteU16(item + 2, 148);
ButtonPrompts.GuideCaption(memory, item, screen, 0);
Check(memory.ReadU16(item) == 354 && memory.ReadU16(item + 2) == 148, "Classic captions moved");
var original = new PrimFlags { Textured = true };
var rect = new HleRect { X = 11, W = 9, H = 6, R = 128, G = 128 };
Check(!ButtonPrompts.Race(170, ref original, ref rect) && original.Atlas == null &&
    rect.X == 11 && rect.W == 9 && rect.B == 0, "Classic replay changed");
var before = vertices.ToArray();
ButtonPrompts.Menu(memory, help + 53 * 32, vertices, ref original);
Check(original.Atlas == null && vertices.SequenceEqual(before), "Classic help changed");
GlCore.ModernInterface = true;
Console.WriteLine("Verified static controller views, key positions and classic UI fallback.");
