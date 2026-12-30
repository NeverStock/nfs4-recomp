using System.Runtime.CompilerServices;
using RecompOne.Runtime.Dispatch;

namespace RecompOne.Runtime.Memory;

public sealed partial class PSMemory
{
    // A record is borrowed from live storage, never copied back after a
    // callback. This also keeps address aliases and the projection cache in sync.
    public readonly ref struct SimulationRecord<T> where T : unmanaged
    {
        private readonly PSMemory _owner;
        private readonly ref T _data;
        private readonly uint _offset;
        public bool Mapped => !Unsafe.IsNullRef(ref _data);
        public ref readonly T Data => ref _data;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal SimulationRecord(PSMemory owner, uint address)
        {
            _owner = owner;
            uint phys = MemoryMap.ToPhysical(address);
            uint off = phys & owner._ramMask;
            if (owner.CanMapSimulation && phys < MemoryMap.RamWindow &&
                (uint)Unsafe.SizeOf<T>() <= owner._ram.Length - off)
            {
                _offset = off;
                _data = ref Unsafe.As<byte,T>(ref owner._ram[off]);
            }
            else if (owner.CanMapSimulation && phys - MemoryMap.ScratchpadBase < MemoryMap.ScratchpadWindow &&
                     (uint)Unsafe.SizeOf<T>() <= MemoryMap.ScratchpadWindow - (phys - MemoryMap.ScratchpadBase))
            {
                _offset = phys;
                _data = ref Unsafe.As<byte,T>(ref owner._scratchpad[phys - MemoryMap.ScratchpadBase]);
            }
            else
            {
                _offset = 0;
                _data = ref Unsafe.NullRef<T>();
            }
        }

        // The native layouts have overlapping fields (e.g. gear and the
        // control word). Commit only the requested bytes, even on unaligned
        // records. Keep the same dispatcher and audit ordering as WriteU*.
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void Store<TField>(in TField field, TField value, [CallerMemberName] string? caller = null)
            where TField : unmanaged
        {
            ref byte start = ref Unsafe.As<T,byte>(ref _data);
            nint delta = Unsafe.ByteOffset(ref start, ref Unsafe.As<TField,byte>(ref Unsafe.AsRef(in field)));
            int size = Unsafe.SizeOf<TField>();
            if (!Mapped || (nuint)delta > (nuint)Unsafe.SizeOf<T>() || size > Unsafe.SizeOf<T>() - delta)
                throw new ArgumentException("Field is outside the simulation record.");
            uint offset = _offset + (uint)delta;
            if (_offset < MemoryMap.RamWindow) Dispatcher.NotifyWrite(offset);
            else if (offset == MemoryMap.ScratchpadBase + 4 && size == 4)
                _owner.DrawAudit?.RecordPacketCursor(caller);
            Unsafe.WriteUnaligned(ref Unsafe.Add(ref start, delta), value);
            if (_offset < MemoryMap.RamWindow) _owner.DrawAudit?.RecordWrite(offset, size, caller);
        }
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public SimulationRecord<T> BindSimulation<T>(uint address) where T : unmanaged => new(this, address);
}
