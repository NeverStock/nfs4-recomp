using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using RecompOne.Runtime.Host.Window;

namespace RecompOne.Runtime.Config;

file static class PanelDefaults
{
    public static bool IsOpenByDefault(IPanel p)
    {
        return p.Name == "Output";
    }
}

public static class ConfigManager
{
    private static readonly JsonSerializerOptions _opts = new()
    {
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.Never
    };

    private const string GameConfigPath = "settings.json";
    private const string InterfaceFile = "interface.ini";

    public static GameConfig Game { get; private set; } = new();
    public static ViewConfig View { get; private set; } = new();

    // Keep unknown sections (including layouts from older releases) for
    // compatibility. The game never restores a debugger layout or needs a
    // live ImGui context to save a change made from the in-game menu.
    private static string _otherSections = "";

    public static void Load()
    {
        if (File.Exists(GameConfigPath))
            try
            {
                Game = JsonSerializer.Deserialize<GameConfig>(File.ReadAllText(GameConfigPath), _opts) ??
                       new GameConfig();
            }
            catch
            {
                Game = new GameConfig();
            }
        else
            SaveGame();

        (View, _otherSections) = File.Exists(InterfaceFile)
            ? ParseInterfaceFile(File.ReadAllText(InterfaceFile))
            : (new ViewConfig(), "");
    }

    public static void SaveView(IReadOnlyList<IPanel> panels)
    {
        foreach (var p in panels)
            View.Panels[p.Name] = new PanelState { Open = p.IsOpen };

        var sb = new StringBuilder();
        sb.AppendLine("[RecompOne]");
        foreach (var (key, value) in View.Values)
            sb.AppendLine($"{key}={value}");
        foreach (var (name, state) in View.Panels)
            sb.AppendLine($"Panels.{name}={state.Open}");
        sb.AppendLine();
        sb.Append(_otherSections);
        File.WriteAllText(InterfaceFile, sb.ToString());
    }

    public static void ResetView(IReadOnlyList<IPanel> panels)
    {
        View = new ViewConfig();
        foreach (var p in panels)
            p.IsOpen = PanelDefaults.IsOpenByDefault(p);
        _otherSections = "";
        SaveView(panels);
    }

    public static void SaveGame()
    {
        File.WriteAllText(GameConfigPath, JsonSerializer.Serialize(Game, _opts));
    }

    private static (ViewConfig view, string otherSections) ParseInterfaceFile(string content)
    {
        var view = new ViewConfig();
        var otherLines = new List<string>();
        var inRecompOne = false;

        foreach (var rawLine in content.Split('\n'))
        {
            var line = rawLine.TrimEnd('\r');

            if (line == "[RecompOne]")
            {
                inRecompOne = true;
                continue;
            }

            if (line.StartsWith('['))
                inRecompOne = false;

            if (inRecompOne)
            {
                if (line.Length == 0) continue;
                var eq = line.IndexOf('=');
                if (eq <= 0) continue;
                var key = line[..eq];
                var value = line[(eq + 1)..];
                if (key.StartsWith("Panels."))
                {
                    var panelName = key[7..];
                    var open = bool.TryParse(value, out var b) && b;
                    view.Panels[panelName] = new PanelState { Open = open };
                }
                else
                {
                    view.Values[key] = value;
                }
            }
            else
            {
                otherLines.Add(line);
            }
        }

        // Split adds a final empty entry for a trailing newline. Omit
        // empty separators to keep repeated saves from growing the file.
        return (view, string.Join('\n', otherLines).Trim('\n'));
    }
}