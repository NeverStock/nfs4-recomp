using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class PromptText
{
    // The front end copies and lowercases some strings before measuring them.
    // Match the displayed phrase in place so wrapping, tint and shadows stay
    // with the game. Only the first glyph draws, using the whole token's advance.
    internal static bool TryGet(IMemory memory, uint address, int character, out ushort action, out int width)
    {
        action = 0;
        width = 0;
        int letter = character | 0x20;
        if (letter == 'x')
        {
            if (!At(memory, address - 6, "PRESS X TO "u8) &&
                !At(memory, address - 6, "PRESS X OR I TO SELECT"u8)) return false;
            action = Controller.Cross;
            width = character == 'x' ? 11 : 12;
            return true;
        }

        if (letter is '1' or 'l' or 'r')
        {
            uint first = letter == '1' ? address - 1 : address;
            if (At(memory, first - 2, "[+L1]"u8) || At(memory, first - 2, "(+L1)"u8))
            {
                action = Controller.L1;
                if (letter != '1') width = character == 'l' ? 19 : 20;
                return true;
            }
            if (At(memory, first - 6, "PRESS R1 WHEN FINISHED"u8))
            {
                action = Controller.R1;
                if (letter != '1') width = character == 'r' ? 20 : 21;
                return true;
            }
        }

        // The High Stakes congratulations dialog wraps on spaces. START may
        // be at either edge of a line, or between PRESS and BUTTON.
        int offset = letter switch
        {
            's' => 0,
            't' => At(memory, address - 1, "S"u8) ? 1 : 4,
            'a' => 2,
            'r' => 3,
            _ => -1
        };
        if (offset < 0) return false;
        uint start = address - (uint)offset;
        if (!At(memory, start, "START"u8)) return false;
        if (!At(memory, start - 6, "PRESS START BUTTON"u8) &&
            !At(memory, start - 6, "PRESS START\0"u8) &&
            !At(memory, start - 1, "\0START BUTTON"u8)) return false;
        action = Controller.Start;
        if (offset == 0) width = character == 's' ? 49 : 56;
        return true;
    }

    private static bool At(IMemory memory, uint address, ReadOnlySpan<byte> phrase)
    {
        if (MemoryMap.ToPhysical(address) > MemoryMap.RamWindow - (uint)phrase.Length) return false;
        for (int i = 0; i < phrase.Length; ++i)
        {
            int c = memory.ReadU8(address + (uint)i);
            if (c is >= 'a' and <= 'z') c -= 'a' - 'A';
            if (c != phrase[i]) return false;
        }
        return true;
    }
}
