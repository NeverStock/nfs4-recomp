using Recompiled;
using System.Numerics;
using System.Runtime.InteropServices;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;

namespace Nfs4Port;

internal static partial class DesktopVehicles
{
    // This is game-thread telemetry only. Report the first accepted call so
    // validation can distinguish a working kernel from a permanent fallback.
    private static readonly HashSet<string> Seen = [];
    internal static bool Accepted(bool success, string kernel)
    {
        if (success && RecompOne.Runtime.Hle.GpuHle.TraceResolvedMaterials && Seen.Add(kernel))
            Console.WriteLine($"[Simulation] {kernel} active");
        return success;
    }

    public static bool Enabled(IMemory memory) =>
        memory is PSMemory { CanMapSimulation: true };

    // The same storage is visible through the generated Vehicle binding and
    // the legacy callback ABI. Never keep a copy across a callback or IRQ.
    [StructLayout(LayoutKind.Explicit, Size = 0x144)]
    internal struct Body
    {
        [FieldOffset(0x94)] public uint GravityScale;
        [FieldOffset(0xa0)] public Vector Position;
        [FieldOffset(0xac)] public Vector Velocity;
        [FieldOffset(0xf0)] public Vector Right;
        [FieldOffset(0xfc)] public Vector Up;
        [FieldOffset(0x108)] public Vector Forward;
        [FieldOffset(0x114)] public Vector Angular;
        [FieldOffset(0x134)] public Vector Extent;
        [FieldOffset(0x140)] public uint Radius;
    }

    [StructLayout(LayoutKind.Explicit, Size = 0x1c)]
    private struct Wheel
    {
        [FieldOffset(0)] public int Requested;
        [FieldOffset(0x18)] public int Longitudinal;
    }

    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct LaneScores(int Left, int Straight, int Right);

    // The scheduler moves the physics stack to the 1 KiB scratchpad.
    // Permit bounded work records there. Car pointers still require RAM.
    private static bool Work(PSMemory mem, uint addr, int bytes) =>
        Mapped(mem, addr, bytes) || ((addr & 3) == 0 &&
            MemoryMap.ToPhysical(addr) - MemoryMap.ScratchpadBase <= MemoryMap.ScratchpadSize - bytes);

    private static ref readonly T At<T>(PSMemory mem, uint addr) where T : unmanaged
    {
        uint offset = MemoryMap.ToPhysical(addr);
        if (offset >= MemoryMap.ScratchpadBase)
            return ref MemoryMarshal.AsRef<T>(mem.Scratchpad[(int)(offset-MemoryMap.ScratchpadBase)..]);
        return ref MemoryMarshal.AsRef<T>(mem.Ram[(int)offset..]);
    }

    private static bool Overlap(uint a, uint size, uint b, uint length) =>
        (a & 0x1fffffff) < (b & 0x1fffffff) + length &&
        (b & 0x1fffffff) < (a & 0x1fffffff) + size;

    private static void Scalar(uint mask, bool product = false)
    {
        if (!Pgxp.CpuTracking) return;
        while (mask != 0)
        {
            PgxpCpu.Invalidate(BitOperations.TrailingZeroCount(mask));
            mask &= mask - 1;
        }
        if (product) PgxpCpu.InvalidateProduct();
    }

    private static void Product(CpuContext c, uint x, uint y)
    {
        long result = (long)(int)x * (int)y;
        c.LO = (uint)result;
        c.HI = (uint)(result >> 32);
    }

    // Build the four suspension contacts in the car's basis. The terrain
    // search still polls between its copy iterations, in the original order.
    public static bool Contacts(CpuContext c, PSMemory mem)
    {
        uint id = c.S4, sp = c.SP;
        if (!Mapped(mem, id, 0x144) || !Work(mem, sp, 0x9c) ||
            Overlap(id, 0x144, sp, 0x9c) || PgxpMemory.HasProjection(id+0xa0, 3) ||
            PgxpMemory.HasProjection(id+0xf0, 9) || PgxpMemory.HasProjection(id+0x134, 3)) return false;
        ref readonly var car = ref At<Body>(mem, id);
        uint height = (uint)((int)(0u - car.Extent.Y) >> 8);
        var along = car.Forward.Scale8((uint)((int)(13 * car.Extent.Z) >> 12));
        var across = car.Right.Scale8((uint)((int)(7 * car.Extent.X) >> 11));
        var drop = car.Up.Scale8(height);
        var center = car.Position + drop;
        var front = center + along;
        var rear = center - along;
        StoreVector(mem, sp + 0x10, default);
        StoreVector(mem, sp + 0x20, front - across);
        StoreVector(mem, sp + 0x2c, front + across);
        StoreVector(mem, sp + 0x38, rear - across);
        StoreVector(mem, sp + 0x44, rear + across);
        StoreVector(mem, sp + 0x50, car.Up);
        StoreVector(mem, sp + 0x60, along);
        StoreVector(mem, sp + 0x70, across);
        StoreVector(mem, sp + 0x80, center);
        StoreVector(mem, sp + 0x90, drop);
        c.FP = c.A1;
        (c.T6, c.T5, c.T1) = along;
        (c.T4, c.T3, c.T2) = across;
        (c.A1, c.A0, c.V1) = front + across;
        (c.A2, c.A3, c.T0) = rear + across;
        c.V0 = rear.Z - across.Z;
        c.S5 = c.S7 = 0;
        c.S0 = sp + 0xa0;
        c.S1 = id + 0x88;
        c.S2 = id + 8;
        Product(c, height, (uint)((int)car.Up.Z >> 8));
        Scalar(0x40a77ffc, true);
        return true;
    }

    public static bool Gravity(CpuContext c, PSMemory mem)
    {
        uint id = c.S2, sp = c.SP;
        if (!Mapped(mem, id, 0x18c) || !Work(mem, sp, 0x58) ||
            Overlap(id, 0x18c, sp, 0x58) || PgxpMemory.HasProjection(sp+0x20,3) ||
            PgxpMemory.HasProjection(sp+0x50,2) || PgxpMemory.HasProjection(id+0x94,1) ||
            PgxpMemory.HasProjection(id+0xb0,1) || PgxpMemory.HasProjection(id+0xfc,3) ||
            PgxpMemory.HasProjection(id+0x180,3)) return false;
        ref readonly var car = ref At<Body>(mem, id);
        var normal = At<Vector>(mem, sp + 0x20);
        StoreVector(mem, sp + 0x30, normal);
        c.A2 = SimulationState.ReadVehicle_GroundHeight(mem, id);
        Store(mem, id + 0x180, c.V0);
        c.S3 = (c.V0 - c.A2) * SimulationState.ReadFrame_Value32_050(mem, sp);
        c.S4 = SimulationState.ReadVehicle_GroundValue(mem, id);
        c.V1 = car.Velocity.Y - Mul(SimulationState.ReadFrame_Value32_054(mem, sp) * c.S5, car.GravityScale);
        Store(mem, id + 0xb0, c.V1);
        LastProduct(c, mem, car.Up.Z, normal.Z, 0x800a4314);
        c.S1 = Mul(car.Up.Y, normal.Y);
        c.S0 = Mul(car.Up.X, normal.X) + c.S1 + c.V0;
        c.A0 = id;
        c.A1 = sp + 0x30;
        c.A2 = c.S0;
        Store(mem, id + 0x12c, c.A2);
        c.RA = 0x800a4330;
        Scalar(0x801b0078);
        return true;
    }

    // The two update paths use different shifts. Both truncate toward zero.
    private static bool RotationStep(CpuContext c, PSMemory mem, int divisor)
    {
        uint id = c.S1;
        if (!Mapped(mem, id, 0x144) || !Work(mem, c.SP, 0x54) ||
            Overlap(id, 0x144, c.SP, 0x54) || PgxpMemory.HasProjection(id+0x114,3)) return false;
        var step = At<Body>(mem, id).Angular.Divide(divisor);
        StoreVector(mem, c.SP+0x48, step);
        c.V0 = step.Z;
        Scalar(4);
        return true;
    }
    public static bool Rotate64(CpuContext c, PSMemory mem) => RotationStep(c, mem, 64);
    public static bool Rotate32(CpuContext c, PSMemory mem) => RotationStep(c, mem, 16);

    public static bool TireLimit(CpuContext c, PSMemory mem)
    {
        uint wheel = c.S1;
        if (!Work(mem, wheel, 0x1c) || !Mapped(mem, c.S2, 0x444) ||
            !Mapped(mem, c.GP + 0xd9c,4) || PgxpMemory.HasProjection(wheel, 1) ||
            PgxpMemory.HasProjection(wheel+0x18,1)) return false;
        ref readonly var force = ref At<Wheel>(mem, wheel);
        int requested = force.Requested, velocity = force.Longitudinal;
        c.A0 = (uint)requested;
        Scalar(1u << 4);
        if (requested == 0) return true;
        c.V1 = (uint)velocity;
        Scalar(1u << 3);
        if (requested < 0 ? velocity >= 0 : velocity <= 0) return true;
        c.V0 = velocity < requested ? 1u : 0u;
        Scalar(1u << 2);
        if ((int)SimulationState.ReadRace_Traction(mem, c.GP) > 16384)
        {
            byte gear = SimulationState.ReadVehicle_Gear(mem, c.S2);
            if (requested < 0 ? gear == 0 : gear >= 2) return true;
        }
        c.V1 = (uint)(requested < 0 ? Math.Max(velocity, requested) : Math.Min(velocity, requested));
        Store(mem, wheel, c.V1);
        c.S0 = 1;
        Scalar(1u << 16);
        return true;
    }

    // Broad phase short-circuits in Z, X, Y order, including the wrapping
    // difference at int.MinValue. The return register selects the narrow phase.
    public static bool Overlapping(CpuContext c, PSMemory mem)
    {
        if (!Mapped(mem, c.S2, 0x144) || !Mapped(mem, c.S0, 0x144) ||
            PgxpMemory.HasProjection(c.S2+0xa0,3) || PgxpMemory.HasProjection(c.S0+0xa0,3) ||
            PgxpMemory.HasProjection(c.S2+0x140,1) || PgxpMemory.HasProjection(c.S0+0x140,1)) return false;
        ref readonly var a = ref At<Body>(mem, c.S2);
        ref readonly var b = ref At<Body>(mem, c.S0);
        c.V1 = a.Radius + b.Radius;
        static bool Inside(CpuContext c, uint x, uint y)
        {
            c.A1 = x;
            c.A0 = y;
            return (int)((int)(x - y) > 0 ? x - y : y - x) < (int)c.V1;
        }
        c.V0 = Inside(c, a.Position.Z, b.Position.Z) &&
               Inside(c, a.Position.X, b.Position.X) &&
               Inside(c, a.Position.Y, b.Position.Y) ? 1u : 0u;
        Scalar(0x3c);
        return true;
    }

    // Relative orientation of two oriented collision boxes. Unlike the
    // terrain calculation, negative elements truncate toward zero before
    // multiplication. The caller needs the last partial dot product too.
    public static bool CollisionAxes(CpuContext c, PSMemory mem)
    {
        uint dst = c.A1 - 0xcf0;
        if (!Mapped(mem, c.S3, 0x144) || !Mapped(mem, c.S2, 0x144) || !Mapped(mem, dst, 36) ||
            Overlap(c.S3, 0x144, dst, 36) || Overlap(c.S2, 0x144, dst, 36) ||
            PgxpMemory.HasProjection(c.S3+0xf0,9) || PgxpMemory.HasProjection(c.S2+0xf0,9)) return false;
        ref readonly var a = ref At<Body>(mem, c.S3);
        ref readonly var b = ref At<Body>(mem, c.S2);
        var x = b.Right.Divide(256);
        var y = b.Up.Divide(256);
        var z = b.Forward.Divide(256);
        static uint Dot(Vector a, Vector b) => a.X*b.X + a.Y*b.Y + a.Z*b.Z;
        Vector Row(Vector axis) => new(Dot(axis,x), Dot(axis,y), Dot(axis,z));
        StoreVector(mem, dst, Row(a.Right.Divide(256)));
        StoreVector(mem, dst + 12, Row(a.Up.Divide(256)));
        var forward = a.Forward.Divide(256);
        Store(mem, dst + 24, Dot(forward, x));
        Store(mem, dst + 28, Dot(forward, y));
        c.T7 = forward.Y * z.Y;
        c.A0 = forward.X * z.X + c.T7;
        c.A2 = dst;
        c.V1 = forward.Z;
        c.V0 = z.Z;
        Product(c, c.V1, c.V0);
        Scalar(0x805c, true);
        return true;
    }

    private const int AngularLimit = 0x18000;

    private static bool Limit(CpuContext c, PSMemory mem, bool collision)
    {
        if (!Mapped(mem, c.A0, 0x144) || PgxpMemory.HasProjection(c.A0 + 0x114, 3)) return false;
        var velocity = At<Body>(mem, c.A0).Angular;
        void Axis(int value, uint offset)
        {
            int clamped = Math.Clamp(value, -AngularLimit, AngularLimit);
            if (collision)
            {
                if (value >= 0) c.A1 = (uint)clamped;
                c.V1 = (uint)(value < 0 ? clamped : value);
            }
            else
            {
                c.A1 = (uint)value;
                c.V1 = (uint)(value > AngularLimit ? AngularLimit : -AngularLimit);
            }
            c.V0 = value == clamped ? 0u : 1u;
            if (collision || c.V0 != 0) Store(mem, c.A0 + offset, (uint)clamped);
        }
        Axis((int)velocity.X, 0x114);
        Axis((int)velocity.Y, 0x118);
        Axis((int)velocity.Z, 0x11c);
        Scalar(collision && (int)(velocity.X & velocity.Y & velocity.Z) < 0 ? 0xcu : 0x2cu);
        return true;
    }

    public static bool LimitImpact(CpuContext c, PSMemory mem) => Limit(c, mem, true);
    public static bool LimitSpin(CpuContext c, PSMemory mem) => Limit(c, mem, false);

    // Equal merit keeps the current lane. The relative choice remains
    // available to the driver even when the absolute lane is clamped.
    public static bool ChooseLane(CpuContext c, PSMemory mem)
    {
        const uint road = 0x8010d94c;
        if (!Mapped(mem, c.A0, 0x6c8) || Overlap(c.A0,0x6c8,road,0x44) ||
            PgxpMemory.HasProjection(road+0x30,3) || PgxpMemory.HasProjection(c.A0+0x6c4,1)) return false;
        var scores = At<LaneScores>(mem, road + 0x30);
        int lane = (int)SimulationState.ReadVehicle_Lane(mem, c.A0);
        int best = Math.Max(scores.Left, scores.Straight);
        int change = scores.Right > best ? 1 : scores.Left > scores.Straight ? -1 : 0;
        int selected = lane + change;
        Store(mem, road + 0x40, (uint)(change + 1));
        Store(mem, road + 0x3c, (uint)Math.Clamp(selected, 0, 13));
        c.A1 = road;
        c.A2 = (uint)best;
        c.A3 = (uint)scores.Left;
        c.V0 = selected < 0 ? 1u : 13u;
        c.V1 = 2;
        Scalar(0xec);
        return true;
    }

    public static bool Steer(CpuContext c, PSMemory mem)
    {
        uint id = c.S0;
        if (!Mapped(mem, id, 0x71c) || !Mapped(mem, c.GP+0x50, 4) ||
            PgxpMemory.HasProjection(id+0x558,1) || PgxpMemory.HasProjection(id+0x574,1) ||
            PgxpMemory.HasProjection(id+0x718,1) || PgxpMemory.HasProjection(c.GP+0x50,1)) return false;
        int target = (int)SimulationState.ReadVehicle_DesiredLateral(mem, id);
        int lateral = (int)SimulationState.ReadVehicle_Lateral(mem, id);
        int desired = (int)SimulationState.ReadVehicle_SteeringTarget(mem, id);
        int step = (int)SimulationState.ReadRace_SteerStep(mem, c.GP) * 13107;
        int start = desired;
        if ((target < lateral && lateral < desired - 65536) ||
            (desired + 65536 < lateral && lateral < target)) start = lateral;
        int next = start;
        if (start < target) next = start + step;
        if (start > target) next = start - step;
        bool crossed = start < target ? next > target : start > target && next < target;
        if (start != desired || start != target)
            Store(mem, id+0x718, (uint)(crossed ? target : next));
        c.A0 = (uint)target;
        c.A1 = (uint)lateral;
        c.A2 = (uint)step;
        c.V1 = (uint)start;
        c.V0 = start == target ? (uint)(start - step) : crossed ? 1u : 0u;
        Scalar(0x7c);
        return true;
    }

    public static bool Direction(CpuContext c, PSMemory mem)
    {
        uint id = c.A0;
        if (!Mapped(mem, id, 0x56c) || PgxpMemory.HasProjection(id+0x550,1) ||
            PgxpMemory.HasProjection(id+0x568,1) || PgxpMemory.HasProjection(id+0x260,1)) return false;
        c.A1 = 0x8e38e;
        c.V0 = (int)SimulationState.ReadVehicle_Speed(mem, id) < (int)c.A1 ? 1u : 0u;
        if ((SimulationState.ReadVehicle_Flags(mem, id) & 32) != 0)
        {
            c.V1 = SimulationState.ReadSetup_Mode(mem, 0x801144a4);
            PgxpCpu.Lw(3, 0x801144a4, c.V1);
        }
        if (c.V0 != 0)
        {
            c.V0 = SimulationState.ReadVehicle_Direction(mem, id);
            Store(mem, id+0x554, c.V0);
        }
        Scalar(0x24);
        return true;
    }
}

