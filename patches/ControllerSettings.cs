using RecompOne.Runtime.Config;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Host.Window;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class ControllerSettings
{
    // Effects P1/P2 followed by Impact P1/P2. The front end uses bytes,
    // while the race options stream expands each level to a word.
    private const uint Front = 0x80115c11, Race = 0x8011454c, Presets = 0x80114504;
    private static readonly string[] Keys = ["ShockEffects1", "ShockEffects2", "ShockImpact1", "ShockImpact2"];

    internal static void Save(string key, Action update)
    {
        GpuJobs.Run(() =>
        {
            update();
            try { ConfigManager.SaveView(PanelManager.Panels); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                Console.Error.WriteLine($"[Game Options] Could not save {key}: {e.Message}");
            }
        });
    }

    internal static void Restore(IMemory m)
    {
        for (uint i = 0; i < Keys.Length; ++i)
        {
            int value = ConfigManager.View.GetInt(Keys[i], -1);
            if (value is >= 0 and <= 127) m.WriteU8(Front + i, (byte)value);
        }
    }

    private static void Level(uint slot, uint value)
    {
        if (value > 127) return;
        var key = Keys[slot];
        if (ConfigManager.View.GetInt(key, -1) != value)
            Save(key, () => ConfigManager.View.SetInt(key, (int)value));
    }

    // Snapshot only the slider being edited. Do not persist the game's
    // initialization writes or the intermediate increments of one press.
    internal static uint FrontSlider(IMemory m, uint item)
    {
        uint iterator = m.ReadU32(item + 0x1c);
        uint slot = m.ReadU32(iterator + 4) - Front;
        if (slot != 0 && slot != 2) return uint.MaxValue;
        uint port = m.ReadU8(m.ReadU32(iterator + 0x10));
        return port > 1 ? uint.MaxValue : ((slot + port) << 8) | m.ReadU8(Front + slot + port);
    }

    internal static void FrontChanged(IMemory m, uint previous)
    {
        uint slot = previous >> 8;
        if (slot >= Keys.Length) return;
        byte value = m.ReadU8(Front + slot);
        if (value != (previous & 255)) Level(slot, value);
    }

    internal static void RaceChanged(IMemory m, uint address)
    {
        uint offset = address - Race;
        if (offset < 16 && offset % 4 == 0) Level(offset / 4, m.ReadU32(address));
    }

    // Use the caller's spare two bytes for both measurement and drawing.
    // The guest's option strings and three-entry binding table stay intact.
    internal static void PauseChoice(IMemory m, uint item, uint scratch)
    {
        bool modern = m.ReadU32(item + 4) == 21 && HostWindow.GraphicsOptions.ModernDriving;
        m.WriteU16(scratch, modern ? (ushort)'M' : (ushort)0);
    }

    internal static bool Step(IMemory m, uint iterator, bool forward)
    {
        if (m.ReadU32(iterator + 4) != Presets) return false;
        uint port = m.ReadU8(m.ReadU32(iterator + 12));
        if (port > 1) return false;
        uint slot = Presets + 4 * port;
        bool modern = HostWindow.GraphicsOptions.ModernDriving;
        if (modern) m.WriteU32(slot, forward ? 0u : 2u);
        else if (m.ReadU32(slot) != (forward ? 2u : 0u)) return false;
        const string key = nameof(HostWindow.GraphicsOptions.ModernDriving);
        Save(key, () => ConfigManager.View.SetBool(key, !modern));
        return true;
    }
}
