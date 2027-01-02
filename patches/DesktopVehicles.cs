using Recompiled;
using System.Runtime.InteropServices;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;
using Game = Recompiled.nfs4_nfs4;

namespace Nfs4Port;

// Physics owns these values. Reload at each boundary since AI, collision
// and recovery can all mutate a vehicle between two calls on the same tick.
internal static partial class DesktopVehicles
{
    [StructLayout(LayoutKind.Sequential)]
    internal readonly record struct Vector(uint X, uint Y, uint Z)
    {
        public uint Dot(Vector row) => unchecked(Mul(X, row.X) + Mul(Y, row.Y) + Mul(Z, row.Z));
        public Vector Delta() => new((uint)((int)X >> 6), (uint)((int)Y >> 6), (uint)((int)Z >> 6));
        public static Vector operator +(Vector a, Vector b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
        public static Vector operator -(Vector a, Vector b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
        public Vector Divide(int divisor) => new((uint)((int)X / divisor), (uint)((int)Y / divisor), (uint)((int)Z / divisor));
        public Vector Scale8(uint k) => new(k * (uint)((int)X >> 8), k * (uint)((int)Y >> 8), k * (uint)((int)Z >> 8));
    }

    private struct VehicleState
    {
        public Vector Position, Velocity, Angular, Right, Up, Forward;
        public Vector Local(Vector v) => new(v.Dot(Right), v.Dot(Up), v.Dot(Forward));
    }

    private static uint Mul(uint a, uint b) => unchecked((uint)(((long)(int)a * (int)b + 0x8000) >> 16));

    private static bool Mapped(PSMemory mem, uint address, int bytes) =>
        address != 0 && (address & 3) == 0 && (address & 0x1fffffff) <= mem.Ram.Length - bytes;

    private static Vector Read(PSMemory mem, uint address) =>
        MemoryMarshal.Read<Vector>(mem.Ram[(int)(address & 0x1fffffff)..]);

    private static void Store(PSMemory mem, uint address, uint value)
    {
        SimulationState.WriteWord_Bits(mem, address, value);
        PgxpCpu.InvalidateMem(address, value);
    }

    private static void StoreVector(PSMemory mem, uint address, Vector v)
    {
        Store(mem, address, v.X);
        Store(mem, address + 4, v.Y);
        Store(mem, address + 8, v.Z);
    }

    // The final fixed multiply also sets HI, LO and T0..T3 in the caller.
    private static void LastProduct(CpuContext c, PSMemory mem, uint a, uint b, uint ra)
    {
        c.A0 = a;
        c.A1 = b;
        c.RA = ra;
        if (Pgxp.CpuTracking)
        {
            PgxpCpu.Invalidate(4);
            PgxpCpu.Invalidate(5);
            PgxpCpu.Invalidate(31);
            PgxpCpu.Invalidate(16);
            PgxpCpu.Invalidate(17);
        }
        Game.fixedmult_Orig(c, mem);
    }

    // Both vehicle part transforms use the original Q16 rounding after
    // every multiply. Keep the stack image and final multiply observable.
    public static bool PartTransform(CpuContext c, PSMemory mem)
    {
        uint frame = c.SP - 56, src = c.A0, matrix = c.A1, dst = c.A2;
        if (!mem.CanMapSimulation || !Work(mem, frame, 56) || !Work(mem, src, 12) ||
            !Work(mem, matrix, 36) || !Work(mem, dst, 12) ||
            Overlap(frame, 56, src, 12) || Overlap(frame, 56, matrix, 36) ||
            Overlap(frame, 56, dst, 12) || PgxpMemory.HasProjection(src, 3) ||
            PgxpMemory.HasProjection(matrix, 9)) return false;

        var v = At<Vector>(mem, src);
        var x = At<Vector>(mem, matrix);
        var y = At<Vector>(mem, matrix + 12);
        var z = At<Vector>(mem, matrix + 24);
        var result = new Vector(Mul(v.X,x.X) + Mul(v.Y,y.X) + Mul(v.Z,z.X),
                                Mul(v.X,x.Y) + Mul(v.Y,y.Y) + Mul(v.Z,z.Y),
                                Mul(v.X,x.Z) + Mul(v.Y,y.Z) + Mul(v.Z,z.Z));
        Save(32,16,c.S0); Save(36,17,c.S1); Save(40,18,c.S2);
        Save(44,19,c.S3); Save(48,20,c.S4); Save(52,31,c.RA);
        c.A0 = v.Z;
        c.A1 = z.Z;
        Scalar((1u << 4) | (1u << 5));
        Game.fixedmult_Orig(c, mem);
        c.V1 = result.X;
        c.A3 = result.Y;
        c.T0 = result.Z;
        Scalar((1u << 3) | (1u << 7) | (1u << 8));
        Write(frame + 16);
        Write(dst);
        return true;

        void Save(uint offset, int reg, uint value)
        {
            mem.WriteU32(frame + offset, value);
            if (Pgxp.CpuTracking) PgxpCpu.Sw(reg, frame + offset, value);
        }
        void Write(uint address)
        {
            mem.WriteU32(address, result.X);
            mem.WriteU32(address + 4, result.Y);
            mem.WriteU32(address + 8, result.Z);
            PgxpCpu.InvalidateMem(address, result.X);
            PgxpCpu.InvalidateMem(address + 4, result.Y);
            PgxpCpu.InvalidateMem(address + 8, result.Z);
        }
    }

    public static bool Advance(CpuContext c, PSMemory mem)
    {
        uint id = c.S2;
        if (!Mapped(mem, id, 0xb8) || SimulationState.ReadVehicle_Active(mem, id) == 0 ||
            PgxpMemory.HasProjection(id + 0xa0, 6)) return false;
        var body = new VehicleState { Position = Read(mem, id + 0xa0), Velocity = Read(mem, id + 0xac) };
        var delta = body.Velocity.Delta();
        var pos = body.Position;
        c.A1 = 0xcccc;
        if ((SimulationState.ReadSetup_Options(mem, 0x801144a4) & 4) != 0)
        {
            c.S0 = Mul(delta.X, c.A1);
            c.S1 = delta.Y;
            LastProduct(c, mem, delta.Z, c.A1, 0x800a29dc);
            body.Position = new(pos.X + c.S0, pos.Y + c.S1, pos.Z + c.V0);
            c.A0 = body.Position.Z;
            c.V1 = body.Position.Y;
        }
        else
        {
            body.Position = new(pos.X + delta.X, pos.Y + delta.Y, pos.Z + delta.Z);
            c.V0 = delta.Z;
            c.V1 = body.Position.Z;
        }
        if (Pgxp.CpuTracking)
        {
            PgxpCpu.Invalidate(2);
            PgxpCpu.Invalidate(3);
            PgxpCpu.Invalidate(5);
        }
        StoreVector(mem, id + 0xa0, body.Position);
        return true;
    }

    public static bool ResolveLocal(CpuContext c, PSMemory mem)
    {
        uint id = c.S5;
        if (!Mapped(mem, id, 0x430) || PgxpMemory.HasProjection(id + 0xac, 3) ||
            PgxpMemory.HasProjection(id + 0x114, 3) || PgxpMemory.HasProjection(id + 0x1c4, 9)) return false;
        var body = new VehicleState
        {
            Velocity = Read(mem, id + 0xac), Angular = Read(mem, id + 0x114),
            Right = Read(mem, id + 0x1c4), Up = Read(mem, id + 0x1d0), Forward = Read(mem, id + 0x1dc)
        };
        StoreVector(mem, id + 0x418, body.Local(body.Velocity));
        Store(mem, id + 0x424, body.Angular.Dot(body.Right));
        Store(mem, id + 0x428, body.Angular.Dot(body.Up));
        LastProduct(c, mem, body.Angular.Z, body.Forward.Z, 0x800ad028);
        c.S1 = Mul(body.Angular.Y, body.Forward.Y);
        c.S0 = Mul(body.Angular.X, body.Forward.X) + c.S1 + c.V0;
        return true;
    }
}
