using System.Runtime.InteropServices;

namespace RecompOne.Runtime.Interp;

// Many PSH entries are just a few words wide. Combining contiguous coverage
// avoids a driver upload, invalidation and framebuffer sync per tiny entry.
// No shadow of the previous frame is assumed: gaps may belong to GPU targets.
internal sealed class MenuUploadBatch
{
    internal const int Minimum = 8;
    private const int Width = 1024, Height = 512;
    private readonly ushort[] _words = new ushort[Width * Height];
    private readonly byte[] _covered = new byte[Width * Height];
    private readonly List<WriteRecord> _regions = [];
    private readonly HashSet<int> _pages = [];

    internal void Prepare(FrameGraph graph)
    {
        var ops = CollectionsMarshal.AsSpan(graph.Ops);
        var slots = CollectionsMarshal.AsSpan(graph.Slots);
        var writes = CollectionsMarshal.AsSpan(graph.Writes);
        var pixels = CollectionsMarshal.AsSpan(graph.Pixels);
        int output = 0;
        for (int i = 0; i < ops.Length;)
        {
            int end = i + 1;
            if (ops[i] == GraphOp.WriteVram)
                while (end < ops.Length && ops[end] == GraphOp.WriteVram) end++;

            int keep = end - i;
            if (keep >= Minimum && Pack(writes, slots[i..end], pixels))
                keep = _regions.Count;
            ops.Slice(i, keep).CopyTo(ops[output..]);
            slots.Slice(i, keep).CopyTo(slots[output..]);
            output += keep;
            i = end;
        }
        graph.Ops.RemoveRange(output, graph.Ops.Count - output);
        graph.Slots.RemoveRange(output, graph.Slots.Count - output);
    }

    // The car and its reflection use the same pages across hundreds of
    // triangles. Snapshot each page/CLUT pair once after the final upload.
    internal void CollectPages(FrameGraph graph)
    {
        int start = graph.Ops.LastIndexOf(GraphOp.WriteVram) + 1;
        if (start == 0) return;
        _pages.Clear();
        for (int i = start; i < graph.Ops.Count; i++)
        {
            if (graph.Ops[i] != GraphOp.Tri) continue;
            var flags = graph.Tris[graph.Slots[i]].Flags;
            if (!flags.Textured || flags.UseImage) continue;
            int page = flags.TPage & 0x19f;
            if ((page & 15) < 8) continue; // exclude the menu render targets
            int clut = page < 256 ? flags.Clut & 0x7fff : 0;
            if (_pages.Add((page << 15) | clut)) graph.MenuPages.Add(flags);
        }
        if (graph.MenuPages.Count != 0) graph.MenuPageStart = start;
    }

    private bool Pack(Span<WriteRecord> writes, ReadOnlySpan<int> slots, Span<ushort> pixels)
    {
        int start = writes[slots[0]].Offset, next = start;
        int left = Width, right = 0, top = Height, bottom = 0;
        foreach (int slot in slots)
        {
            ref var w = ref writes[slot];
            // Wrapped transfers and non-contiguous storage retain the serial path.
            if (w.X < 0 || w.Y < 0 || w.W <= 0 || w.H <= 0 ||
                w.W > Width - w.X || w.H > Height - w.Y ||
                w.Length != w.W * w.H || w.Offset != next) return false;
            next += w.Length;
            left = Math.Min(left, w.X);
            top = Math.Min(top, w.Y);
            right = Math.Max(right, w.X + w.W);
            bottom = Math.Max(bottom, w.Y + w.H);
        }

        // Copy in recording order so the last writer wins on overlaps.
        foreach (int slot in slots)
        {
            ref var w = ref writes[slot];
            for (int row = 0; row < w.H; row++)
            {
                int dst = (w.Y + row) * Width + w.X;
                pixels.Slice(w.Offset + row * w.W, w.W).CopyTo(_words.AsSpan(dst));
                _covered.AsSpan(dst, w.W).Fill(1);
            }
        }

        _regions.Clear();
        for (int y = top; y < bottom; y++)
        {
            int row = y * Width;
            for (int x = left; x < right;)
            {
                int skip = _covered.AsSpan(row + x, right - x).IndexOf((byte)1);
                if (skip < 0) break;
                x += skip;
                int width = _covered.AsSpan(row + x, right - x).IndexOf((byte)0);
                if (width < 0) width = right - x;
                int last = y;
                do
                {
                    _covered.AsSpan(last * Width + x, width).Clear();
                    last++;
                } while (last < bottom && !_covered.AsSpan(last * Width + x, width).Contains((byte)0));
                _regions.Add(new WriteRecord { X = x, Y = y, W = width, H = last - y });
                x += width;
            }
        }
        if (_regions.Count >= slots.Length) return false;

        // The union cannot exceed the original payload. Reuse its space so
        // the graph stays self-contained through replay and interpolation.
        for (int i = 0; i < _regions.Count; i++)
        {
            var w = _regions[i];
            w.Offset = start;
            w.Length = w.W * w.H;
            for (int row = 0; row < w.H; row++, start += w.W)
                _words.AsSpan((w.Y + row) * Width + w.X, w.W).CopyTo(pixels[start..]);
            writes[slots[i]] = w;
        }
        return true;
    }
}
