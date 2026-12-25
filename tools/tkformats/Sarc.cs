using System.Diagnostics.CodeAnalysis;
using System.Text;
using Revrs;
using TotkFormats;

namespace SarcLibrary;

/// <summary>Where one file lies in an archive, counted from the archive's first byte.</summary>
public readonly record struct SarcEntry(string Name, int DataStartOffset, int DataEndOffset);

/// <summary>
/// The archive's header and file list. A SARC has a header, the "SFAT" list of files sorted by the hash of their names
/// (hash, name offset, first and last byte), the "SFNT" names, and the files' data.
/// </summary>
internal readonly ref struct SarcTable
{
    private const int HeaderSize = 0x14, ListHeaderSize = 0xC, EntrySize = 0x10;

    public readonly ByteReader Reader;
    public readonly bool BigEndian;
    public readonly int Count;
    public readonly int DataOffset;
    private readonly uint _multiplier;

    public SarcTable(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderSize + ListHeaderSize || !data.StartsWith("SARC"u8) || !data[HeaderSize..].StartsWith("SFAT"u8)) {
            throw new InvalidDataException("The archive (SARC) has an unknown signature.");
        }
        BigEndian = data[6] == 0xFE;
        Reader = new ByteReader(data, BigEndian);
        DataOffset = Reader.S32(0xC);
        Count = Reader.U16(HeaderSize + 6);
        _multiplier = Reader.U32(HeaderSize + 8);
    }

    public SarcEntry this[int index] {
        get {
            int entry = HeaderSize + ListHeaderSize + index * EntrySize;
            uint name = Reader.U32(entry + 4);
            return new SarcEntry(name == 0 ? $"0x{Reader.U32(entry):X8}" : ReadName(name),
                DataOffset + Reader.S32(entry + 8), DataOffset + Reader.S32(entry + 12));
        }
    }

    /// <summary>Names lie on four byte boundaries, so the offset is stored in units of four; the top byte counts hash collisions.</summary>
    private string ReadName(uint attributes)
    {
        int names = HeaderSize + ListHeaderSize + Count * EntrySize + 8;
        var name = Reader.Data[(names + (int)(attributes & 0xFFFFFF) * 4)..];
        return Encoding.UTF8.GetString(name[..name.IndexOf((byte)0)]);
    }

    public bool TryGet(string name, out SarcEntry entry)
    {
        uint hash = HashName(Encoding.UTF8.GetBytes(name), _multiplier);
        int low = 0, high = Count;
        while (low < high) {
            int middle = (low + high) / 2;
            if (Reader.U32(HeaderSize + ListHeaderSize + middle * EntrySize) < hash) low = middle + 1;
            else high = middle;
        }
        for (; low < Count && Reader.U32(HeaderSize + ListHeaderSize + low * EntrySize) == hash; low++) {
            entry = this[low];
            if (entry.Name == name) return true;
        }
        entry = default;
        return false;
    }

    public static uint HashName(ReadOnlySpan<byte> name, uint multiplier)
    {
        uint hash = 0;
        foreach (byte c in name) hash = hash * multiplier + (uint)(sbyte)c;
        return hash;
    }
}

/// <summary>An archive that is only read; its files are parts of the buffer it came from.</summary>
public readonly ref struct ImmutableSarc
{
    private readonly Span<byte> _data;
    private readonly SarcTable _table;

    public ImmutableSarc(ref RevrsReader reader)
    {
        _data = reader.Data;
        _table = new SarcTable(_data);
    }

    public bool TryGet(string name, out SarcEntry entry) => _table.TryGet(name, out entry);

    public Enumerator GetEnumerator() => new(this);

    public ref struct Enumerator(ImmutableSarc sarc)
    {
        private readonly ImmutableSarc _sarc = sarc;
        private int _index = -1;

        public bool MoveNext() => ++_index < _sarc._table.Count;

        public File Current {
            get {
                var entry = _sarc._table[_index];
                return new File(entry.Name, _sarc._data[entry.DataStartOffset..entry.DataEndOffset]);
            }
        }
    }

    public readonly ref struct File(string name, Span<byte> data)
    {
        private readonly Span<byte> _data = data;

        public void Deconstruct(out string fileName, out Span<byte> fileData)
        {
            fileName = name;
            fileData = _data;
        }
    }
}

/// <summary>An archive to change: file names with their data. Files that were read stay parts of the source buffer.</summary>
public sealed class Sarc : Dictionary<string, ArraySegment<byte>>
{
    private const uint HashMultiplier = 0x65;

    public Endianness Endianness { get; set; } = Endianness.Little;

    public static Sarc FromBinary(ArraySegment<byte> data)
    {
        SarcTable table = new(data);
        Sarc sarc = new() { Endianness = table.BigEndian ? Endianness.Big : Endianness.Little };
        sarc.EnsureCapacity(table.Count);
        for (int i = 0; i < table.Count; i++) {
            var entry = table[i];
            sarc[entry.Name] = data[entry.DataStartOffset..entry.DataEndOffset];
        }
        return sarc;
    }

    /// <summary>A stream whose content becomes the file <paramref name="name"/> when it is closed.</summary>
    public Stream OpenWrite(string name) => new EntryStream(this, name);

    public void Write(Stream output) => Write(output, Endianness);

    public void Write(Stream output, Endianness endianness)
    {
        bool big = endianness == Endianness.Big;
        var files = new (uint Hash, byte[] Name, ArraySegment<byte> Data, int Alignment)[Count];
        int count = 0;
        foreach (var (name, data) in this) {
            byte[] bytes = Encoding.UTF8.GetBytes(name);
            files[count++] = (SarcTable.HashName(bytes, HashMultiplier), bytes, data, SarcAlignment.Of(name, data));
        }
        Array.Sort(files, (a, b) => a.Hash != b.Hash ? a.Hash.CompareTo(b.Hash) : a.Name.AsSpan().SequenceCompareTo(b.Name));

        using ByteWriter head = new(big);
        head.Append("SARC"u8);
        head.Reserve(0x10);
        head.Set16(4, 0x14);
        head.Set16(6, 0xFEFF);
        head.Set16(0x10, 0x100);
        int list = head.Position;
        head.Append("SFAT"u8);
        head.Reserve(8 + files.Length * 0x10);
        head.Set16(list + 4, 0xC);
        head.Set16(list + 6, checked((ushort)files.Length));
        head.Set32(list + 8, HashMultiplier);
        int names = head.Position;
        head.Append("SFNT"u8);
        head.Reserve(4);
        head.Set16(names + 4, 8);
        names += 8;

        int position = 0, largest = 4;
        uint previous = 0, collision = 0;
        for (int i = 0; i < files.Length; i++) {
            var (hash, name, data, alignment) = files[i];
            int entry = list + 0xC + i * 0x10;
            collision = i > 0 && hash == previous ? collision + 1 : 1;
            previous = hash;
            largest = Math.Max(largest, alignment);
            position = AlignUp(position, alignment);
            head.Set32(entry, hash);
            head.Set32(entry + 4, collision << 24 | (uint)((head.Position - names) / 4));
            head.Set32(entry + 8, (uint)position);
            position = checked(position + data.Count);
            head.Set32(entry + 12, (uint)position);
            head.Append(name);
            head.Reserve(1);
            head.Align(4);
        }

        head.Align(largest);
        head.Set32(0xC, (uint)head.Position);
        head.Set32(8, checked((uint)(head.Position + position)));
        output.Write(head.Written);

        position = 0;
        ReadOnlySpan<byte> zeros = stackalloc byte[256];
        foreach (var (_, _, data, alignment) in files) {
            for (int gap = AlignUp(position, alignment) - position; gap > 0;) {
                int part = Math.Min(gap, zeros.Length);
                output.Write(zeros[..part]);
                position += part;
                gap -= part;
            }
            output.Write(data);
            position += data.Count;
        }
    }

    private static int AlignUp(int value, int alignment) => checked(value + alignment - 1) / alignment * alignment;

    private sealed class EntryStream(Sarc sarc, string name) : MemoryStream
    {
        private bool _stored;

        protected override void Dispose(bool disposing)
        {
            if (disposing && !_stored) {
                _stored = true;
                sarc[name] = new ArraySegment<byte>(GetBuffer(), 0, (int)Length);
            }
            base.Dispose(disposing);
        }
    }
}

/// <summary>Finds one file in an archive read from a stream.</summary>
public static class SarcTools
{
    /// <summary>Moves <paramref name="archive"/> to the first byte of the file <paramref name="name"/>.</summary>
    public static void JumpToEntry(Stream archive, string name, out int size)
    {
        archive.Seek(0, SeekOrigin.Begin);
        Span<byte> start = stackalloc byte[0x10];
        archive.ReadExactly(start);
        byte[] head = new byte[new ByteReader(start, start[6] == 0xFE).S32(0xC)];
        archive.Seek(0, SeekOrigin.Begin);
        archive.ReadExactly(head);
        if (!new SarcTable(head).TryGet(name, out var entry)) throw new FileNotFoundException($"The archive has no file '{name}'.");
        archive.Seek(entry.DataStartOffset, SeekOrigin.Begin);
        size = entry.DataEndOffset - entry.DataStartOffset;
    }
}
