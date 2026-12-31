using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class ButtonPrompts
{
    // The same UVs are used by unrelated menus. Identify the descriptor in
    // the live help table, which is relocated when the front end reloads.
    internal const uint HelpShapes = 0x80052ef4;
    internal static ushort MenuButton(int shape) => shape switch
    {
        12 => Controller.Cross,
        13 or 53 => Controller.Circle,
        14 or 55 => Controller.Square,
        15 => Controller.Triangle,
        16 => Controller.Start,
        22 => Controller.L1, 23 => Controller.L2,
        24 => Controller.R1, 25 => Controller.R2,
        26 => Controller.Up, 27 => Controller.Down,
        28 => Controller.Left, 29 => Controller.Right,
        _ => 0
    };

    internal static ushort RaceButton(int template) => template switch
    {
        168 => Controller.Triangle, // Spike belt
        169 => Controller.Circle,   // Road block
        170 => Controller.Square,   // Backup, replay controls
        174 => Controller.Up,       // Siren
        _ => 0
    };

    // The controller screen selects one of three layouts for each pad type.
    // Its caption table contains (text descriptor, leader) pairs. A leader
    // of -1 continues the previous label, for example CAMERAS / DISPLAY OFF.
    internal const uint GuideLines = 0x80052594;
    internal const uint Layouts = 0x80052b74;
    // A and C accelerate with Cross. B swaps the two face buttons, but
    // reuses the same leaders with different caption coordinates.
    internal static ushort GuideButton(uint line, int preset) => line switch
    {
        0 or 14 => Controller.L1, 1 or 15 => Controller.L2,
        2 or 16 => Controller.R1, 3 or 17 => Controller.R2,
        4 or 18 => Controller.Up, 5 or 19 => Controller.Left,
        6 or 20 => Controller.Down, 7 or 21 => Controller.Right,
        8 or 22 or 29 => Controller.Select, 9 or 23 or 30 => Controller.Start,
        10 or 24 => Controller.Triangle, 11 or 25 => Controller.Circle,
        12 or 26 => preset == 1 ? Controller.Cross : Controller.Square,
        13 or 27 or 28 => preset == 1 ? Controller.Square : Controller.Cross,
        _ => 0
    };

    internal static bool ModernGuide(IMemory memory, uint screen) =>
        GlCore.ModernInterface && memory.ReadU8(screen + 0x6e) is >= 3 and <= 5;

    // Reuse the game's A caption layout when drawing the independent
    // driving preset. The saved keyboard and original pad settings stay intact.
    internal static bool DrivingGuide => GlCore.ModernInterface && InputPrompts.ModernPadActive;

    internal static InputPrompt GuidePrompt(uint line, byte preset)
    {
        if (DrivingGuide)
        {
            DriveAction? action = line switch
            {
                0 or 14 => DriveAction.PoliceMenu, 1 or 15 => DriveAction.LookBehind,
                2 or 16 => DriveAction.ShiftUp, 3 or 17 => DriveAction.ShiftDown,
                10 or 24 => DriveAction.Camera, 11 or 25 => DriveAction.Handbrake,
                12 or 26 => DriveAction.Brake, 13 or 27 or 28 => DriveAction.Accelerate,
                _ => null
            };
            if (action.HasValue) return InputPrompts.Driving(action.Value);
        }
        return line is 31 or 32 or 33
            ? InputPrompts.Stick(line == 33)
            : InputPrompts.Get(GuideButton(line, preset), false);
    }

    // Driving actions on the left, auxiliary controls on the right. Each
    // binding shares its row with the corresponding original caption.
    internal static (int X, int Y) Row(uint line) => line switch
    {
        13 or 27 or 28 => (42, 134), 12 or 26 => (42, 148),
        5 or 19 or 31 => (42, 162), 7 or 21 or 32 => (42, 176),
        11 or 25 => (42, 190), 10 or 24 => (42, 204),
        1 or 15 => (292, 134), 3 or 17 or 33 => (292, 148),
        0 or 14 => (292, 162), 2 or 16 => (292, 176),
        4 or 18 => (292, 190), 8 or 22 or 29 => (292, 204),
        9 or 23 or 30 => (292, 218),
        _ => default
    };

    [ThreadStatic] private static int captionEnd;

    internal static void GuideCaption(IMemory memory, uint item, uint screen, uint index)
    {
        if (!ModernGuide(memory, screen) || index >= 16) return;
        uint layout = 3u * (memory.ReadU8(screen + 0x6e) - 1u) + (DrivingGuide ? 0u : memory.ReadU8(screen + 0x6d));
        uint entry = Layouts + layout * 32 + index * 2 + 1;
        uint part = 0;
        while (index > 0 && memory.ReadU8(entry) == 255)
        {
            part++;
            entry -= 2;
            index--;
        }
        byte line = memory.ReadU8(entry);
        var (x, y) = Row(line);
        if (x == 0) return;
        // In analog configuration B, the left stick has three actions.
        // Stack the three captions around the shared stick icon.
        bool stack = layout == 13 && line == 31;
        if (stack) y += ((int)part - 1) * 12;
        memory.WriteU16(item, (ushort)(part != 0 && !stack ? captionEnd : x + 24));
        memory.WriteU16(item + 2, (ushort)(y - 3));
        memory.WriteU16(item + 6, 0);
    }

    // Use the game's own measured pen position, including inter-letter spacing.
    internal static void CaptionEnd(uint x, uint width) => captionEnd = (int)(x + width + 2);

    internal static void Menu(IMemory memory, uint address, Span<HleVertex> v, ref PrimFlags material)
    {
        if (!GlCore.ModernInterface) return;
        uint table = memory.ReadU32(HelpShapes), offset = address - table;
        if (table == 0 || offset >= 59 * 32 || offset % 32 != 0) return;
        int id = (int)(offset / 32);
        ushort action = MenuButton(id);
        if (action == 0) return;

        var key = InputPrompts.Get(action);
        int x = (int)v[0].X, y = (int)v[0].Y;
        int w = (int)v[1].X - x, h = (int)v[2].Y - y;
        if (w <= 0 || h <= 0) return;
        if (id is >= 26 and <= 29)
        {
            // A pair of small triangles occupies one help row. Give each
            // direction its own key, using the space to the left of the dash.
            x -= id switch { 26 => 14, 27 => 0, 28 => 10, _ => 5 };
            y += id switch { 26 => 1, 27 => -5, _ => 0 };
            w = 14;
            h = 9;
        }
        else
        {
            int height = id == 16 ? 10 : Math.Min(h, 11);
            int width = Math.Min(PromptArt.Width(key, height), id switch
            {
                53 => 25, 55 => 13, >= 22 and <= 25 => w, _ => 35
            });
            // Keep secondary legends inside the original space between words.
            x += width > w ? w - width : (w - width) / 2;
            y += (h - height) / 2;
            w = width;
            h = height;
        }
        v[0].X = v[2].X = x;
        v[1].X = v[3].X = x + w;
        v[0].Y = v[1].Y = y;
        v[2].Y = v[3].Y = y + h;
        // The source tint is bright yellow in the help panel and teal in
        // the footer. It would erase the blue and red on face buttons.
        if (PromptArt.Face(key))
            foreach (ref var vertex in v)
                vertex.R = vertex.G = vertex.B = Intensity(vertex.R, vertex.G, vertex.B);
        material.Atlas = PromptArt.For(key);
        material.Cell = 0;
    }

    private static byte Intensity(byte r, byte g, byte b) => Math.Min((byte)128, Math.Max(r, Math.Max(g, b)));

    internal static void Tint(InputPrompt key, ref HleRect rect)
    {
        if (PromptArt.Face(key)) rect.R = rect.G = rect.B = Intensity(rect.R, rect.G, rect.B);
    }

    internal static bool Race(int template, ref PrimFlags material, ref HleRect rect, bool radio = false)
    {
        if (!GlCore.ModernInterface) return false;
        ushort action = RaceButton(template);
        if (action == 0) return false;
        // Backup shares a sprite with replay help. Only the active police
        // menu uses the driving layout for these three commands.
        var key = radio && InputPrompts.ModernPadActive && template is >= 168 and <= 170
            ? InputPrompts.Driving(template switch
            {
                168 => DriveAction.Camera, 169 => DriveAction.Handbrake, _ => DriveAction.ShiftDown
            })
            : InputPrompts.Get(action, false);
        // Race captions use square pixels. Center the key inside the 9x6
        // advance and avoid inheriting the yellow replay text on the button.
        Tint(key, ref rect);
        if (rect.W == 9 && rect.H == 6)
        {
            rect.X++;
            rect.W = 7;
        }
        material.Atlas = PromptArt.For(Compact(key));
        material.Cell = 0;
        return true;
    }

    // Inline hints have the advance of a single letter, as do radio captions.
    internal static InputPrompt Compact(InputPrompt key) => key.Family != PromptFamily.Keyboard ? key :
        key.Label switch
        {
            "SPACE" => key with { Label = "SPACEBAR" },
            "ENTER" => key with { Label = "RETURN" },
            "BACK" => key with { Label = "DELETELEFT" },
            _ => key
        };
}
