using System.Buffers.Binary;

namespace TotkFormats;

/// <summary>Reads numbers of either byte order at absolute offsets.</summary>
internal readonly ref struct ByteReader(ReadOnlySpan<byte> data, bool bigEndian)
{
    public readonly ReadOnlySpan<byte> Data = data;

    public ushort U16(int offset) => bigEndian
        ? BinaryPrimitives.ReadUInt16BigEndian(Data[offset..])
        : BinaryPrimitives.ReadUInt16LittleEndian(Data[offset..]);

    public int U24(int offset) => bigEndian
        ? Data[offset] << 16 | Data[offset + 1] << 8 | Data[offset + 2]
        : Data[offset] | Data[offset + 1] << 8 | Data[offset + 2] << 16;

    public uint U32(int offset) => bigEndian
        ? BinaryPrimitives.ReadUInt32BigEndian(Data[offset..])
        : BinaryPrimitives.ReadUInt32LittleEndian(Data[offset..]);

    public int S32(int offset) => (int)U32(offset);

    public ulong U64(int offset) => bigEndian
        ? BinaryPrimitives.ReadUInt64BigEndian(Data[offset..])
        : BinaryPrimitives.ReadUInt64LittleEndian(Data[offset..]);
}
