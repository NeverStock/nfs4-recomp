using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime.Sdk;

// The game registers a live command buffer once, then writes to it on
// vertical blanks. The configuration screen registers a separate buffer.
internal sealed class PadMotors
{
    private uint _address;
    private uint _length;
    private uint _small, _large = 1;

    private static bool Valid(uint pointer, uint length) =>
        pointer != 0 && length is >= 1 and <= 6 && MemoryMap.ToPhysical(pointer) <= MemoryMap.RamWindow - length;

    public void Reset()
    {
        _address = _length = 0;
        _small = 0;
        _large = 1;
    }

    public bool Bind(uint address, uint length)
    {
        _length = Valid(address, length) ? length : 0;
        _address = _length != 0 ? address : 0;
        return _length != 0;
    }

    public bool Align(IMemory memory, uint table)
    {
        // PadSetActAlign has two arguments. A2 is not a size. The six
        // entries can also be all FF to turn both motors off.
        _small = _large = 6;
        if (!Valid(table, 6)) return false;
        for (uint i = 0; i < 6; i++)
        {
            var id = memory.ReadU8(table + i);
            if (id == 0 && _small == 6) _small = i;
            if (id == 1 && _large == 6) _large = i;
        }
        return true;
    }

    public (byte Large, bool Small) Read(IMemory memory) =>
        (_large < _length ? memory.ReadU8(_address + _large) : (byte)0,
         _small < _length && memory.ReadU8(_address + _small) != 0);
}
