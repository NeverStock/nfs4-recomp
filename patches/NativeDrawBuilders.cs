using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using RecompOne.Runtime.Sdk;

namespace Nfs4Port;

internal enum HudMirror { None, Image, Map }

internal static class NativeDrawBuilders
{
    private const uint CurrentLayer = 0x1f800000;
    // The generated overlays also feed the handheld translator. Fold the
    // alternate packet builders out of the desktop assemblies at compile time.
    public const bool Active = true;

    public static void CheckFrameBackend()
    {
        if (!Gpu.AcceptsNativeDraws)
            throw new InvalidOperationException("The selected display backend cannot render native draw commands.");
    }

    private static void Queue(IMemory memory, in NativeDraw draw, uint layerIndex = 0)
    {
        if (!NativeHudViews.TryRecord(draw))
            LibGpu.QueueNativeDraw(memory, memory.ReadU32(CurrentLayer) + layerIndex * 4, draw);
    }

    private static int Coordinate(int n) => UiRules.Coordinate(n);

    internal static HleVertex Vertex(int x, int y, uint rgb, byte u = 0, byte v = 0) =>
        new() { X = Coordinate(x), Y = Coordinate(y), Z = 1, R = (byte)rgb, G = (byte)(rgb >> 8),
            B = (byte)(rgb >> 16), U = u, V = v };

    public static void SetColor(ref HleVertex vertex, uint rgb)
    {
        vertex.R = (byte)rgb;
        vertex.G = (byte)(rgb >> 8);
        vertex.B = (byte)(rgb >> 16);
    }

    public static void MenuShape(IMemory memory, Span<HleVertex> vertices, PrimFlags material, uint shape = 0)
    {
        if (shape != 0)
        {
            ButtonPrompts.Menu(memory, shape, vertices, ref material);
            MenuArt.Apply(memory, shape, ref material);
        }
        foreach (ref HleVertex vertex in vertices)
        {
            vertex.X = Coordinate((int)vertex.X);
            vertex.Y = Coordinate((int)vertex.Y);
            vertex.Z = 1;
        }
        Queue(memory, new NativeDraw(vertices[0], vertices[1], vertices[2], vertices[3], material));
    }

    // DrawIcon uses 4-bit icon coordinates even when its on-screen size
    // differs from the source. Resolve the palette through the shape chain.
    public static void MemoryCardIcon(CpuContext cpu, IMemory memory)
    {
        uint shape = cpu.A1, origin = memory.ReadU32(shape + 12);
        int x = (short)cpu.A2, y = (short)cpu.A3;
        int right = x + (short)memory.ReadU16(cpu.SP + 16), bottom = y + (short)memory.ReadU16(cpu.SP + 20);
        uint tint = ((128u - memory.ReadU16(cpu.SP + 24)) & 255) * 0x010101u;
        byte u = (byte)((origin & 63) * 4), v = (byte)(origin >> 16);
        byte u1 = (byte)(u + memory.ReadU16(shape + 4)), v1 = (byte)(v + memory.ReadU16(shape + 6));
        ushort page = (ushort)(((memory.ReadU8(shape) & 3u) << 7) | ((origin >> 6) & 15)
            | ((origin >> 20) & 16) | ((origin >> 14) & 2048));
        cpu.A0 = shape;
        Recompiled.nfs4_nfs4.shapetoclutid(cpu, memory);
        var material = new PrimFlags { Textured = true, SemiTrans = true, Clut = (ushort)cpu.V0, TPage = page };
        Queue(memory, new NativeDraw(Vertex(x, y, tint, u, v), Vertex(right, y, tint, u1, v),
            Vertex(x, bottom, tint, u, v1), Vertex(right, bottom, tint, u1, v1), material));
    }

    public static void MenuQuad(CpuContext cpu, IMemory memory, bool shaded, bool transparent)
    {
        uint sp = cpu.SP;
        int left = (int)(shaded ? cpu.A0 : cpu.A1), top = (int)(shaded ? cpu.A1 : cpu.A2);
        int right = left + (int)(shaded ? cpu.A2 : cpu.A3);
        int bottom = top + (int)(shaded ? cpu.A3 : memory.ReadU32(sp + 0x10));
        int copies = !transparent ? 1 : shaded ? (int)memory.ReadU32(sp + 0x10) : (short)memory.ReadU16(sp + 0x14);
        uint tint = shaded ? memory.ReadU32(sp + (transparent ? 0x14u : 0x10u)) : cpu.A0;
        uint colorOffset = sp + (transparent ? 0x18u : 0x14u);
        uint tr = shaded ? memory.ReadU32(colorOffset) : tint;
        uint bl = shaded ? memory.ReadU32(colorOffset + 4) : tint;
        uint br = shaded ? memory.ReadU32(colorOffset + 8) : tint;
        var material = new PrimFlags { Gouraud = shaded, SemiTrans = transparent };
        var draw = new NativeDraw(Vertex(left, top, tint), Vertex(right, top, tr),
            Vertex(left, bottom, bl), Vertex(right, bottom, br), material);
        for (int i = 0; i < copies; i++)
        {
            if (transparent) Interrupts.Poll(cpu, memory);
            Queue(memory, draw);
        }
    }

    public static void MenuBlend(CpuContext cpu, IMemory memory) => QueueMenuBlend(memory, cpu.A0);

    private static void QueueMenuBlend(IMemory memory, uint mode) =>
        Queue(memory, new NativeDraw((ushort)(0x110u | (mode & 3u) << 5)));

    public static void MenuSubtractiveBox(CpuContext cpu, IMemory memory)
    {
        int x = (int)cpu.A0, y = (int)cpu.A1, right = x + (int)cpu.A2, bottom = y + (int)cpu.A3;
        uint sp = cpu.SP;
        var draw = new NativeDraw(Vertex(x, y, memory.ReadU32(sp + 0x10)),
            Vertex(right, y, memory.ReadU32(sp + 0x14)), Vertex(x, bottom, memory.ReadU32(sp + 0x18)),
            Vertex(right, bottom, memory.ReadU32(sp + 0x1c)), new PrimFlags { Gouraud = true, SemiTrans = true });
        Queue(memory, draw);
        QueueMenuBlend(memory, 2);
    }

    public static void MenuDropShadow(CpuContext cpu, IMemory memory)
    {
        const uint Tint = 0x808080;
        var material = new PrimFlags { Gouraud = true, SemiTrans = true };
        for (uint address = 0x80051fb8; address < 0x80051ff8; address += 16)
        {
            Interrupts.Poll(cpu, memory);
            Queue(memory, new NativeDraw(
                Vertex((short)memory.ReadU16(address), (short)memory.ReadU16(address + 2), Tint),
                Vertex((short)memory.ReadU16(address + 4), (short)memory.ReadU16(address + 6), Tint),
                Vertex((short)memory.ReadU16(address + 8), (short)memory.ReadU16(address + 10), 0),
                Vertex((short)memory.ReadU16(address + 12), (short)memory.ReadU16(address + 14), 0), material));
        }
        QueueMenuBlend(memory, 2);
    }

    public static void TvBar(CpuContext cpu, IMemory memory, int height)
    {
        int x = (short)memory.ReadU16(cpu.S0 + 0x14), y = (short)cpu.T1;
        int right = x + (short)memory.ReadU16(cpu.S0 + 0x18), bottom = y + height;
        const uint Tint = 0x0a0a0a;
        Queue(memory, new NativeDraw(Vertex(x, y, Tint), Vertex(right, y, Tint),
            Vertex(x, bottom, Tint), Vertex(right, bottom, Tint), new PrimFlags { SemiTrans = true }));
    }

    public static void MenuClip(CpuContext cpu, IMemory memory)
    {
        uint rect = cpu.A1;
        Queue(memory, new NativeDraw((short)memory.ReadU16(rect), (short)memory.ReadU16(rect + 2),
            (short)memory.ReadU16(rect + 4), (short)memory.ReadU16(rect + 6)));
    }

    internal readonly record struct SliderTile(short Left, short Top, short Right, short Bottom);

    public static void MenuSliderTile(IMemory memory, SliderTile tile, uint tint) =>
        Queue(memory, new NativeDraw(Vertex(tile.Left, tile.Top, tint), Vertex(tile.Right, tile.Top, tint),
            Vertex(tile.Left, tile.Bottom, tint), Vertex(tile.Right, tile.Bottom, tint), default));

    public static void MenuRectEdges(CpuContext cpu, IMemory memory)
    {
        uint rect = cpu.A0;
        int x = (short)memory.ReadU16(rect), y = (short)memory.ReadU16(rect + 2) + 1;
        int width = (short)memory.ReadU16(rect + 4), bottom = y + (short)memory.ReadU16(rect + 6) - 1;
        int edge = width >> 3, right = x + width - 2;
        var material = new PrimFlags { Gouraud = true, SemiTrans = true };
        for (int side = 0; side < 2; side++)
        {
            Interrupts.Poll(cpu, memory);
            int outer = side == 0 ? x + 2 : right;
            int inner = side == 0 ? x + edge : right - edge;
            bool cover = UiRules.ScrollCover(inner - outer, bottom - y, Display.RaceActive);
            outer = UiRules.ScrollOuter(outer, inner, cover);
            int inset = UiRules.ScrollInset(cover);
            uint tint = UiRules.ScrollTint(cover);
            Queue(memory, new NativeDraw(Vertex(outer, y + inset, tint), Vertex(inner, y, 0),
                Vertex(outer, bottom - inset, tint), Vertex(inner, bottom, 0), material));
        }
        QueueMenuBlend(memory, 2);
    }

    public static void TrackVideo(CpuContext cpu, IMemory memory)
    {
        int intensity = (short)memory.ReadU16(cpu.S7 + 0x70);
        uint tint = (uint)intensity * 0x010101u;
        // Track Select leaves S6 pointing at the next 128-row decode target.
        // A desktop replay can straddle that upload. Both panels and every
        // presentation of this menu tick must sample the completed half.
        int row = (int)cpu.S6 ^ 0x80;
        for (int i = 0; i < 2; ++i)
        {
            int left = UiRules.VideoX(i), right = UiRules.VideoX(i + 1);
            int top = UiRules.VideoY(false), bottom = UiRules.VideoY(true);
            byte u = (byte)UiRules.VideoU(i, false), ur = (byte)UiRules.VideoU(i, true);
            byte v = (byte)UiRules.VideoV(row, false), vb = (byte)UiRules.VideoV(row, true);
            var material = new PrimFlags { Textured = true, SemiTrans = true, TPage = (ushort)UiRules.VideoPage(i) };
            Queue(memory, new NativeDraw(Vertex(left, top, tint, u, v), Vertex(right, top, tint, ur, v),
                Vertex(left, bottom, tint, u, vb), Vertex(right, bottom, tint, ur, vb), material));
        }
    }

    public static void HudSprite(CpuContext cpu, IMemory memory)
    {
        uint template = HudArt.Templates + cpu.A0 * 20;
        ushort width = memory.ReadU16(template + 16), height = memory.ReadU16(template + 18);
        uint tint = cpu.A3;
        QueueSprite(memory, (int)cpu.A1, (int)cpu.A2, width, height, tint,
            memory.ReadU8(template), memory.ReadU8(template + 1), memory.ReadU16(template + 2), hud: (int)cpu.A0);
        cpu.V0 = (uint)height << 16 | unchecked((uint)(int)(short)width);
        cpu.V1 = (uint)(short)width;
    }

    private static void GuideTile(IMemory memory, GlyphAtlas atlas, int x, int y, int width, int height, byte light)
    {
        var rect = new HleRect { X = x, Y = y, W = width, H = height, R = light, G = light, B = light };
        Queue(memory, new NativeDraw(rect, new PrimFlags { Textured = true, Atlas = atlas }, 0));
    }

    private static readonly GlyphAtlas DeviceName = HudLabels.Atlas with { AlwaysVisible = true };

    public static bool ControllerHeader(CpuContext cpu, IMemory memory)
    {
        // Only replace the rotating controller in the controller menu.
        if (!GlCore.ModernInterface || cpu.S0 != memory.ReadU32(0x80051ee0) + 0x2b6c) return false;
        string name = InputPrompts.Get(Controller.Cross).Family switch
        {
            PromptFamily.Keyboard => "KEYBOARD", PromptFamily.PlayStation => "PLAYSTATION",
            PromptFamily.Nintendo => "NINTENDO", _ => "XBOX"
        };
        if (ButtonPrompts.DrivingGuide) name += " MODERN";
        int x = 20;
        foreach (char c in name)
        {
            if (c == ' ') { x += 8; continue; }
            int w = c == 'I' ? 4 : 10;
            var rect = new HleRect { X = x, Y = 15, W = w, H = 7, R = 12, G = 177, B = 198 };
            var material = new PrimFlags { Textured = true, Atlas = DeviceName, Cell = c - 'A' };
            Queue(memory, new NativeDraw(rect, material, 0));
            x += w + 2;
        }
        return true;
    }

    public static bool ControllerDiagram(CpuContext cpu, IMemory memory)
    {
        if (!GlCore.ModernInterface) return false;
        if (memory.ReadU16(cpu.A0 + 0x96) != 0)
        {
            var family = InputPrompts.Get(Controller.Cross).Family;
            var material = new PrimFlags { Textured = true, Atlas = ControllerArt.For(family) };
            Queue(memory, new NativeDraw(ControllerArt.Bounds(family), material, 0));
        }
        return true;
    }

    public static bool ControllerKey(CpuContext cpu, IMemory memory)
    {
        if (!ButtonPrompts.ModernGuide(memory, cpu.A0)) return false;
        uint offset = cpu.A1 - ButtonPrompts.GuideLines;
        if (offset % 12 != 0) return false;
        uint line = offset / 12;
        var (x, y) = ButtonPrompts.Row(line);
        if (x == 0) return false;
        var key = ButtonPrompts.GuidePrompt(line, memory.ReadU8(cpu.A0 + 0x6d));
        int width = Math.Min(PromptArt.Width(key, 11), 40);
        byte light = (byte)Math.Clamp(128 - memory.ReadU16(cpu.A0 + 0xa8), 0, 128);
        GuideTile(memory, PromptArt.For(key), x - width / 2, y - 5, width, 11, light);
        return true;
    }

    public static void FontGlyph(CpuContext cpu, IMemory memory)
    {
        uint glyph = memory.ReadU32(cpu.SP + 0x14);
        int v = UiRules.GlyphRow(memory.ReadU32(cpu.A2 + 12), (int)memory.ReadU32(cpu.SP + 0x10), false);
        uint tint = memory.ReadU32(cpu.GP + 0x1308);
        // Font_TextXY has already advanced S4 past the current character.
        // Leave the text buffer and the game's measured pen positions intact.
        if (GlCore.ModernInterface && cpu.RA == 0x800cc8a4 && PromptText.TryGet(memory, cpu.S4 - 1, (int)cpu.S3, out ushort action, out int span))
        {
            if (span > 0)
            {
                var key = action == Controller.L1 && InputPrompts.ModernPadActive
                    ? InputPrompts.Driving(DriveAction.PoliceMenu) : InputPrompts.Get(action);
                if (span <= 14) key = ButtonPrompts.Compact(key);
                int h = memory.ReadU8(glyph + 3) + 2;
                int w = Math.Min(span + 2, PromptArt.Width(key, h));
                var hint = new HleRect
                {
                    X = Coordinate((int)cpu.S2 + (span - w) / 2), Y = Coordinate((int)cpu.A1 - 1),
                    W = w, H = h, R = (byte)tint, G = (byte)(tint >> 8), B = (byte)(tint >> 16)
                };
                ButtonPrompts.Tint(key, ref hint);
                var flags = new PrimFlags { Textured = true, Atlas = PromptArt.For(key) };
                Queue(memory, new NativeDraw(hint, flags, RaceHud.NativeAnchor));
            }
            cpu.V0 = (tint >> 24) | 2u;
            return;
        }
        QueueSprite(memory, (int)cpu.A0, (int)cpu.A1, memory.ReadU8(glyph + 2), memory.ReadU8(glyph + 3),
            tint, (byte)cpu.A3, (byte)v, memory.ReadU16(cpu.GP + 0x1310), fontGlyph: true,
            glyph: MenuFont.Index(memory.ReadU16(glyph), memory.ReadU8(cpu.GP + 0x1312)));
        cpu.V0 = (tint >> 24) | 2u;
    }

    public static void ReflectedFontGlyph(CpuContext cpu, IMemory memory)
    {
        uint glyph = memory.ReadU32(cpu.SP + 0x14), location = memory.ReadU32(cpu.A2 + 12);
        int left = (int)cpu.A0, right = left + memory.ReadU8(glyph + 2);
        int bottom = UiRules.GlyphReflection((int)cpu.A1, (sbyte)memory.ReadU8(glyph + 10));
        int height = memory.ReadU8(glyph + 3), top = bottom + height;
        byte u = (byte)cpu.A3, u1 = (byte)(u + right - left);
        byte v = (byte)(UiRules.GlyphRow(location, (int)memory.ReadU32(cpu.SP + 0x10), true));
        byte v1 = (byte)(v + height);
        uint tint = memory.ReadU32(0x8013eb44);
        var material = new PrimFlags
        {
            Textured = true,
            FontGlyph = true, Clut = memory.ReadU16(0x8013eb4c),
            TPage = (ushort)UiRules.GlyphPage(location, memory.ReadU8(cpu.A2))
        };
        Queue(memory, new NativeDraw(Vertex(left, top, tint, u, v), Vertex(right, top, tint, u1, v),
            Vertex(left, bottom, tint, u, v1), Vertex(right, bottom, tint, u1, v1), material));
    }

    internal static void QueueSprite(IMemory memory, int x, int y, int width, int height, uint tint,
        byte u, byte v, ushort clut, bool fontGlyph = false, int glyph = -1, int hud = -1,
        float offsetX = 0, float offsetY = 0)
    {
        var rect = new HleRect
        {
            X = Coordinate(x) + offsetX, Y = Coordinate(y) + offsetY, W = width, H = height,
            R = (byte)tint, G = (byte)(tint >> 8), B = (byte)(tint >> 16),
            U = u, V = v
        };
        var material = new PrimFlags
        {
            Textured = true, SemiTrans = true, RawTexture = (tint & 0x01000000) != 0,
            Clut = clut, FontGlyph = fontGlyph, Atlas = glyph >= 0 ? MenuFont.Atlas : null, Cell = glyph
        };
        if (hud >= 0 && !ButtonPrompts.Race(hud, ref material, ref rect,
            hud is >= 168 and <= 170 && RaceControls.RadioOpen(memory)) && HudArt.Enabled)
            HudArt.Apply(ref material, hud);
        Queue(memory, new NativeDraw(rect, material, RaceHud.NativeAnchor));
    }

    internal static NativeDraw HudTextureQuad(IMemory memory, uint shape, int x, int y, uint tint,
        bool transparent, HudMirror mirror, GlyphAtlas artwork = null)
    {
        int otherX = x + (short)memory.ReadU16(shape + 16), bottom = y + (short)memory.ReadU16(shape + 18);
        if (mirror != HudMirror.None) (x, otherX) = (otherX, x);
        int shift = UiRules.MirrorShift((int)mirror);
        x += shift;
        otherX += shift;
        var material = new PrimFlags { Textured = true, SemiTrans = transparent, Atlas = artwork,
            TPage = memory.ReadU16(shape + 6), Clut = memory.ReadU16(shape + 2) };
        var a = TexturedVertex(memory, shape, x, y, tint);
        var b = TexturedVertex(memory, shape + 4, otherX, y, tint);
        var c = TexturedVertex(memory, shape + 8, x, bottom, tint);
        var d = TexturedVertex(memory, shape + 12, otherX, bottom, tint);
        if (mirror == HudMirror.Image)
        {
            b.U = (byte)UiRules.MirrorU((int)b.U, (int)mirror);
            d.U = (byte)UiRules.MirrorU((int)d.U, (int)mirror);
        }
        return new NativeDraw(a, b, c, d, material);
    }

    public static void HudShape(CpuContext cpu, IMemory memory, bool shaded)
    {
        QueueHudShape(memory, cpu.A0, (int)cpu.A1, (int)cpu.A2, cpu.A3, cpu.A3, shaded);
        cpu.V0 = memory.ReadU32(cpu.A0 + 12);
    }

    public static void HudTexturePage(CpuContext cpu, IMemory memory)
    {
        Queue(memory, new NativeDraw((ushort)((cpu.A0 + 2u) & 15u)));
        cpu.V0 = 0;
    }

    public static void HudSpeedDigit(CpuContext cpu, IMemory memory)
    {
        uint shape = cpu.A1, tint = memory.ReadU32(cpu.SP + 0x10);
        cpu.T8 = memory.ReadU32(cpu.SP + 0x20);
        QueueHudShape(memory, shape, (int)cpu.A2, (int)cpu.A3, tint, cpu.T8, shaded: true);
        cpu.V0 = memory.ReadU32(shape + 12);
    }

    public static void HudPauseArrow(CpuContext cpu, IMemory memory)
    {
        uint tint = memory.ReadU32(cpu.SP + 0x10);
        QueueHudShape(memory, cpu.A1, (int)cpu.A2, (int)cpu.A3, tint, tint, shaded: true);
    }

    public static void HudClockDigit(CpuContext cpu, IMemory memory) =>
        QueueHudShape(memory, cpu.A1, (int)cpu.A2, (int)cpu.A3, memory.ReadU32(cpu.SP + 0x10), cpu.S4, shaded: true);

    private static void QueueHudShape(IMemory memory, uint shape, int left, int top, uint tint, uint bottomTint, bool shaded)
    {
        int right = left + (short)memory.ReadU16(shape + 16), bottom = top + (short)memory.ReadU16(shape + 18);
        var material = new PrimFlags
        {
            Textured = true, Gouraud = shaded, SemiTrans = shaded,
            RawTexture = shaded && (tint & 0x01000000) != 0,
            Clut = memory.ReadU16(shape + 2), TPage = memory.ReadU16(shape + 6)
        };
        if (HudArt.Enabled) HudArt.Apply(ref material, HudArt.Template(shape));
        Queue(memory, new NativeDraw(TexturedVertex(memory, shape, left, top, tint),
            TexturedVertex(memory, shape + 4, right, top, tint),
            TexturedVertex(memory, shape + 8, left, bottom, bottomTint),
            TexturedVertex(memory, shape + 12, right, bottom, bottomTint), material, RaceHud.NativeAnchor));
    }

    public static void HudPanel(CpuContext cpu, IMemory memory)
    {
        uint sp = cpu.SP;
        int left = (int)cpu.A1, top = (int)cpu.A2;
        int right = left + (int)cpu.A3, bottom = top + (int)memory.ReadU32(sp + 0x10);
        uint tint = memory.ReadU32(sp + 0x14);
        var material = new PrimFlags { SemiTrans = cpu.A0 != 0 };
        Queue(memory, new NativeDraw(
            Vertex(left + (sbyte)memory.ReadU8(sp + 0x18), top, tint),
            Vertex(right + (sbyte)memory.ReadU8(sp + 0x1c), top, tint),
            Vertex(left, bottom, tint), Vertex(right, bottom, tint), material, RaceHud.NativeAnchor));
    }

    public static void HudWingmanPanel(CpuContext cpu, IMemory memory)
    {
        uint sp = cpu.SP, tint = memory.ReadU32(sp + 0x18);
        int left = (int)cpu.A2, top = (int)cpu.A3;
        int right = left + (int)memory.ReadU32(sp + 0x10), bottom = top + (int)memory.ReadU32(sp + 0x14);
        var material = new PrimFlags { SemiTrans = cpu.A1 != 0 };
        Queue(memory, new NativeDraw(Vertex(left, top, tint), Vertex(right, top, tint),
            Vertex(left, bottom, tint), Vertex(right, bottom, tint), material, RaceHud.NativeAnchor));
    }

    public static void FlareQuad(CpuContext cpu, IMemory memory)
    {
        uint xy = cpu.A0, tint = memory.ReadU32(cpu.A1);
        uint shape = memory.ReadU32(0x80113e40 + (byte)cpu.A2 * 4u);
        var material = new PrimFlags
        {
            Textured = true, SemiTrans = true, Additive = true,
            Clut = memory.ReadU16(shape + 2), TPage = memory.ReadU16(shape + 6)
        };
        bool afterScene = EffectRules.FlareTextureAfterScene(DesktopRace.BuildingHorizon, cpu.A3);
        material = NativeEffects.TagLight(material, afterScene ? NativeEffects.LightPart.Lens : NativeEffects.LightPart.Disc);
        Queue(memory, new NativeDraw(FlareVertex(memory, shape, xy, tint),
            FlareVertex(memory, shape + 4, xy + 4, tint), FlareVertex(memory, shape + 8, xy + 8, tint),
            FlareVertex(memory, shape + 12, xy + 12, tint), material, afterScene: afterScene), cpu.A3);
        cpu.V0 = memory.ReadU32(shape + 12);
    }

    public static void FlareSolidQuad(CpuContext cpu, IMemory memory)
    {
        uint xy = cpu.A0, tint = memory.ReadU32(cpu.A1);
        var material = NativeEffects.TagLight(new PrimFlags { SemiTrans = true, Additive = true }, NativeEffects.LightPart.Solid);
        Queue(memory, new NativeDraw(FlareVertex(memory, 0, xy, tint),
            FlareVertex(memory, 0, xy + 4, tint), FlareVertex(memory, 0, xy + 8, tint),
            FlareVertex(memory, 0, xy + 12, tint), material, afterScene: true), cpu.A2);
        cpu.V0 = memory.ReadU32(xy + 12);
    }

    public static void FlareBlend(IMemory memory) => Queue(memory, new NativeDraw(0x120, afterScene: true));

    private static HleVertex FlareVertex(IMemory memory, uint uv, uint xy, uint tint)
    {
        uint position = memory.ReadU32(xy);
        var vertex = uv == 0 ? Vertex((short)position, (short)(position >> 16), tint) :
            TexturedVertex(memory, uv, (short)position, (short)(position >> 16), tint);
        if (PgxpMemory.TryProjected(xy, position, out var projected))
        {
            vertex.X = projected.X;
            vertex.Y = projected.Y;
        }
        return NativeEffects.LightVertex(vertex);
    }

    private static HleVertex TexturedVertex(IMemory memory, uint uv, int x, int y, uint tint) =>
        Vertex(x, y, tint, memory.ReadU8(uv), memory.ReadU8(uv + 1));

    internal static HleVertex ProjectedVertex(IMemory memory, uint address, uint tint, ushort uv)
    {
        uint xy = memory.ReadU32(address);
        var vertex = Vertex((short)xy, (short)(xy >> 16), tint, (byte)uv, (byte)(uv >> 8));
        if (PgxpMemory.TryProjected(address, xy, out var projected))
        {
            vertex.X = projected.X;
            vertex.Y = projected.Y;
            vertex.Depth = projected.Z;
            vertex.HasGteZ = Pgxp.TextureCorrection && float.IsFinite(projected.Z) && projected.Z > 0;
            vertex.Z = vertex.HasGteZ ? projected.Z : 1;
            vertex.Transform = projected.Transform;
        }
        return vertex;
    }
}
