using System.Numerics;
using RecompOne.Runtime.Events;

namespace RecompOne.Runtime;

//old soft raster
public sealed partial class Gpu
{
    private struct Vert
    {
        public int X, Y, R, G, B, U, V;
        public float Px, Py, Pw, WorldDepthScale, WorldDepthBias;
        public uint DepthOwner;
        public bool SurfaceDecal;
        public bool Precise;
        public bool PreciseW;
        public bool Native;
        public bool IgnoreDepth;
        public Vector3 Camera; //camera space, for interp
        public Vector3 Projection;
        public int Transform;
    }

    private static readonly RenderPrimEvent _primEvent = new();

    private void DrawPolygon(ReadOnlySpan<uint> packet)
    {
        var cmd = packet[0];
        var gouraud = (cmd & (1u << 28)) != 0;
        var quad = (cmd & (1u << 27)) != 0;
        var tex = (cmd & (1u << 26)) != 0;
        var semi = (cmd & (1u << 25)) != 0;
        var raw = (cmd & (1u << 24)) != 0;
        var n = quad ? 4 : 3;

        Span<Vert> v = stackalloc Vert[4];
        v.Clear();
        Span<uint> words = stackalloc uint[4];
        Span<uint> seqs = stackalloc uint[4];
        seqs.Clear();
        var idx = 1;
        var clut = 0;
        int cr = (int)(cmd & 0xFF), cg = (int)((cmd >> 8) & 0xFF), cb = (int)((cmd >> 16) & 0xFF);

        for (var i = 0; i < n; i++)
        {
            if (gouraud && i > 0)
            {
                var cw = packet[idx++];
                cr = (int)(cw & 0xFF);
                cg = (int)((cw >> 8) & 0xFF);
                cb = (int)((cw >> 16) & 0xFF);
            }

            v[i].R = cr;
            v[i].G = cg;
            v[i].B = cb;

            var slot = idx;
            var vw = packet[idx++];
            words[i] = vw;
            v[i].X = _drawOffsetX + CoordX(vw);
            v[i].Y = _drawOffsetY + CoordY(vw);
            v[i].Precise = false;
            v[i].PreciseW = false;
            v[i].Native = false;
            v[i].IgnoreDepth = false;
            
            if (_fifoBase != 0u && Hle.NativeGeometry.TryTake(_fifoBase + (uint)slot * 4u, vw, out var native))
            {
                v[i].Px = _drawOffsetX + native.Screen.X;
                v[i].Py = _drawOffsetY + native.Screen.Y;
                v[i].Pw = native.Camera.Z;
                v[i].Camera = native.Camera;
                v[i].Transform = native.Transform;
                v[i].Native = v[i].Precise = v[i].PreciseW = true;
                v[i].IgnoreDepth = native.IgnoreDepth;
            }
            else if (Pgxp.Pgxp.Enabled && !Hle.Display.DrawingHud &&
                     (!Hle.Display.SeparateFrontEnd || Hle.Display.RaceActive || Hle.Display.MenuModelFrame))
            {
                float px = 0f, py = 0f, pw = 1f;
                var validW = false;
                var seq = 0u;
                var transform = 0;
                var found = _fifoBase != 0u &&
                            Pgxp.PgxpMemory.TryLoad(_fifoBase + (uint)slot * 4u, vw, out px, out py, out pw,
                                out validW, out seq, out transform);

                // Without memory tags the coordinate cache is the only PGXP source.
                // With tags, recover a missing vertex only from its polygon's transform below.
                if (!found && !Pgxp.Pgxp.MemoryTracking)
                    found = Pgxp.PgxpGpu.TryGetVertex(vw, 0u, false, out px, out py, out pw,
                        out validW, out seq, out transform) && WithinTolerance(px, py, vw);
                if (found)
                {
                    v[i].Pw = pw;
                    v[i].Transform = transform != 0 ? transform : -1;
                    seqs[i] = seq;

                    if (WithinTolerance(px, py, vw) || (_fifoBase != 0 && validW &&
                        Pgxp.PgxpMemory.TryProjected(_fifoBase + (uint)slot * 4, vw, out _)))
                    {
                        v[i].Px = _drawOffsetX + px;
                        v[i].Py = _drawOffsetY + py;
                        v[i].Precise = true;
                        v[i].PreciseW = validW;
                        if (validW && _fifoBase != 0 &&
                            Pgxp.PgxpMemory.TryProjected(_fifoBase + (uint)slot * 4, vw, out var projected))
                        {
                            v[i].WorldDepthScale = projected.WorldDepthScale;
                            v[i].WorldDepthBias = projected.WorldDepthBias;
                            v[i].DepthOwner = projected.DepthOwner;
                            v[i].SurfaceDecal = projected.SurfaceDecal;
                            if (projected.ScreenSpace) v[i].Transform = 0;
                            if (!projected.ScreenSpace && projected.WorldDepthScale > 0f && Hle.Display.RaceActive && !Hle.Display.MenuModelFrame)
                            {
                                v[i].Camera = projected.Camera;
                                v[i].Projection = Gte.ProjectionFor(projected.Transform);
                                v[i].Projection.X += _drawOffsetX;
                                v[i].Projection.Y += _drawOffsetY;
                            }
                        }
                    }
                }
            }

            if (tex)
            {
                var uvw = packet[idx++];
                v[i].U = (int)(uvw & 0xFF);
                v[i].V = (int)((uvw >> 8) & 0xFF);
                if (i == 0) clut = (int)((uvw >> 16) & 0xFFFF);
                else if (i == 1) SetTexpageFromWord((uvw >> 16) & 0xFFFF);
            }
        }

        if (Pgxp.Pgxp.Enabled && !Hle.Display.DrawingHud) ResolveAmbiguous(v, words, seqs, n);
        if (quad && tex && Pgxp.Pgxp.TextureCorrection) CompleteQuadDepth(v);

        //dispatch the render event for prims
        if (Event.HasAnyListeners<RenderPrimEvent>())
        {
            var e = _primEvent;
            e.Context = Runtime.Cpu!;
            e.Memory = Runtime.Mem!;
            e.Count = n;
            for (var i = 0; i < n; i++)
            {
                e.X[i] = v[i].X;
                e.Y[i] = v[i].Y;
            }

            e.DrawLeft = _drawAreaLeft;
            e.DrawRight = _drawAreaRight;
            e.DrawTop = _drawAreaTop;
            e.DrawBottom = _drawAreaBottom;
            e.Textured = tex;
            e.SemiTransparent = semi;
            e.Gouraud = gouraud;
            e.Raw = raw;
            e.Clut = clut;
            e.TexPage = 0;
            e.Skip = false;
            Event.Dispatch(e);
            if (e.Skip) return;
            for (var i = 0; i < n; i++)
            {
                var dx = e.X[i] - v[i].X;
                var dy = e.Y[i] - v[i].Y;
                v[i].X = e.X[i];
                v[i].Y = e.Y[i];
                if (v[i].Precise)
                {
                    v[i].Px += dx;
                    v[i].Py += dy;
                    v[i].Projection.X += dx;
                    v[i].Projection.Y += dy;
                }
            }
        }

        var fade = quad && tex && !gouraud && !semi && (packet[8] >> 16) == Hle.SpriteDissolve.PacketMarker
            ? Hle.SpriteDissolve.Take(_fifoBase) : default;
        bool invalidW = HasInvalidW(v[0], v[1], v[2]) || (quad && !ValidW(v[3]));
        HleTri(v[0], v[1], v[2], invalidW, tex, gouraud, semi, raw, clut, fade);
        if (quad) HleTri(v[1], v[2], v[3], invalidW, tex, gouraud, semi, raw, clut, fade);
    }

    private void DrawRectangle(ReadOnlySpan<uint> packet)
    {
        var cmd = packet[0];
        var sz = (int)((cmd >> 27) & 3);
        var tex = (cmd & (1u << 26)) != 0;
        var semi = (cmd & (1u << 25)) != 0;
        var raw = (cmd & (1u << 24)) != 0;
        int cr = (int)(cmd & 0xFF), cg = (int)((cmd >> 8) & 0xFF), cb = (int)((cmd >> 16) & 0xFF);

        var idx = 1;
        var vw = packet[idx++];
        var x = _drawOffsetX + CoordX(vw);
        var y = _drawOffsetY + CoordY(vw);

        int u0 = 0, v0 = 0, clut = 0;
        if (tex)
        {
            var uvw = packet[idx++];
            u0 = (int)(uvw & 0xFF);
            v0 = (int)((uvw >> 8) & 0xFF);
            clut = (int)((uvw >> 16) & 0xFFFF);
        }

        int w, h;
        if (sz == 0)
        {
            var wh = packet[idx];
            w = (int)(wh & 0xFFFF);
            h = (int)((wh >> 16) & 0xFFFF);
        }
        else
        {
            w = h = sz == 1 ? 1 : sz == 2 ? 8 : 16;
        }

        //dispatch event
        if (Event.HasAnyListeners<RenderPrimEvent>())
        {
            var e = _primEvent;
            e.Context = Runtime.Cpu!;
            e.Memory = Runtime.Mem!;
            e.Count = 2;
            e.X[0] = x;
            e.X[1] = x + w;
            e.Y[0] = y;
            e.Y[1] = y + h;
            e.DrawLeft = _drawAreaLeft;
            e.DrawRight = _drawAreaRight;
            e.DrawTop = _drawAreaTop;
            e.DrawBottom = _drawAreaBottom;
            e.Textured = tex;
            e.SemiTransparent = semi;
            e.Gouraud = false;
            e.Raw = raw;
            e.Clut = clut;
            e.TexPage = 0;
            e.Skip = false;
            Event.Dispatch(e);
            if (e.Skip) return;
            x = e.X[0];
            w = e.X[1] - e.X[0];
        }

        HleRect(x, y, w, h, u0, v0, clut, cr, cg, cb, tex, semi, raw);
    }

    private void DrawLine(ReadOnlySpan<uint> packet)
    {
        var cmd = packet[0];
        var gouraud = (cmd & (1u << 28)) != 0;
        var semi = (cmd & (1u << 25)) != 0;
        var idx = 1;

        int r0 = (int)(cmd & 0xFF), g0 = (int)((cmd >> 8) & 0xFF), b0 = (int)((cmd >> 16) & 0xFF);
        var v0w = packet[idx++];
        int r1 = r0, g1 = g0, b1 = b0;
        if (gouraud)
        {
            var cw = packet[idx++];
            r1 = (int)(cw & 0xFF);
            g1 = (int)((cw >> 8) & 0xFF);
            b1 = (int)((cw >> 16) & 0xFF);
        }

        var v1w = packet[idx++];

        LineSegment(CoordX(v0w), CoordY(v0w), r0, g0, b0, CoordX(v1w), CoordY(v1w), r1, g1, b1, semi, gouraud);
    }

    private void DrawPolyline(ReadOnlySpan<uint> packet)
    {
        var cmd = packet[0];
        var gouraud = (cmd & (1u << 28)) != 0;
        var semi = (cmd & (1u << 25)) != 0;
        int idx = 1;
        int r = (int)(cmd & 0xFF), g = (int)((cmd >> 8) & 0xFF), b = (int)((cmd >> 16) & 0xFF);
        int x = CoordX(packet[idx]), y = CoordY(packet[idx++]);
        while (idx < packet.Length)
        {
            uint color = gouraud ? packet[idx++] : cmd;
            if (idx >= packet.Length) break;
            int r1 = (int)(color & 255), g1 = (int)((color >> 8) & 255), b1 = (int)((color >> 16) & 255);
            int x1 = CoordX(packet[idx]), y1 = CoordY(packet[idx++]);
            LineSegment(x, y, r, g, b, x1, y1, r1, g1, b1, semi, gouraud);
            (x, y, r, g, b) = (x1, y1, r1, g1, b1);
        }
    }

    private void LineSegment(int x0, int y0, int r0, int g0, int b0, int x1, int y1, int r1, int g1, int b1, bool semi,
        bool gouraud)
    {
        x0 += _drawOffsetX;
        y0 += _drawOffsetY;
        x1 += _drawOffsetX;
        y1 += _drawOffsetY;
        HleLine(x0, y0, r0, g0, b0, x1, y1, r1, g1, b1, semi, gouraud);
    }

    private void SetTexpageFromWord(uint tp)
    {
        _texPageX = (int)(tp & 0xF) * 64;
        _texPageY = (int)((tp >> 4) & 1) * 256;
        _blendMode = (int)((tp >> 5) & 3);
        _texDepth = (int)((tp >> 7) & 3);
        _texDisable = (tp & (1u << 11)) != 0;
    }

    private static int CoordX(uint w)
    {
        var x = (int)(w & 0x7FF);
        return (x & 0x400) != 0 ? x - 0x800 : x;
    }

    private static bool WithinTolerance(float px, float py, uint w)
    {
        if (!float.IsFinite(px) || !float.IsFinite(py)) return false;
        var tolerance = Pgxp.Pgxp.Tolerance;
        if (tolerance < 0f) return true;
        
        return Math.Abs(px - CoordX(w)) <= tolerance && Math.Abs(py - CoordY(w)) <= tolerance;
    }
    
    private static int CoordY(uint w)
    {
        var y = (int)((w >> 16) & 0x7FF);
        return (y & 0x400) != 0 ? y - 0x800 : y;
    }

    private static ushort To15(int r, int g, int b)
    {
        return (ushort)(((r >> 3) & 0x1F) | (((g >> 3) & 0x1F) << 5) | (((b >> 3) & 0x1F) << 10));
    }

    private void ResolveAmbiguous(Span<Vert> v, ReadOnlySpan<uint> words, ReadOnlySpan<uint> seqs, int n)
    {
        int anchor = -1;
        bool missingDepth = false;
        for (var i = 0; i < n; i++)
        {
            if (!v[i].PreciseW) missingDepth = true;
            else if (anchor < 0 && seqs[i] != 0 && v[i].Transform > 0) anchor = i;
        }
        if (!missingDepth || anchor < 0) return;
        for (var i = 0; i < n; i++)
        {
            ref var vertex = ref v[i];
            if (vertex.PreciseW) continue;
            if (!Pgxp.PgxpGpu.TryGetVertex(words[i], seqs[anchor], true, out var px, out var py,
                    out var pw, out var validW, out _, out var transform) ||
                !validW || transform != v[anchor].Transform || !WithinTolerance(px, py, words[i])) continue;
            if (vertex.Transform > 0 && vertex.Transform != transform) continue;
            px += _drawOffsetX;
            py += _drawOffsetY;
            if (vertex.Precise && (Math.Abs(vertex.Px - px) > 0.5f || Math.Abs(vertex.Py - py) > 0.5f)) continue;
            vertex.Px = px;
            vertex.Py = py;
            vertex.Pw = pw;
            vertex.Precise = vertex.PreciseW = true;
            vertex.Transform = transform;
        }
    }

    // For an otherwise identified planar quad, reciprocal depth is affine in screen space.
    // Retain the shared perspective on both triangles when one vertex lost only its Z tag.
    private static void CompleteQuadDepth(Span<Vert> v)
    {
        int missing = -1;
        for (int i = 0; i < 4; i++)
        {
            if (!v[i].Precise || v[i].Transform <= 0 || v[i].Transform != v[0].Transform) return;
            if (v[i].PreciseW && float.IsFinite(v[i].Pw) && v[i].Pw > 0) continue;
            if (missing != -1) return;
            missing = i;
        }
        if (missing < 0) return;
        ref var p = ref v[missing];
        ref var a = ref v[(missing + 1) & 3];
        ref var b = ref v[(missing + 2) & 3];
        ref var c = ref v[(missing + 3) & 3];
        float bx = b.Px - a.Px, by = b.Py - a.Py, cx = c.Px - a.Px, cy = c.Py - a.Py;
        float area = bx * cy - by * cx;
        if (Math.Abs(area) < 1f) return;
        float dx = p.Px - a.Px, dy = p.Py - a.Py;
        float u = (dx * cy - dy * cx) / area, t = (bx * dy - by * dx) / area;
        float invZ = (1f - u - t) / a.Pw + u / b.Pw + t / c.Pw;
        if (invZ <= 0f) return;
        float z = 1f / invZ;
        if (z < .25f * Math.Min(a.Pw, Math.Min(b.Pw, c.Pw)) ||
            z > 4f * Math.Max(a.Pw, Math.Max(b.Pw, c.Pw))) return;
        p.Pw = z;
        p.PreciseW = true;
    }

    private static bool HasInvalidW(in Vert a, in Vert b, in Vert c)
    {
        return !ValidW(a) || !ValidW(b) || !ValidW(c);
    }

    private static bool ValidW(in Vert v) => v.PreciseW && float.IsFinite(v.Pw) && v.Pw > 0f;
}
