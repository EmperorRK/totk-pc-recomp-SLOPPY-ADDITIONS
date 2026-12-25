using System.Buffers.Binary;
using System.Text;

namespace TotkFormats;

/// <summary>
/// A sound-link or effect-link table (SLink2/*.bslnk, ELink2/*.belnk; magic XLNK, 64-bit layout, versions 0x21 to 0x24)
/// as a tree of values. The file shares names, numbers, curves and conditions between entries through tables; here every
/// entry holds its own values, so two files can be compared and combined, and Write builds the tables again.
///
/// Layout (little-endian). Header, 0x60 bytes: +4 file size, +8 version, +0xC number of asset parameter values, +0x10
/// asset parameter sets, +0x14 trigger parameter sets, +0x18 trigger sets position, +0x20 local property names position,
/// +0x28 their number, +0x2C number of enum value names (they follow), +0x30 direct values, +0x34 ranges, +0x38 curves,
/// +0x3C curve points, +0x40 extra region (sound group limits, then the users), +0x48 users, +0x50 conditions,
/// +0x58 names. Then the CRC-32 of each user's name in ascending order, the users' positions, the parameter definitions
/// (kept as bytes), and the tables in the order of the header.
///
/// A parameter is kind &lt;&lt; 24 | index: 0 a direct value, 1 a name, 2 a curve, 4 a group limit list (position in the
/// extra region), 5 a set of bits among the direct values, and 3 and 6 upward a range, the kind being the random distribution.
/// </summary>
public sealed class Xlink
{
    internal const uint None = 0xFFFFFFFF;
    internal const int HeaderSize = 0x60;
    internal const int UserHeaderSize = 0x38;
    internal const int CallSize = 0x30;

    public uint Version { get; init; }
    /// <summary>The parameter definitions as in the file. Files whose definitions differ cannot be combined.</summary>
    public required byte[] Definitions { get; init; }
    /// <summary>The users by the CRC-32 of their name.</summary>
    public SortedDictionary<uint, XlinkUser> Users { get; init; } = [];

    /// <summary>
    /// Every name in the file. Some are named by nothing else in it (the users' own names, whose CRC-32 is the key), so
    /// they are kept here to be written again.
    /// </summary>
    public string[] Names { get; init; } = [];
    /// <summary>The file's list of enum values, with the ones no condition uses.</summary>
    public string[] EnumNames { get; init; } = [];

    /// <summary>Reads a decompressed file. Throws InvalidDataException when it is not one this class can hold.</summary>
    public static Xlink Read(byte[] data)
    {
        try {
            return new XlinkReader(data).Read();
        }
        catch (Exception ex) when (ex is ArgumentException or IndexOutOfRangeException or OverflowException) {
            throw new InvalidDataException("The link table is damaged: a position lies outside the file.", ex);
        }
    }

    public byte[] Write() => new XlinkWriter(this).Write();

    /// <summary>The standard CRC-32, which the file keeps for the names of users, calls and actions.</summary>
    internal static uint Crc32(ReadOnlySpan<byte> bytes)
    {
        uint crc = 0xFFFFFFFF;
        foreach (byte b in bytes) {
            crc ^= b;
            for (int bit = 0; bit < 8; bit++) crc = crc >> 1 ^ ((crc & 1) != 0 ? 0xEDB88320u : 0);
        }
        return ~crc;
    }
}

/// <summary>An array that compares by its elements, for use in records.</summary>
public readonly struct Items<T>(T[] values) : IEquatable<Items<T>>
{
    private readonly T[]? _values = values;
    public T[] Values => _values ?? [];
    public bool Equals(Items<T> other) => Values.AsSpan().SequenceEqual(other.Values, EqualityComparer<T>.Default);
    public override bool Equals(object? obj) => obj is Items<T> other && Equals(other);

    public override int GetHashCode()
    {
        var hash = new HashCode();
        foreach (var v in Values) hash.Add(v);
        return hash.ToHashCode();
    }
}

/// <summary>A value kept from the file that says nothing about its meaning: two of them always count as equal.</summary>
public readonly record struct Kept<T>(T Value)
{
    public bool Equals(Kept<T> other) => true;
    public override int GetHashCode() => 0;
}

/// <summary>A parameter's value: Data is a uint (direct value, set of bits), a string, an XlinkRange, XlinkCurve or XlinkGroups.</summary>
public readonly record struct XlinkValue(byte Kind, object Data);

public sealed record XlinkRange(uint Min, uint Max);

public sealed record XlinkCurve(string Property, bool HasIndex, ushort Type, ushort IsGlobal, uint Unknown10, ushort Unknown16,
    Items<(uint X, uint Y)> Points);

public sealed record XlinkGroup(string Name, uint Limits, uint Unknown);

public sealed record XlinkGroups(Items<XlinkGroup> Entries);

/// <summary>A set of parameters: which ones (bit numbers) and their values.</summary>
public sealed record XlinkParams(Items<(int Bit, XlinkValue Value)> Entries);

/// <summary>
/// When a container plays a call, or when a property change sets off a trigger. Head is the first word (0 a comparison,
/// 1 and 2 a random weight, 3 a blend range, 4 a sequence step); a comparison with an enum has its value's name.
/// </summary>
public sealed record XlinkCondition(uint Head, uint Word1, uint Word2, uint Word3, XlinkEnumKey EnumKey, string? EnumName);

/// <summary>What stands beside an enum value's name: nothing for a global property, its place in the file's list of values
/// for a local one, the name's CRC-32 for the name of an action.</summary>
public enum XlinkEnumKey { None, Index, Hash }

/// <summary>What a container call is, apart from its children. JumpTarget is empty for a jump that leads nowhere.</summary>
public sealed record XlinkContainer(uint Type, uint Unknown0C, string? Property, bool HasIndex, uint Unknown18, ushort Source,
    string? JumpTarget, XlinkGrid? Grid)
{
    public const int Switch = 0, Random = 1, RandomNoRepeat = 2, Blend = 3, Sequence = 4, GridType = 5, Jump = 6;
    public int Kind => (int)(Type & 0xFF);
    /// <summary>Whether the children's conditions choose among them.</summary>
    public bool UsesConditions => Kind is Switch or Random or RandomNoRepeat or Sequence || WatchesProperty;
    /// <summary>A switch, or a blend with the 0x100 bit, follows a property.</summary>
    public bool WatchesProperty => Kind == Switch || Kind == Blend && Type >> 8 != 0;
}

/// <summary>A choice by two enum properties. Cells holds, per pair of values, the child's place among the children or -1.</summary>
public sealed record XlinkGrid(string Property1, string Property2, bool HasIndex1, bool HasIndex2, ushort Unknown24,
    Items<string> Values1, Items<string> Values2, Items<int> Cells);

/// <summary>One sound or effect call: an asset with parameters (Params) or a container of calls (Container, Children).</summary>
public sealed class XlinkCall
{
    public required string Name { get; init; }
    public uint Guid { get; init; }
    /// <summary>The flags without bit 0, which says that the call is a container.</summary>
    public ushort Flags { get; init; }
    public uint EmitCount { get; init; }
    public uint Unknown1C { get; init; }
    public XlinkCondition? Condition { get; init; }
    /// <summary>A condition in a place where nothing reads it: on a call outside every container, in a jump, or in a blend
    /// that follows no property and plays all its children. The game's files have thousands; some mod tools drop them.</summary>
    public XlinkCondition? UnusedCondition { get; init; }
    public XlinkParams? Params { get; init; }
    public XlinkContainer? Container { get; init; }
    public XlinkCall[] Children { get; init; } = [];
    /// <summary>For a call outside every container that still names a parent (left over in the game's files): its path.</summary>
    public string? LeftoverParent { get; init; }

    public string Key => $"{Name}#{Guid:x8}";

    public bool Same(XlinkCall other) => ReferenceEquals(this, other)
        || Name == other.Name && Guid == other.Guid && Flags == other.Flags && EmitCount == other.EmitCount
        && Unknown1C == other.Unknown1C && Condition == other.Condition && Params == other.Params && Container == other.Container
        && XlinkUser.Same(Children, other.Children, static (a, b) => a.Same(b));
}

/// <summary>Plays Target (the path of a call) while an action runs. Start is a frame, or the previous action's name.</summary>
public sealed record XlinkActionTrigger(uint Guid, uint Unknown04, string Target, ulong Start, string? PreviousAction, uint End,
    ushort Flags, Kept<ushort> Filler, XlinkParams? Params, uint Unknown24);

public sealed record XlinkAction(string Name, ushort Unknown0A, Items<XlinkActionTrigger> Triggers);

public sealed record XlinkSlot(string Name, uint Unknown0C, Items<XlinkAction> Actions);

/// <summary>Plays Target when a property's value meets the condition.</summary>
public sealed record XlinkPropertyTrigger(uint Guid, ushort Flags, Kept<ushort> Filler, string Target, XlinkCondition? Condition,
    XlinkParams? Params);

public sealed record XlinkProperty(string Name, uint IsGlobal, uint Unknown14, Items<XlinkPropertyTrigger> Triggers);

public sealed record XlinkAlwaysTrigger(uint Guid, ushort Flags, Kept<ushort> Filler, string Target, XlinkParams? Params);

/// <summary>Everything one object plays.</summary>
public sealed class XlinkUser
{
    public uint Unknown00 { get; init; }
    public ushort Unknown06 { get; init; }
    public string[] LocalProperties { get; init; } = [];
    public XlinkValue[] Params { get; init; } = [];
    public XlinkCall[] Calls { get; init; } = [];
    public XlinkSlot[] Slots { get; init; } = [];
    public XlinkProperty[] Properties { get; init; } = [];
    public XlinkAlwaysTrigger[] Always { get; init; } = [];

    public bool Same(XlinkUser o) => Unknown00 == o.Unknown00 && Unknown06 == o.Unknown06
        && LocalProperties.AsSpan().SequenceEqual(o.LocalProperties) && Params.AsSpan().SequenceEqual(o.Params)
        && Same(Calls, o.Calls, static (a, b) => a.Same(b)) && Slots.AsSpan().SequenceEqual(o.Slots)
        && Properties.AsSpan().SequenceEqual(o.Properties) && Always.AsSpan().SequenceEqual(o.Always);

    internal static bool Same<T>(T[] a, T[] b, Func<T, T, bool> same)
    {
        if (a.Length != b.Length) return false;
        for (int i = 0; i < a.Length; i++) {
            if (!same(a[i], b[i])) return false;
        }
        return true;
    }

    /// <summary>
    /// Names each call of a list by its key, with a counter for calls that share one. Triggers and jumps name a call by
    /// the keys from the top of the user down to it, joined with a line break.
    /// </summary>
    public static string[] Keys<T>(IReadOnlyList<T> list, Func<T, string> key)
    {
        var seen = new Dictionary<string, int>(list.Count, StringComparer.Ordinal);
        var keys = new string[list.Count];
        for (int i = 0; i < keys.Length; i++) {
            string k = key(list[i]);
            int n = seen.GetValueOrDefault(k);
            seen[k] = n + 1;
            keys[i] = n == 0 ? k : $"{k}#{n}";
        }
        return keys;
    }

    /// <summary>Calls visit with each call and its path.</summary>
    public static void Walk(XlinkCall[] calls, string prefix, Action<XlinkCall, string> visit)
    {
        var keys = Keys(calls, static c => c.Key);
        for (int i = 0; i < calls.Length; i++) {
            visit(calls[i], prefix + keys[i]);
            if (calls[i].Children.Length > 0) Walk(calls[i].Children, prefix + keys[i] + "\n", visit);
        }
    }

    /// <summary>Whether every trigger and jump names a call this user has.</summary>
    public bool TargetsExist()
    {
        var paths = new HashSet<string>(StringComparer.Ordinal);
        var wanted = new List<string>();
        Walk(Calls, "", (c, path) => {
            paths.Add(path);
            if (c.Container?.JumpTarget is { Length: > 0 } jump) wanted.Add(jump);
        });
        foreach (var s in Slots) foreach (var a in s.Actions.Values) foreach (var t in a.Triggers.Values) wanted.Add(t.Target);
        foreach (var p in Properties) foreach (var t in p.Triggers.Values) wanted.Add(t.Target);
        foreach (var t in Always) wanted.Add(t.Target);
        return wanted.All(paths.Contains);
    }
}

internal sealed class XlinkReader(byte[] data)
{
    private int _names, _conditions, _assetSets, _triggerSets, _extra;
    private string[] _locals = [], _enums = [];
    private uint[] _direct = [];
    private XlinkRange[] _ranges = [];
    private XlinkCurve[] _curves = [];
    private readonly Dictionary<int, string> _nameCache = [];
    private readonly Dictionary<int, XlinkParams> _assetCache = [];
    private readonly Dictionary<int, XlinkCondition> _conditionCache = [];

    private ushort U16(int at) => BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(at, 2));
    private uint U32(int at) => BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(at, 4));
    private int Count(int at) => checked((int)U32(at));
    private ulong U64(int at) => BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(at, 8));
    private int Pos(int at) => checked((int)U64(at));
    private static int Align(int at, int to) => at + to - 1 & -to;

    private string Name(ulong offset)
    {
        int at = checked(_names + (int)offset);
        if (_nameCache.TryGetValue(at, out var name)) return name;
        int len = data.AsSpan(at).IndexOf((byte)0);
        if (len < 0) throw new InvalidDataException("The link table has a name without an end.");
        return _nameCache[at] = Encoding.UTF8.GetString(data, at, len);
    }

    public Xlink Read()
    {
        if (data.Length < Xlink.HeaderSize || !data.AsSpan(0, 4).SequenceEqual("XLNK"u8)) {
            throw new InvalidDataException("Not a link table (no XLNK).");
        }
        uint version = U32(8);
        if (version is < 0x21 or > 0x24) throw new InvalidDataException($"Link table version 0x{version:x} is not known.");

        _triggerSets = Pos(0x18);
        int names = Pos(0x20), numLocal = Count(0x28), numEnum = Count(0x2C);
        _extra = Pos(0x40);
        int numUser = Count(0x48);
        _conditions = Pos(0x50);
        _names = Pos(0x58);

        int positions = Align(Xlink.HeaderSize + 4 * numUser, 8);
        int defs = Align(positions + 8 * numUser, 8);
        int numUserParams = Count(defs + 4);
        _assetSets = checked(defs + Count(defs));

        _locals = Read(numLocal, i => Name(U64(names + 8 * i)));
        _enums = Read(numEnum, i => Name(U64(names + 8 * (numLocal + i))));
        int at = names + 8 * (numLocal + numEnum);
        _direct = Read(Count(0x30), i => U32(at + 4 * i));
        at += 4 * _direct.Length;
        _ranges = Read(Count(0x34), i => new XlinkRange(U32(at + 8 * i), U32(at + 8 * i + 4)));
        at += 8 * _ranges.Length;
        int numCurve = Count(0x38), points = at + 24 * numCurve;
        _curves = Read(numCurve, i => {
            int c = at + 24 * i, first = U16(c);
            string property = Name(U64(c + 8));
            return new XlinkCurve(property, HasLocal(U16(c + 0x14), property), U16(c + 4), U16(c + 6), U32(c + 0x10),
                U16(c + 0x16), new(Read(U16(c + 2), k => (U32(points + 8 * (first + k)), U32(points + 8 * (first + k) + 4)))));
        });

        var file = new Xlink {
            Version = version, Definitions = data[defs.._assetSets], EnumNames = _enums,
            Names = Encoding.UTF8.GetString(data.AsSpan(_names)).Split('\0', StringSplitOptions.RemoveEmptyEntries).Distinct().ToArray(),
        };
        for (int i = 0; i < numUser; i++) {
            file.Users.Add(U32(Xlink.HeaderSize + 4 * i), ReadUser(Pos(positions + 8 * i), numUserParams));
        }
        return file;
    }

    private static T[] Read<T>(int count, Func<int, T> item)
    {
        var list = new T[count];
        for (int i = 0; i < count; i++) list[i] = item(i);
        return list;
    }

    /// <summary>A local property is named and also given by its place in the table; a global one has 0xFFFF there.</summary>
    private bool HasLocal(ushort index, string property)
    {
        if (index == 0xFFFF) return false;
        if (_locals[index] != property) throw new InvalidDataException($"The link table's property '{property}' has a wrong index.");
        return true;
    }

    private XlinkValue Value(uint raw)
    {
        byte kind = (byte)(raw >> 24);
        int i = (int)(raw & 0xFFFFFF);
        return new XlinkValue(kind, kind switch {
            0 or 5 => _direct[i],
            1 => Name((ulong)i),
            2 => _curves[i],
            4 => Groups(_extra + i),
            3 or (>= 6 and <= 17) => _ranges[i],
            _ => throw new InvalidDataException($"The link table has a parameter of kind {kind}."),
        });
    }

    private XlinkGroups Groups(int at)
        => new(new(Read(Count(at), i => new XlinkGroup(Name(U64(at + 4 + 16 * i)), U32(at + 12 + 16 * i), U32(at + 16 + 16 * i)))));

    private XlinkParams Set(int at, ulong mask, int values)
    {
        var list = new List<(int, XlinkValue)>();
        for (int bit = 0; bit < 64; bit++) {
            if ((mask >> bit & 1) == 0) continue;
            list.Add((bit, Value(U32(values + 4 * list.Count))));
        }
        return new XlinkParams(new(list.ToArray()));
    }

    private XlinkParams AssetSet(int offset)
    {
        if (_assetCache.TryGetValue(offset, out var set)) return set;
        int at = _assetSets + offset;
        return _assetCache[offset] = Set(at, U64(at), at + 8);
    }

    private XlinkParams? TriggerSet(uint offset)
    {
        if (offset == Xlink.None) return null;
        int at = checked(_triggerSets + (int)offset);
        return Set(at, U32(at), at + 4);
    }

    private XlinkCondition? Condition(uint offset)
    {
        if (offset == Xlink.None) return null;
        int at = checked(_conditions + (int)offset);
        if (_conditionCache.TryGetValue(at, out var known)) return known;
        uint head = U32(at), w1 = U32(at + 4);
        XlinkCondition condition;
        switch (head & 0xFF) {
            case 0 when (w1 & 0xFF) == 0:
                string name = Name(U64(at + 0x10));
                uint index = U32(at + 8);
                var key = index == Xlink.None ? XlinkEnumKey.None : index < _enums.Length && _enums[index] == name ? XlinkEnumKey.Index
                    : index == Xlink.Crc32(Encoding.UTF8.GetBytes(name)) ? XlinkEnumKey.Hash
                    : throw new InvalidDataException($"The link table's value '{name}' has a wrong index.");
                condition = new(head, w1, 0, U32(at + 0xC), key, name);
                break;
            case 0 or 3:
                condition = new(head, w1, U32(at + 8), U32(at + 0xC), default, null);
                break;
            case 1 or 2 or 4:
                condition = new(head, w1, 0, 0, default, null);
                break;
            default:
                throw new InvalidDataException($"The link table has a condition of kind {head & 0xFF}.");
        }
        return _conditionCache[at] = condition;
    }

    private XlinkUser ReadUser(int user, int numUserParams)
    {
        int numLocal = U16(user + 4), numCall = Count(user + 8);
        int locals = user + Xlink.UserHeaderSize, userParams = locals + 8 * numLocal;
        int calls = Align(userParams + 4 * numUserParams + 2 * numCall, 4), containers = calls + Xlink.CallSize * numCall;

        // Which call each one belongs to comes from the containers' child ranges: some mod tools leave the parent
        // number of every call at -1, and the game's own files keep parents that hold no children any more.
        var owner = new int[numCall];
        Array.Fill(owner, -1);
        for (int i = 0; i < numCall; i++) {
            int c = calls + Xlink.CallSize * i;
            if ((U16(c + 0xA) & 1) == 0) continue;
            int box = containers + Pos(c + 0x20);
            if ((U32(box) & 0xFF) == XlinkContainer.Jump) continue;
            for (int k = Count(box + 4), last = (int)U32(box + 8); k <= last; k++) {
                if (owner[k] >= 0 || k == i) throw new InvalidDataException("The link table has a call in two containers.");
                owner[k] = i;
            }
        }

        // Paths (XlinkUser.Keys) by call number, from the top down.
        var paths = new string?[numCall];
        void NameGroup(int parent, List<int> members)
        {
            var keys = XlinkUser.Keys(members, i => $"{Name(U64(calls + Xlink.CallSize * i))}#{U32(calls + Xlink.CallSize * i + 0x14):x8}");
            for (int i = 0; i < keys.Length; i++) paths[members[i]] = parent < 0 ? keys[i] : paths[parent] + "\n" + keys[i];
        }
        var children = new List<int>[numCall];
        var top = new List<int>();
        for (int i = 0; i < numCall; i++) (owner[i] < 0 ? top : children[owner[i]] ??= []).Add(i);
        NameGroup(-1, top);
        var queue = new Queue<int>(top);
        int reached = 0;
        while (queue.TryDequeue(out int i)) {
            reached++;
            if (children[i] is not { } list) continue;
            NameGroup(i, list);
            foreach (int k in list) queue.Enqueue(k);
        }
        if (reached != numCall) throw new InvalidDataException("The link table has containers that hold each other.");

        string Path(int i) => paths[i]!;
        string Target(ulong offset)
        {
            if (offset % Xlink.CallSize != 0) throw new InvalidDataException("A link table trigger points between two calls.");
            return Path((int)(offset / Xlink.CallSize));
        }

        XlinkCall Call(int i, bool usesCondition)
        {
            int c = calls + Xlink.CallSize * i;
            ushort flags = U16(c + 0xA);
            bool box = (flags & 1) != 0;
            int parent = (int)U32(c + 0x10);
            if (U64(c + 0x28) is > int.MaxValue and not Xlink.None) throw new InvalidDataException("A link table condition is out of range.");
            var condition = Condition(U32(c + 0x28));
            var container = box ? Container(containers + Pos(c + 0x20)) : null;
            return new XlinkCall {
                Name = Name(U64(c)), Guid = U32(c + 0x14), Flags = (ushort)(flags & ~1), EmitCount = U32(c + 0xC),
                Unknown1C = U32(c + 0x1C), Condition = usesCondition ? condition : null, UnusedCondition = usesCondition ? null : condition,
                Params = box ? null : AssetSet(Pos(c + 0x20)),
                Container = container,
                Children = children[i] is { } list ? list.Select(k => Call(k, container!.UsesConditions)).ToArray() : [],
                LeftoverParent = owner[i] < 0 && parent >= 0 ? Path(parent) : null,
            };
        }

        XlinkContainer Container(int at)
        {
            uint type = U32(at);
            int kind = (int)(type & 0xFF), first = (int)U32(at + 4);
            uint unknown = U32(at + 0xC);
            if (kind > XlinkContainer.Jump) throw new InvalidDataException($"The link table has a container of kind {kind}.");
            var plain = new XlinkContainer(type, unknown, null, false, 0, 0, null, null);
            if (plain.WatchesProperty) {
                string property = Name(U64(at + 0x10));
                return plain with {
                    Property = property, HasIndex = HasLocal(U16(at + 0x1C), property), Unknown18 = U32(at + 0x18), Source = U16(at + 0x1E),
                };
            }
            if (kind == XlinkContainer.Jump) return plain with { JumpTarget = first < 0 ? "" : Path(first) };
            if (kind != XlinkContainer.GridType) return plain;

            string p1 = Name(U64(at + 0x10)), p2 = Name(U64(at + 0x18));
            int n1 = data[at + 0x26], n2 = data[at + 0x27], values = at + 0x28, cells = values + 4 * (n1 + n2), size = (int)U32(at + 8) - first + 1;
            return plain with {
                Grid = new XlinkGrid(p1, p2, HasLocal(U16(at + 0x20), p1), HasLocal(U16(at + 0x22), p2), U16(at + 0x24),
                    new(Read(n1, i => _enums[Count(values + 4 * i)])), new(Read(n2, i => _enums[Count(values + 4 * (n1 + i))])),
                    new(Read(n1 * n2, i => {
                        int cell = (int)U32(cells + 4 * i);
                        if (cell == -1) return -1;
                        if (cell < first || cell >= first + size) throw new InvalidDataException("A link table grid names a call it does not hold.");
                        return cell - first;
                    }))),
            };
        }

        int numSlot = Count(user + 0x14), numAction = Count(user + 0x18), numActionTrigger = Count(user + 0x1C);
        int numProperty = Count(user + 0x20), numPropertyTrigger = Count(user + 0x24), numAlways = Count(user + 0x28);
        int slots = user + Pos(user + 0x30), actions = slots + 16 * numSlot, actionTriggers = actions + 16 * numAction;
        int properties = actionTriggers + 0x28 * numActionTrigger, propertyTriggers = properties + 0x18 * numProperty;
        int always = propertyTriggers + 0x20 * numPropertyTrigger;

        // The triggers of a list are a range of numbers, first and last; last below first is an empty one.
        T[] Range<T>(int first, int last, Func<int, T> item) => last < first ? [] : Read(last - first + 1, i => item(first + i));

        // A mod tool left triggers for calls that are not there (Master Sabers 1.0.4). They are left out: in a rewritten
        // file they would point at other bytes than before.
        T[] Triggers<T>(int first, int last, int table, int size, Func<int, T> item) => Range(first, last, i => table + size * i)
            .Where(t => U64(t + 8) < (ulong)numCall * Xlink.CallSize).Select(item).ToArray();

        XlinkActionTrigger ActionTrigger(int t)
        {
            ushort flags = U16(t + 0x1C);
            bool named = (flags & 0x10) != 0;
            return new(U32(t), U32(t + 4), Target(U64(t + 8)), named ? 0 : U64(t + 0x10), named ? Name(U64(t + 0x10)) : null,
                U32(t + 0x18), flags, new(U16(t + 0x1E)), TriggerSet(U32(t + 0x20)), U32(t + 0x24));
        }

        XlinkPropertyTrigger PropertyTrigger(int t)
        {
            return new(U32(t), U16(t + 4), new(U16(t + 6)), Target(U64(t + 8)), Condition(U32(t + 0x10)), TriggerSet(U32(t + 0x18)));
        }

        return new XlinkUser {
            Unknown00 = U32(user), Unknown06 = U16(user + 6),
            LocalProperties = Read(numLocal, i => Name(U64(locals + 8 * i))),
            Params = Read(numUserParams, i => Value(U32(userParams + 4 * i))),
            Calls = top.Select(i => Call(i, false)).ToArray(),
            Slots = Read(numSlot, i => {
                int s = slots + 16 * i;
                return new XlinkSlot(Name(U64(s)), U32(s + 0xC), new(Range((short)U16(s + 8), (short)U16(s + 0xA), k => {
                    int a = actions + 16 * k;
                    return new XlinkAction(Name(U64(a)), U16(a + 0xA),
                        new(Triggers(U16(a + 8), (int)U32(a + 0xC), actionTriggers, 0x28, ActionTrigger)));
                })));
            }),
            Properties = Read(numProperty, i => {
                int p = properties + 0x18 * i;
                return new XlinkProperty(Name(U64(p)), U32(p + 8), U32(p + 0x14),
                    new(Triggers((int)U32(p + 0xC), (int)U32(p + 0x10), propertyTriggers, 0x20, PropertyTrigger)));
            }),
            Always = Triggers(0, numAlways - 1, always, 0x18,
                t => new XlinkAlwaysTrigger(U32(t), U16(t + 4), new(U16(t + 6)), Target(U64(t + 8)), TriggerSet(U32(t + 0x10)))),
        };
    }
}

internal sealed class XlinkWriter(Xlink file)
{
    /// <summary>Bytes that are written once and then named by where they start.</summary>
    private sealed class Table<TKey>(int capacity) : IDisposable where TKey : notnull
    {
        public readonly ByteWriter Out = new(bigEndian: false, capacity);
        private readonly Dictionary<TKey, uint> _known = [];
        public int Count => _known.Count;

        public uint Add(TKey key, Action<ByteWriter> write)
        {
            if (_known.TryGetValue(key, out uint at)) return at;
            at = (uint)Out.Position;
            write(Out);
            _known.Add(key, at);
            return at;
        }

        public void Dispose() => Out.Dispose();
    }

    private readonly Table<string> _names = new(1 << 20);
    private readonly Table<uint> _direct = new(1 << 12);
    private readonly Table<XlinkRange> _ranges = new(1 << 12);
    private readonly Table<XlinkCurve> _curves = new(1 << 14);
    private readonly Table<XlinkGroups> _groups = new(1 << 12);
    private readonly Table<XlinkCondition> _conditions = new(1 << 16);
    private readonly Table<XlinkParams> _assetSets = new(1 << 19), _triggerSets = new(1 << 12);
    private readonly ByteWriter _points = new(bigEndian: false);
    private readonly Dictionary<string, int> _locals = new(StringComparer.Ordinal), _enums = new(StringComparer.Ordinal);
    private int _numAssetValues;

    /// <summary>The order of names in the file: by their UTF-8 bytes, which is by code point.</summary>
    internal static int CompareNames(string a, string b) => Encoding.UTF8.GetBytes(a).AsSpan().SequenceCompareTo(Encoding.UTF8.GetBytes(b));

    public byte[] Write()
    {
        CollectIndexes();
        AddGroups();

        using var users = new ByteWriter(bigEndian: false, 1 << 23);
        var positions = new List<int>(file.Users.Count);
        foreach (var user in file.Users.Values) {
            users.Align(4);
            positions.Add(users.Position);
            WriteUser(users, user);
        }

        foreach (string name in file.Names) Name(name);

        using var o = new ByteWriter(bigEndian: false, 1 << 23);
        o.Reserve(Xlink.HeaderSize);
        foreach (uint hash in file.Users.Keys) o.Append32(hash);
        o.Align(8);
        int positionTable = o.Reserve(8 * positions.Count);
        o.Append(file.Definitions);
        o.Append(_assetSets.Out.Written);
        o.Set64(0x18, (ulong)o.Position);
        o.Append(_triggerSets.Out.Written);
        o.Set64(0x20, (ulong)o.Position);
        foreach (string name in Ordered(_locals)) o.Append64(Name(name));
        foreach (string name in Ordered(_enums)) o.Append64(Name(name));
        o.Append(_direct.Out.Written);
        o.Append(_ranges.Out.Written);
        o.Append(_curves.Out.Written);
        o.Append(_points.Written);
        o.Set64(0x40, (ulong)o.Position);
        o.Append(_groups.Out.Written);
        int first = o.Position;
        o.Append(users.Written);
        for (int i = 0; i < positions.Count; i++) o.Set64(positionTable + 8 * i, (ulong)(first + positions[i]));
        o.Set64(0x50, (ulong)o.Position);
        o.Append(_conditions.Out.Written);
        o.Set64(0x58, (ulong)o.Position);
        o.Append(_names.Out.Written);

        o.Set8(0, (byte)'X'); o.Set8(1, (byte)'L'); o.Set8(2, (byte)'N'); o.Set8(3, (byte)'K');
        o.Set32(4, (uint)o.Position);
        o.Set32(8, file.Version);
        o.Set32(0xC, (uint)_numAssetValues);
        o.Set32(0x10, (uint)_assetSets.Count);
        o.Set32(0x14, (uint)_triggerSets.Count);
        o.Set32(0x28, (uint)_locals.Count);
        o.Set32(0x2C, (uint)_enums.Count);
        o.Set32(0x30, (uint)_direct.Count);
        o.Set32(0x34, (uint)_ranges.Count);
        o.Set32(0x38, (uint)_curves.Count);
        o.Set32(0x3C, (uint)(_points.Position / 8));
        o.Set32(0x48, (uint)file.Users.Count);
        return o.Written.ToArray();
    }

    private static IEnumerable<string> Ordered(Dictionary<string, int> table) => table.OrderBy(e => e.Value).Select(e => e.Key);

    private ulong Name(string name) => _names.Add(name, o => {
        o.Append(Encoding.UTF8.GetBytes(name));
        o.Reserve(1);
    });

    /// <summary>The file-wide lists of local properties and enum values, both sorted: the ones some user needs.</summary>
    private void CollectIndexes()
    {
        var locals = new HashSet<string>(StringComparer.Ordinal);
        var enums = new HashSet<string>(file.EnumNames, StringComparer.Ordinal);
        void Condition(XlinkCondition? c) { if (c is { EnumKey: not XlinkEnumKey.None }) enums.Add(c.EnumName!); }
        void Params(XlinkParams? p)
        {
            foreach (var (_, value) in p?.Entries.Values ?? []) {
                if (value.Data is XlinkCurve { HasIndex: true } curve) locals.Add(curve.Property);
            }
        }
        foreach (var user in file.Users.Values) {
            locals.UnionWith(user.LocalProperties);
            XlinkUser.Walk(user.Calls, "", (call, _) => {
                Condition(call.Condition ?? call.UnusedCondition);
                Params(call.Params);
                if (call.Container is { HasIndex: true } box) locals.Add(box.Property!);
                if (call.Container?.Grid is not { } grid) return;
                if (grid.HasIndex1) locals.Add(grid.Property1);
                if (grid.HasIndex2) locals.Add(grid.Property2);
                enums.UnionWith(grid.Values1.Values);
                enums.UnionWith(grid.Values2.Values);
            });
            foreach (var p in user.Properties) foreach (var t in p.Triggers.Values) { Condition(t.Condition); Params(t.Params); }
            foreach (var s in user.Slots) foreach (var a in s.Actions.Values) foreach (var t in a.Triggers.Values) Params(t.Params);
            foreach (var t in user.Always) Params(t.Params);
        }
        foreach (string s in locals.Order(Comparer<string>.Create(CompareNames))) _locals.Add(s, _locals.Count);
        foreach (string s in enums.Order(Comparer<string>.Create(CompareNames))) _enums.Add(s, _enums.Count);
    }

    /// <summary>The group limits come before the users in the extra region, so they are written first.</summary>
    private void AddGroups()
    {
        foreach (var user in file.Users.Values) foreach (var p in user.Params) if (p.Data is XlinkGroups) Raw(p);
    }

    private ushort Local(string property, bool hasIndex) => hasIndex ? checked((ushort)_locals[property]) : (ushort)0xFFFF;

    private uint Raw(XlinkValue value)
    {
        uint index = value.Data switch {
            string s => (uint)Name(s),
            uint direct => _direct.Add(direct, o => o.Append32(direct)) / 4,
            XlinkRange r => _ranges.Add(r, o => { o.Append32(r.Min); o.Append32(r.Max); }) / 8,
            XlinkCurve c => _curves.Add(c, o => {
                int at = o.Reserve(24);
                o.Set16(at, checked((ushort)(_points.Position / 8)));
                o.Set16(at + 2, checked((ushort)c.Points.Values.Length));
                o.Set16(at + 4, c.Type);
                o.Set16(at + 6, c.IsGlobal);
                o.Set64(at + 8, Name(c.Property));
                o.Set32(at + 0x10, c.Unknown10);
                o.Set16(at + 0x14, Local(c.Property, c.HasIndex));
                o.Set16(at + 0x16, c.Unknown16);
                foreach (var (x, y) in c.Points.Values) { _points.Append32(x); _points.Append32(y); }
            }) / 24,
            XlinkGroups g => _groups.Add(g, o => {
                o.Append32((uint)g.Entries.Values.Length);
                foreach (var e in g.Entries.Values) { o.Append64(Name(e.Name)); o.Append32(e.Limits); o.Append32(e.Unknown); }
            }),
            _ => throw new InvalidDataException("A link table parameter holds no known value."),
        };
        if (index > 0xFFFFFF) throw new InvalidDataException("The link table is too large: an index needs more than 24 bits.");
        return (uint)value.Kind << 24 | index;
    }

    private uint AssetSet(XlinkParams set) => _assetSets.Add(set, o => {
        var raw = Array.ConvertAll(set.Entries.Values, e => Raw(e.Value));
        o.Append64(set.Entries.Values.Aggregate(0ul, (m, e) => m | 1ul << e.Bit));
        foreach (uint r in raw) o.Append32(r);
        _numAssetValues += raw.Length;
    });

    private uint TriggerSet(XlinkParams? set) => set is null ? Xlink.None : _triggerSets.Add(set, o => {
        var raw = Array.ConvertAll(set.Entries.Values, e => Raw(e.Value));
        o.Append32(set.Entries.Values.Aggregate(0u, (m, e) => m | 1u << e.Bit));
        foreach (uint r in raw) o.Append32(r);
    });

    private uint Condition(XlinkCondition? c) => c is null ? Xlink.None : _conditions.Add(c, o => {
        o.Append32(c.Head);
        o.Append32(c.Word1);
        if ((c.Head & 0xFF) is 1 or 2 or 4) return;
        o.Append32(c.EnumName is not { } name ? c.Word2 : c.EnumKey switch {
            XlinkEnumKey.Index => (uint)_enums[name],
            XlinkEnumKey.Hash => Xlink.Crc32(Encoding.UTF8.GetBytes(name)),
            _ => Xlink.None,
        });
        o.Append32(c.Word3);
        if (c.EnumName is not null) o.Append64(Name(c.EnumName));
    });

    private void WriteUser(ByteWriter o, XlinkUser user)
    {
        // The calls in file order: the user's own first, then the children of each container together, container by
        // container.
        var calls = new List<XlinkCall>(user.Calls);
        var parents = new List<int>(Enumerable.Repeat(-1, user.Calls.Length));
        var firstChild = new List<int>();
        for (int i = 0; i < calls.Count; i++) {
            firstChild.Add(calls.Count);
            foreach (var child in calls[i].Children) { calls.Add(child); parents.Add(i); }
        }
        var numbers = new Dictionary<XlinkCall, int>(calls.Count, ReferenceEqualityComparer.Instance);
        for (int i = 0; i < calls.Count; i++) numbers.Add(calls[i], i);
        var byPath = new Dictionary<string, int>(calls.Count, StringComparer.Ordinal);
        XlinkUser.Walk(user.Calls, "", (call, path) => byPath.Add(path, numbers[call]));
        ulong Target(string path) => (ulong)byPath[path] * Xlink.CallSize;

        int start = o.Reserve(Xlink.UserHeaderSize);
        foreach (string local in user.LocalProperties) o.Append64(Name(local));
        foreach (var p in user.Params) o.Append32(Raw(p));

        // The game looks a call up by name with a binary search over this list.
        var nameBytes = calls.ConvertAll(c => Encoding.UTF8.GetBytes(c.Name));
        foreach (int i in Enumerable.Range(0, calls.Count).Order(Comparer<int>.Create((a, b) => {
            int by = nameBytes[a].AsSpan().SequenceCompareTo(nameBytes[b]);
            return by != 0 ? by : a - b;
        }))) o.Set16(o.Reserve(2), checked((ushort)i));
        while ((o.Position - start) % 4 != 0) o.Reserve(1);

        int table = o.Reserve(Xlink.CallSize * calls.Count), boxes = o.Position, numAsset = 0, numNoRepeat = 0;
        for (int i = 0; i < calls.Count; i++) {
            var call = calls[i];
            int c = table + Xlink.CallSize * i, parent = parents[i];
            if (parent < 0 && call.LeftoverParent is { } left && byPath.TryGetValue(left, out int leftover)) parent = leftover;
            o.Set64(c, Name(call.Name));
            o.Set16(c + 8, call.Container is null ? checked((ushort)numAsset++) : (ushort)0xFFFF);
            o.Set16(c + 0xA, (ushort)(call.Flags | (call.Container is null ? 0 : 1)));
            o.Set32(c + 0xC, call.EmitCount);
            o.Set32(c + 0x10, (uint)parent);
            o.Set32(c + 0x14, call.Guid);
            o.Set32(c + 0x18, Xlink.Crc32(nameBytes[i]));
            o.Set32(c + 0x1C, call.Unknown1C);
            o.Set64(c + 0x28, Condition(call.Condition ?? call.UnusedCondition));
            if (call.Container is not { } box) {
                o.Set64(c + 0x20, AssetSet(call.Params!));
                continue;
            }

            if (box.Kind == XlinkContainer.RandomNoRepeat) numNoRepeat++;
            o.Set64(c + 0x20, (ulong)(o.Position - boxes));
            int first = box.JumpTarget is { } jump ? jump.Length > 0 ? byPath[jump] : -1 : firstChild[i];
            int last = box.JumpTarget is null ? first + call.Children.Length - 1 : first;
            o.Append32(box.Type);
            o.Append32((uint)first);
            o.Append32((uint)last);
            o.Append32(box.Unknown0C);
            if (box.WatchesProperty) {
                o.Append64(Name(box.Property!));
                o.Append32(box.Unknown18);
                int at = o.Reserve(4);
                o.Set16(at, Local(box.Property!, box.HasIndex));
                o.Set16(at + 2, box.Source);
            }
            else if (box.Grid is { } grid) {
                o.Append64(Name(grid.Property1));
                o.Append64(Name(grid.Property2));
                int at = o.Reserve(8);
                o.Set16(at, Local(grid.Property1, grid.HasIndex1));
                o.Set16(at + 2, Local(grid.Property2, grid.HasIndex2));
                o.Set16(at + 4, grid.Unknown24);
                o.Set8(at + 6, checked((byte)grid.Values1.Values.Length));
                o.Set8(at + 7, checked((byte)grid.Values2.Values.Length));
                foreach (string v in grid.Values1.Values) o.Append32((uint)_enums[v]);
                foreach (string v in grid.Values2.Values) o.Append32((uint)_enums[v]);
                foreach (int cell in grid.Cells.Values) o.Append32(cell < 0 ? Xlink.None : (uint)(first + cell));
            }
        }

        var actions = user.Slots.SelectMany(s => s.Actions.Values).ToArray();
        var actionTriggers = actions.SelectMany(a => a.Triggers.Values).ToArray();
        var propertyTriggers = user.Properties.SelectMany(p => p.Triggers.Values).ToArray();
        o.Set32(start, user.Unknown00);
        o.Set16(start + 4, checked((ushort)user.LocalProperties.Length));
        o.Set16(start + 6, user.Unknown06);
        o.Set32(start + 8, (uint)calls.Count);
        o.Set32(start + 0xC, (uint)numAsset);
        o.Set32(start + 0x10, (uint)numNoRepeat);
        o.Set32(start + 0x14, (uint)user.Slots.Length);
        o.Set32(start + 0x18, (uint)actions.Length);
        o.Set32(start + 0x1C, (uint)actionTriggers.Length);
        o.Set32(start + 0x20, (uint)user.Properties.Length);
        o.Set32(start + 0x24, (uint)propertyTriggers.Length);
        o.Set32(start + 0x28, (uint)user.Always.Length);
        o.Set64(start + 0x30, (ulong)(o.Position - start));

        int next = 0;
        foreach (var slot in user.Slots) {
            o.Append64(Name(slot.Name));
            int at = o.Reserve(4);
            o.Set16(at, (ushort)checked((short)next));
            next += slot.Actions.Values.Length;
            o.Set16(at + 2, (ushort)checked((short)(next - 1)));
            o.Append32(slot.Unknown0C);
        }
        next = 0;
        foreach (var action in actions) {
            o.Append64(Name(action.Name));
            o.Append32(checked((ushort)next) | (uint)action.Unknown0A << 16);
            next += action.Triggers.Values.Length;
            o.Append32((uint)(next - 1));
        }
        foreach (var t in actionTriggers) {
            o.Append32(t.Guid);
            o.Append32(t.Unknown04);
            o.Append64(Target(t.Target));
            o.Append64(t.PreviousAction is { } previous ? Name(previous) : t.Start);
            o.Append32(t.End);
            o.Append32(t.Flags | (uint)t.Filler.Value << 16);
            o.Append32(TriggerSet(t.Params));
            o.Append32(t.Unknown24);
        }
        next = 0;
        foreach (var p in user.Properties) {
            o.Append64(Name(p.Name));
            o.Append32(p.IsGlobal);
            o.Append32((uint)next);
            next += p.Triggers.Values.Length;
            o.Append32((uint)(next - 1));
            o.Append32(p.Unknown14);
        }
        foreach (var t in propertyTriggers) {
            o.Append32(t.Guid);
            o.Append32(t.Flags | (uint)t.Filler.Value << 16);
            o.Append64(Target(t.Target));
            o.Append64(Condition(t.Condition));
            o.Append64(TriggerSet(t.Params));
        }
        foreach (var t in user.Always) {
            o.Append32(t.Guid);
            o.Append32(t.Flags | (uint)t.Filler.Value << 16);
            o.Append64(Target(t.Target));
            o.Append64(TriggerSet(t.Params));
        }
    }
}
