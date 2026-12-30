using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class StreamAudio
{
    // iSNDstreamparsedata stores a pointer to the chunk header immediately
    // before the first channel. A timer interrupt can retire a queued channel
    // while VIDEO_destroy is already reusing the stream's ring buffer.
    internal static bool CanRelease(PSMemory memory, uint channel)
    {
        uint link = channel - 4;
        if (!InRam(memory, link, 4)) return false;
        uint header = memory.ReadU32(link);
        // This overlay has one slot (iSNDstreamgetstreamptr). STREAM_release
        // marks released chunks with -2 and checks the live buffer's extent.
        if (!InRam(memory, header, 8) || memory.ReadU8(header) != 0) return false;
        return InRam(memory, memory.ReadU32(0x8013fdbc), 8);
    }

    private static bool InRam(PSMemory memory, uint address, uint bytes)
    {
        uint offset = MemoryMap.ToPhysical(address);
        return offset != 0 && offset <= memory.Ram.Length - bytes;
    }
}
