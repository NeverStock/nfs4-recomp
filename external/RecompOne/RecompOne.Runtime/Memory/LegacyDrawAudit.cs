namespace RecompOne.Runtime.Memory;

public sealed class LegacyDrawAudit
{
    private readonly string?[] _writers;
    private readonly Dictionary<(string Tag, string Command, byte Opcode), int> _packets = [];
    private readonly Dictionary<string, int> _arenaWriters = [];
    private readonly Dictionary<string, int> _orderWriters = [];
    private readonly Dictionary<string, int> _cursorWriters = [];
    private readonly Dictionary<(string Source, uint View, uint Layer), int> _unregisteredLayers = [];
    private readonly List<(uint Start, uint End)> _orders = [];
    private readonly Dictionary<uint, int> _clears = [];
    private uint _arenaStart, _arenaEnd;
    private int _frames;

    internal LegacyDrawAudit(uint ramSize) => _writers = new string?[ramSize / 4];

    public void BeginFrame()
    {
        if (_frames != 0 && _frames % 120 == 0)
        {
            Console.WriteLine($"[Draw audit] arena writes {_arenaWriters.Values.Sum()}, order writes {_orderWriters.Values.Sum()}, table clears {_clears.Values.Sum()}, submitted packets {_packets.Values.Sum()}, cursor writes {_cursorWriters.Values.Sum()}, unregistered draws {_unregisteredLayers.Values.Sum()}");
            foreach (var ((tag, command, opcode), count) in _packets.OrderByDescending(e => e.Value))
                Console.WriteLine($"[Draw audit] {count,6} packet {opcode:X2} {tag} / {command}");
            foreach (var (caller, count) in _arenaWriters.OrderByDescending(e => e.Value))
                Console.WriteLine($"[Draw audit] {count,6} arena {caller}");
            foreach (var (caller, count) in _orderWriters.OrderByDescending(e => e.Value))
                Console.WriteLine($"[Draw audit] {count,6} order {caller}");
            foreach (var (caller, count) in _cursorWriters.OrderByDescending(e => e.Value))
                Console.WriteLine($"[Draw audit] {count,6} cursor {caller}");
            foreach (var (address, count) in _clears.OrderByDescending(e => e.Value))
                Console.WriteLine($"[Draw audit] {count,6} clear caller {address:X8}");
            foreach (var ((source, view, layer), count) in _unregisteredLayers.OrderByDescending(e => e.Value).Take(12))
                Console.WriteLine($"[Draw audit] {count,6} native draw layer {layer:X8} view {view:X8} {source}");
            _packets.Clear();
            _arenaWriters.Clear();
            _orderWriters.Clear();
            _cursorWriters.Clear();
            _clears.Clear();
            _unregisteredLayers.Clear();
        }

        _frames++;
        EndFrame();
    }

    public void EndFrame()
    {
        _orders.Clear();
        _arenaStart = _arenaEnd = 0;
    }

    public void WatchArena(uint start, uint end)
    {
        _arenaStart = Normalize(start);
        _arenaEnd = Normalize(end);
    }

    public void WatchOrder(uint start, uint count)
    {
        uint offset = Normalize(start);
        if (count > 0) _orders.Add((offset, offset + 4 * count));
    }

    public void RecordClear(uint caller) => Increment(_clears, caller);

    public void RecordUnregisteredLayer(string caller, uint view, uint layer) => Increment(_unregisteredLayers, (caller, view, layer));

    internal void RecordPacketCursor(string? caller)
    {
        if (caller != "Draw_StartFrameRender__Fv_Orig") Increment(_cursorWriters, caller ?? "unknown");
    }

    internal void RecordWrite(uint offset, int size, string? caller)
    {
        string source = caller ?? "unknown";
        for (uint word = offset >> 2; word <= (offset + (uint)size - 1) >> 2; word++)
            _writers[word] = source;
        if (offset >= _arenaStart && offset < _arenaEnd) Increment(_arenaWriters, source);
        foreach (var (start, end) in _orders)
            if (offset >= start && offset < end)
            {
                Increment(_orderWriters, source);
                break;
            }
    }

    internal void RecordPacket(uint address, byte opcode) => Increment(_packets,
        (_writers[Normalize(address) >> 2] ?? "unknown", _writers[Normalize(address + 4) >> 2] ?? "unknown", opcode));

    private uint Normalize(uint address) => address & ((uint)_writers.Length * 4 - 1);

    private static void Increment<TKey>(Dictionary<TKey, int> counts, TKey key) where TKey : notnull =>
        counts[key] = counts.GetValueOrDefault(key) + 1;
}
