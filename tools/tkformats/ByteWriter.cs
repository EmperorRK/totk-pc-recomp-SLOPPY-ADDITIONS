using System.Buffers;
using System.Buffers.Binary;

namespace TotkFormats;

/// <summary>A growing output buffer with random access, for file formats whose headers are filled in last.</summary>
internal sealed class ByteWriter(bool bigEndian, int capacity = 4096) : IDisposable
{
    private byte[] _buffer = ArrayPool<byte>.Shared.Rent(capacity);

    public int Position { get; private set; }

    public ReadOnlySpan<byte> Written => _buffer.AsSpan(0, Position);

    /// <summary>Appends <paramref name="size"/> zero bytes and returns where they start.</summary>
    public int Reserve(int size)
    {
        int start = Position;
        int end = checked(start + size);
        if (end > _buffer.Length) {
            byte[] larger = ArrayPool<byte>.Shared.Rent((int)Math.Min(Array.MaxLength, Math.Max(end, _buffer.Length * 2L)));
            Written.CopyTo(larger);
            ArrayPool<byte>.Shared.Return(_buffer);
            _buffer = larger;
        }

        _buffer.AsSpan(start, size).Clear();
        Position = end;
        return start;
    }

    public void Align(int alignment)
    {
        int over = Position % alignment;
        if (over != 0) Reserve(alignment - over);
    }

    public void Append(ReadOnlySpan<byte> data)
    {
        int start = Reserve(data.Length);
        data.CopyTo(_buffer.AsSpan(start));
    }

    public void Append32(uint value) => Set32(Reserve(4), value);

    public void Append64(ulong value) => Set64(Reserve(8), value);

    public void Set8(int offset, byte value) => _buffer[offset] = value;

    public void Set16(int offset, ushort value)
    {
        if (bigEndian) BinaryPrimitives.WriteUInt16BigEndian(_buffer.AsSpan(offset), value);
        else BinaryPrimitives.WriteUInt16LittleEndian(_buffer.AsSpan(offset), value);
    }

    /// <summary>The three byte count that follows a BYML container's type byte.</summary>
    public void Set24(int offset, int value)
    {
        if ((uint)value > 0xFFFFFF) throw new InvalidDataException($"{value} does not fit in 24 bits.");
        _buffer[offset + (bigEndian ? 2 : 0)] = (byte)value;
        _buffer[offset + 1] = (byte)(value >> 8);
        _buffer[offset + (bigEndian ? 0 : 2)] = (byte)(value >> 16);
    }

    public void Set32(int offset, uint value)
    {
        if (bigEndian) BinaryPrimitives.WriteUInt32BigEndian(_buffer.AsSpan(offset), value);
        else BinaryPrimitives.WriteUInt32LittleEndian(_buffer.AsSpan(offset), value);
    }

    public void Set64(int offset, ulong value)
    {
        if (bigEndian) BinaryPrimitives.WriteUInt64BigEndian(_buffer.AsSpan(offset), value);
        else BinaryPrimitives.WriteUInt64LittleEndian(_buffer.AsSpan(offset), value);
    }

    public void Dispose()
    {
        byte[] buffer = _buffer;
        _buffer = [];
        Position = 0;
        if (buffer.Length > 0) ArrayPool<byte>.Shared.Return(buffer);
    }
}
