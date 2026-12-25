using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;
using BymlLibrary.Nodes.Containers;
using BymlLibrary.Nodes.Containers.HashMap;
using Revrs;
using TotkFormats;

namespace BymlLibrary;

/// <summary>The type byte of a node in the file.</summary>
public enum BymlNodeType : byte
{
    None = 0,
    HashMap32 = 0x20,
    HashMap64 = 0x21,
    String = 0xA0,
    Binary = 0xA1,
    BinaryAligned = 0xA2,
    Array = 0xC0,
    Map = 0xC1,
    StringTable = 0xC2,
    Bool = 0xD0,
    Int = 0xD1,
    Float = 0xD2,
    UInt32 = 0xD3,
    Int64 = 0xD4,
    UInt64 = 0xD5,
    Double = 0xD6,
    // The two types below exist only in mod changelogs (.tkcl), never in the game's files.
    ArrayChangelog = 0xFD,
    Changelog = 0xFE,
    Null = 0xFF
}

/// <summary>What a changelog does with an entry.</summary>
public enum BymlChangeType
{
    Add = 0,
    Edit = 1,
    Remove = 2
}

/// <summary>A node that holds other nodes.</summary>
public interface IBymlNode
{
    /// <summary>The hash of everything below, set and used while the document is written.</summary>
    internal ulong WriteHash { get; set; }
}

/// <summary>
/// One node of a BYML document. Numbers live in <see cref="_bits"/> and everything else in <see cref="_object"/>, so a
/// document of a million numbers makes no box per number. A node never changes; the containers it can hold do.
/// </summary>
public sealed class Byml
{
    private readonly object? _object;
    private readonly ulong _bits;

    public BymlNodeType Type { get; }

    private Byml(BymlNodeType type, object? value, ulong bits = 0)
    {
        Type = type;
        _object = value;
        _bits = bits;
    }

    /// <summary>A null node.</summary>
    public Byml() => Type = BymlNodeType.Null;

    public Byml(IDictionary<string, Byml> map) : this(BymlNodeType.Map, map as BymlMap ?? new BymlMap(map)) { }

    public Byml(IDictionary<uint, Byml> map) : this(BymlNodeType.HashMap32, map as BymlHashMap32 ?? new BymlHashMap32(map)) { }

    public Byml(IDictionary<ulong, Byml> map) : this(BymlNodeType.HashMap64, map as BymlHashMap64 ?? new BymlHashMap64(map)) { }

    internal static Byml Aligned(byte[] data, int alignment) => new(BymlNodeType.BinaryAligned, data, (uint)alignment);

    internal ulong Bits => _bits;
    internal object? Object => _object;

    public object? Value => Type switch {
        BymlNodeType.Bool => _bits != 0,
        BymlNodeType.Int => (int)_bits,
        BymlNodeType.UInt32 => (uint)_bits,
        BymlNodeType.Float => BitConverter.UInt32BitsToSingle((uint)_bits),
        BymlNodeType.Int64 => (long)_bits,
        BymlNodeType.UInt64 => _bits,
        BymlNodeType.Double => BitConverter.UInt64BitsToDouble(_bits),
        BymlNodeType.Changelog => (BymlChangeType)_bits,
        _ => _object
    };

    public static implicit operator Byml(string value) => new(BymlNodeType.String, value);
    public static implicit operator Byml(byte[] value) => new(BymlNodeType.Binary, value);
    public static implicit operator Byml(bool value) => new(BymlNodeType.Bool, null, value ? 1u : 0u);
    public static implicit operator Byml(int value) => new(BymlNodeType.Int, null, (uint)value);
    public static implicit operator Byml(uint value) => new(BymlNodeType.UInt32, null, value);
    public static implicit operator Byml(float value) => new(BymlNodeType.Float, null, BitConverter.SingleToUInt32Bits(value));
    public static implicit operator Byml(long value) => new(BymlNodeType.Int64, null, (ulong)value);
    public static implicit operator Byml(ulong value) => new(BymlNodeType.UInt64, null, value);
    public static implicit operator Byml(double value) => new(BymlNodeType.Double, null, BitConverter.DoubleToUInt64Bits(value));
    public static implicit operator Byml(BymlChangeType value) => new(BymlNodeType.Changelog, null, (uint)value);
    public static implicit operator Byml(BymlArray value) => new(BymlNodeType.Array, value);
    public static implicit operator Byml(BymlArrayChangelog value) => new(BymlNodeType.ArrayChangelog, value);
    public static implicit operator Byml(BymlMap value) => new(BymlNodeType.Map, value);
    public static implicit operator Byml(BymlHashMap32 value) => new(BymlNodeType.HashMap32, value);
    public static implicit operator Byml(BymlHashMap64 value) => new(BymlNodeType.HashMap64, value);

    public BymlMap GetMap() => As<BymlMap>(BymlNodeType.Map);
    public BymlArray GetArray() => As<BymlArray>(BymlNodeType.Array);
    public BymlArrayChangelog GetArrayChangelog() => As<BymlArrayChangelog>(BymlNodeType.ArrayChangelog);
    public BymlHashMap32 GetHashMap32() => As<BymlHashMap32>(BymlNodeType.HashMap32);
    public BymlHashMap64 GetHashMap64() => As<BymlHashMap64>(BymlNodeType.HashMap64);
    public string GetString() => As<string>(BymlNodeType.String);
    public byte[] GetBinary() => As<byte[]>(BymlNodeType.Binary);

    public int GetInt()
    {
        Expect(BymlNodeType.Int);
        return (int)_bits;
    }

    public uint GetUInt32()
    {
        Expect(BymlNodeType.UInt32);
        return (uint)_bits;
    }

    public T Get<T>() => Value is T value
        ? value
        : throw new InvalidDataException($"A BYML node of type {Type} does not hold a {typeof(T).Name}.");

    private T As<T>(BymlNodeType type) where T : class
    {
        Expect(type);
        return Unsafe.As<T>(_object!);
    }

    private void Expect(BymlNodeType type)
    {
        if (Type != type) throw new InvalidDataException($"Expected a BYML node of type {type}, found {Type}.");
    }

    public static Byml FromBinary(ReadOnlySpan<byte> data) => FromBinary(data, out _, out _);

    public static Byml FromBinary(ReadOnlySpan<byte> data, out Endianness endianness, out ushort version)
        => BymlReader.Read(data, out endianness, out version);

    public void WriteBinary(Stream output, Endianness endianness, ushort version = 7)
        => BymlWriter.Write(this, output, endianness == Endianness.Big, version);

    /// <summary>
    /// Compares what nodes hold. Floating point numbers less than 0.0001 apart count as equal, so a value a mod tool
    /// printed as text and read back is not taken for a change.
    /// </summary>
    public sealed class ValueEqualityComparer : IEqualityComparer<Byml>
    {
        public static readonly ValueEqualityComparer Default = new();

        private const double Tolerance = 0.0001;

        public bool Equals(Byml? x, Byml? y)
        {
            if (ReferenceEquals(x, y)) return true;
            if (x is null || y is null || x.Type != y.Type) return false;

            return x.Type switch {
                BymlNodeType.Float => Math.Abs(BitConverter.UInt32BitsToSingle((uint)x._bits)
                                               - BitConverter.UInt32BitsToSingle((uint)y._bits)) < Tolerance,
                BymlNodeType.Double => Math.Abs(BitConverter.UInt64BitsToDouble(x._bits)
                                                - BitConverter.UInt64BitsToDouble(y._bits)) < Tolerance,
                _ => BymlCompare.Same(x, y, this)
            };
        }

        public int GetHashCode([DisallowNull] Byml node) => (int)BymlCompare.Hash(node, exact: false);
    }

    /// <summary>Finds nodes the file can store once: every bit the same. Needs the hashes BymlCompare.Hash stored.</summary>
    internal sealed class ExactComparer : IEqualityComparer<Byml>
    {
        public static readonly ExactComparer Default = new();

        public bool Equals(Byml? x, Byml? y)
        {
            if (ReferenceEquals(x, y)) return true;
            if (x is null || y is null || x.Type != y.Type) return false;
            if (x._object is IBymlNode a && y._object is IBymlNode b && a.WriteHash != b.WriteHash) return false;
            return BymlCompare.Same(x, y, this);
        }

        public int GetHashCode([DisallowNull] Byml node)
            => (int)(node._object is IBymlNode container ? container.WriteHash : BymlCompare.Hash(node, exact: true));
    }
}
