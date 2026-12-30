using System.Buffers;
using System.Buffers.Binary;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;

namespace Nfs4Port;

internal static class MenuResource
{
    // unrefpack has already read the length and saved the following word.
    // Leave the final token, tail bytes and register restore to that loop.
    public static void Decode(CpuContext c, PSMemory memory)
    {
        if (RecompOne.Runtime.Hle.Display.RaceActive ||
            !memory.CanMapSimulation || c.S4 < 32 || c.S4 > 512 * 1024) return;
        int from = (int)(c.S2 & 0x1fffffff), to = (int)(c.S3 & 0x1fffffff);
        int size = (int)c.S4;
        if (from >= memory.Ram.Length || to + size + 4 > memory.Ram.Length) return;
        byte[] buffer = ArrayPool<byte>.Shared.Rent(size);
        try
        {
            if (!DecodeBody(memory.Ram[from..], buffer.AsSpan(0, size), out int used, out int written)) return;
            if (to < from + used + 4 && from < to + size) return;
            int i = 0;
            for (; i + 4 <= written; i += 4)
                memory.WriteU32(c.S3 + (uint)i, BinaryPrimitives.ReadUInt32LittleEndian(buffer.AsSpan(i)));
            for (; i < written; ++i) memory.WriteU8(c.S3 + (uint)i, buffer[i]);
            for (uint a = c.S3 & ~3u; a < c.S3 + written; a += 4)
                PgxpMemory.Invalidate(a, memory.ReadU32(a));
            c.S2 += (uint)used;
            c.S3 += (uint)written;
            PgxpCpu.Invalidate(18);
            PgxpCpu.Invalidate(19);
        }
        finally { ArrayPool<byte>.Shared.Return(buffer); }
    }

    // Validate the entire stream before publishing any output to game RAM.
    internal static bool DecodeBody(ReadOnlySpan<byte> src, Span<byte> output, out int pos, out int written)
    {
        pos = written = 0;
        while (pos <= src.Length - 4)
        {
            int a = src[pos], b = src[pos + 1], c = src[pos + 2], d = src[pos + 3];
            int literal, length, distance;
            if (a < 128)
            {
                pos += 2;
                literal = a & 3;
                length = 3 + ((a >> 2) & 7);
                distance = 1 + ((a & 96) << 3) + b;
            }
            else if (a < 192)
            {
                pos += 3;
                literal = b >> 6;
                length = 4 + (a & 63);
                distance = 1 + ((b & 63) << 8) + c;
            }
            else if (a < 224)
            {
                pos += 4;
                literal = a & 3;
                length = 5 + ((a & 12) << 6) + d;
                distance = 1 + ((a & 16) << 12) + (b << 8) + c;
            }
            else if (a < 252)
            {
                ++pos;
                literal = 4 * (1 + (a & 31));
                length = distance = 0;
            }
            else return output.Length - written == (a & 3);

            if (literal > src.Length - pos || literal + length > output.Length - written ||
                distance > written + literal) return false;
            src.Slice(pos, literal).CopyTo(output[written..]);
            pos += literal;
            written += literal;
            // The source of a match may include bytes produced by that match.
            for (int i = 0; i < length; ++i, ++written) output[written] = output[written - distance];
        }
        return false;
    }
}
