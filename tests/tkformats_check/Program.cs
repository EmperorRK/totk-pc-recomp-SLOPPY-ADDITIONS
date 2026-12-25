// Checks tools/tkformats, the archive (SARC), data (BYML) and message (MSBT) code of totk_tkmerge.
//
//   dotnet run -c Release --project tests/tkformats_check [-- <folder with the extracted RomFS>]
//
// Without a folder it checks documents made here: every node type in both byte orders, sharing, alignment, and the
// changelog nodes of .tkcl mods against bytes written down below. With a folder it also reads every archive, data and
// message file of the game, writes it again and reads that back: nothing may be lost. It prints only names and counts.
using System.Collections.Concurrent;
using System.Diagnostics;
using BymlLibrary;
using BymlLibrary.Nodes.Containers;
using BymlLibrary.Nodes.Containers.HashMap;
using MessageStudio.Formats.BinaryText;
using Revrs;
using SarcLibrary;
using ZstdSharp;

int failed = 0;
void Check(string what, bool ok)
{
    if (ok) return;
    failed++;
    Console.WriteLine($"FAILED: {what}");
}

static byte[] WriteByml(Byml node, Endianness endianness = Endianness.Little, ushort version = 7)
{
    using MemoryStream stream = new();
    node.WriteBinary(stream, endianness, version);
    return stream.ToArray();
}

// Bit for bit, unlike Byml.ValueEqualityComparer, which allows floating point numbers a small distance.
static bool Same(Byml? a, Byml? b)
{
    if (a is null || b is null) return a is null && b is null;
    if (a.Type != b.Type) return false;
    switch (a.Value, b.Value) {
        case (float x, float y): return BitConverter.SingleToInt32Bits(x) == BitConverter.SingleToInt32Bits(y);
        case (double x, double y): return BitConverter.DoubleToInt64Bits(x) == BitConverter.DoubleToInt64Bits(y);
        case (byte[] x, byte[] y): return x.AsSpan().SequenceEqual(y);
        case (BymlMap x, BymlMap y): return x.Count == y.Count && x.Zip(y).All(p => p.First.Key == p.Second.Key && Same(p.First.Value, p.Second.Value));
        case (BymlHashMap32 x, BymlHashMap32 y): return x.Count == y.Count && x.Zip(y).All(p => p.First.Key == p.Second.Key && Same(p.First.Value, p.Second.Value));
        case (BymlHashMap64 x, BymlHashMap64 y): return x.Count == y.Count && x.Zip(y).All(p => p.First.Key == p.Second.Key && Same(p.First.Value, p.Second.Value));
        case (BymlArray x, BymlArray y): return x.Count == y.Count && x.Zip(y).All(p => Same(p.First, p.Second));
        case (BymlArrayChangelog x, BymlArrayChangelog y):
            return x.Count == y.Count && x.Zip(y).All(p => p.First.Index == p.Second.Index && p.First.Change == p.Second.Change
                && Same(p.First.Node, p.Second.Node) && Same(p.First.KeyPrimary, p.Second.KeyPrimary) && Same(p.First.KeySecondary, p.Second.KeySecondary));
        default: return Equals(a.Value, b.Value);
    }
}

// Every node type, both byte orders.
BymlMap all = new() {
    { "text", "Größe 剣" }, { "empty", "" }, { "bool", true }, { "int", -5 }, { "uint", 0xFFFFFFFF }, { "float", 1.5f },
    { "minusZero", -0f }, { "infinity", float.PositiveInfinity }, { "long", long.MinValue }, { "ulong", ulong.MaxValue },
    { "double", 0.1 }, { "null", new Byml() }, { "bytes", new byte[] { 1, 2, 3 } }, { "remove", BymlChangeType.Remove },
    { "list", new BymlArray { 1, "a", new BymlArray(), new BymlMap { { "k", 2 } } } },
    { "hash32", new BymlHashMap32 { { 0x80000000, "high" }, { 2, 1f } } },
    { "hash64", new BymlHashMap64 { { 0x1122334455667788, 1UL }, { 2, "low" } } },
    { "changes", new BymlArrayChangelog { (1, BymlChangeType.Edit, "new", "key", 7u), (2, BymlChangeType.Remove, new Byml()) } }
};
foreach (var order in new[] { Endianness.Little, Endianness.Big }) {
    var back = Byml.FromBinary(WriteByml(all, order, 4), out var foundOrder, out var foundVersion);
    Check($"every node type survives, {order}", Same(all, back) && foundOrder == order && foundVersion == 4);
}
Check("a mod changelog has the bytes .tkcl archives use", Convert.ToHexString(WriteByml(new BymlArrayChangelog {
    (3, BymlChangeType.Edit, 5, "kp", 7u), (4, BymlChangeType.Edit, 6L, "kp", null)
})) == "59420700000000001000000020000000" + "C20100000C0000000F0000006B700000"
     + "FD020000" + "0300000001000000050000000000000007000000" + "0400000001000000540000000000000000000000"
     + "D1A0D300" + "D4A00000" + "0600000000000000");

// What is the same is stored once, and read back as nodes that change on their own.
var shared = WriteByml(new BymlArray { new BymlArray { 1f }, new BymlArray { 1f } });
Check("equal lists are stored once", shared.Length < WriteByml(new BymlArray { new BymlArray { 1f }, new BymlArray { 2f } }).Length);
var twins = Byml.FromBinary(shared).GetArray();
twins[0].GetArray().Add(2);
Check("a shared list changes alone", twins[1].GetArray().Count == 1);
Check("0 and -0 are not stored as one", WriteByml(new BymlArray { new BymlArray { 0f }, new BymlArray { -0f } }).Length > shared.Length);

var near = Byml.ValueEqualityComparer.Default;
Check("numbers less than 0.0001 apart count as equal", near.Equals(1f, 1.00005f) && !near.Equals(1f, 1.0002f)
    && near.GetHashCode(1f) == near.GetHashCode(1.00005f));
Check("a type is part of the value", !near.Equals(1, 1u) && near.Equals(new BymlMap { { "a", 1 } }, new BymlMap { { "a", 1 } }));

// Archives.
Sarc archive = new() { ["a.bin"] = new byte[] { 1, 2, 3 }, ["Dir/b.byml"] = WriteByml(all), ["empty.txt"] = Array.Empty<byte>() };
byte[] texture = new byte[64];
"BNTX"u8.CopyTo(texture);
(texture[0xC], texture[0xD], texture[0xE], texture[0x1C]) = (0xFF, 0xFE, 12, 64);
using (var stream = archive.OpenWrite("t.bntx")) stream.Write(texture);
foreach (var order in new[] { Endianness.Little, Endianness.Big }) {
    using MemoryStream stream = new();
    archive.Write(stream, order);
    byte[] bytes = stream.ToArray();
    var back = Sarc.FromBinary(bytes);
    Check($"an archive survives, {order}", back.Endianness == order && back.Count == archive.Count
        && archive.All(file => back[file.Key].AsSpan().SequenceEqual(file.Value)));
    Check($"files start on their boundary, {order}", back["t.bntx"].Offset % 4096 == 0 && back["Dir/b.byml"].Offset % 128 == 0);
    RevrsReader reader = new(bytes);
    ImmutableSarc sarc = new(ref reader);
    Check($"a file is found by name, {order}", sarc.TryGet("a.bin", out var entry)
        && bytes.AsSpan()[entry.DataStartOffset..entry.DataEndOffset].SequenceEqual((byte[])[1, 2, 3]) && !sarc.TryGet("a.bix", out _));
    SarcTools.JumpToEntry(stream, "a.bin", out int size);
    Check($"a stream jumps to a file, {order}", size == 3 && stream.ReadByte() == 1);
}

// Messages, with a control code that holds a zero unit.
Msbt messages = new() {
    ["Second"] = new MsbtEntry { Text = "a\u000E\u0000\u0003\u0002\u0000b", Attribute = "note" }, ["First"] = new MsbtEntry { Text = "" }
};
using (MemoryStream stream = new()) {
    messages.WriteBinary(stream);
    var back = Msbt.FromBinary(stream.ToArray());
    Check("messages survive", back.Keys.SequenceEqual(messages.Keys) && back["Second"].Text == messages["Second"].Text
        && back["Second"].Attribute == "note" && back["First"].Text == "");
}

foreach (var bad in new byte[][] { [], new byte[64], "YB"u8.ToArray() }) {
    bool refused = false;
    try { Byml.FromBinary(bad); } catch (InvalidDataException) { refused = true; }
    Check("a damaged file is refused", refused);
}

if (args.Length > 0) CheckGame(args[0]);
Console.WriteLine(failed == 0 ? "tkformats: OK" : $"tkformats: {failed} failed");
return failed == 0 ? 0 : 1;

void CheckGame(string romfs)
{
    var watch = Stopwatch.StartNew();
    Dictionary<uint, byte[]> dictionaries = [];
    using (Decompressor plain = new()) {
        foreach (var (_, data) in Sarc.FromBinary(plain.Unwrap(File.ReadAllBytes(Path.Combine(romfs, "Pack", "ZsDic.pack.zs"))).ToArray())) {
            dictionaries[BitConverter.ToUInt32(data.AsSpan(4))] = data.ToArray();
        }
    }

    using ThreadLocal<Dictionary<uint, Decompressor>> decompressors = new(() => []);
    byte[] Unpack(byte[] data)
    {
        // The frame header's low two bits give the size of the dictionary number after it.
        int at = (data[4] & 0x20) != 0 ? 5 : 6;
        uint id = (data[4] & 3) switch { 1 => data[at], 2 => BitConverter.ToUInt16(data, at), 3 => BitConverter.ToUInt32(data, at), _ => 0u };
        if (!decompressors.Value!.TryGetValue(id, out var zstd)) {
            decompressors.Value[id] = zstd = new Decompressor();
            if (id != 0) zstd.LoadDictionary(dictionaries[id]);
        }
        return zstd.Unwrap(data).ToArray();
    }

    ConcurrentQueue<string> wrong = [];
    int archives = 0, documents = 0, texts = 0;
    void Visit(string name, ArraySegment<byte> data)
    {
        ReadOnlySpan<byte> bytes = data;
        if (bytes.Length < 16) return;
        using MemoryStream stream = new();
        if (bytes.StartsWith("SARC"u8)) {
            Interlocked.Increment(ref archives);
            var sarc = Sarc.FromBinary(data);
            sarc.Write(stream);
            var back = Sarc.FromBinary(stream.ToArray());
            if (back.Count != sarc.Count || !sarc.All(file => back[file.Key].AsSpan().SequenceEqual(file.Value))) wrong.Enqueue(name);
            foreach (var (inner, content) in sarc) Visit($"{name}/{inner}", content);
        }
        else if ((bytes.StartsWith("YB"u8) || bytes.StartsWith("BY"u8)) && bytes[2] + bytes[3] < 16) {
            Interlocked.Increment(ref documents);
            var node = Byml.FromBinary(bytes, out var order, out var version);
            node.WriteBinary(stream, order, version);
            if (!Same(node, Byml.FromBinary(stream.ToArray()))) wrong.Enqueue(name);
        }
        else if (bytes.StartsWith("MsgStdBn"u8)) {
            Interlocked.Increment(ref texts);
            var before = Msbt.FromBinary(data);
            before.WriteBinary(stream);
            var after = Msbt.FromBinary(stream.ToArray());
            if (before.Count != after.Count || !before.All(m => after[m.Key].Text == m.Value.Text && (after[m.Key].Attribute ?? "") == (m.Value.Attribute ?? ""))) {
                wrong.Enqueue(name);
            }
        }
    }

    // Folders without such files, and the two file types with a compression of their own.
    string[] skip = ["Cave", "Model", "Shader", "Sound", "TerrainArc", "TexToGo", "Voice", "VolumeStats"];
    var files = Directory.EnumerateDirectories(romfs).Where(folder => !skip.Contains(Path.GetFileName(folder)))
        .SelectMany(folder => Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories))
        .Where(file => !file.EndsWith(".mc") && !file.EndsWith(".ta.zs"));
    Parallel.ForEach(files, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, Environment.ProcessorCount / 2) }, file => {
        try {
            byte[] data = File.ReadAllBytes(file);
            Visit(Path.GetRelativePath(romfs, file), file.EndsWith(".zs") ? Unpack(data) : data);
        }
        catch (Exception ex) {
            wrong.Enqueue($"{Path.GetRelativePath(romfs, file)}: {ex.GetType().Name}: {ex.Message}");
        }
    });
    foreach (string name in wrong.Order().Take(20)) Console.WriteLine($"FAILED: {name}");
    failed += wrong.Count;
    Console.WriteLine($"game files: {archives} archives, {documents} data files, {texts} message files, {wrong.Count} wrong, {watch.Elapsed.TotalSeconds:f0} s");
}
