using System.Runtime.InteropServices;
using System.Text;
using TotkFormats;

namespace MessageStudio.Formats.BinaryText;

public enum MsbtDuplicateKeyMode
{
    ThrowException,
    UseLastOccurrence
}

public sealed class MsbtOptions
{
    public MsbtDuplicateKeyMode DuplicateKeyMode { get; init; }
}

/// <summary>
/// One message. <see cref="Text"/> holds the file's own UTF-16 units, control codes included, so messages can be compared
/// and copied; it is not text to show.
/// </summary>
public sealed class MsbtEntry
{
    public string? Attribute { get; set; }
    public required string Text { get; set; }
}

/// <summary>
/// The messages of one MSBT file, by label. The file has a header and 16 byte aligned sections: LBL1 (labels with the
/// message's number, in groups by hash), ATR1 (an attribute per message) and TXT2 (the messages).
/// </summary>
public sealed class Msbt : Dictionary<string, MsbtEntry>
{
    /// <summary>"MsgStdBn"</summary>
    public const ulong MAGIC = 0x6E4264745367734D;

    private const int HeaderSize = 0x20, SectionHeaderSize = 0x10;
    private const byte Utf16 = 1;

    public static Msbt FromBinary(ArraySegment<byte> data, MsbtOptions? options = null)
    {
        ReadOnlySpan<byte> bytes = data;
        if (bytes.Length < HeaderSize || !bytes.StartsWith("MsgStdBn"u8)) {
            throw new InvalidDataException("The message file (MSBT) has an unknown signature.");
        }
        if (bytes[8] != 0xFF || bytes[0xC] != Utf16) {
            throw new NotSupportedException("Only little endian UTF-16 message files (MSBT) are supported.");
        }

        ByteReader reader = new(bytes, bigEndian: false);
        List<(string Label, int Index)> labels = [];
        string[] texts = [];
        string?[] attributes = [];
        int section = HeaderSize;
        for (int i = reader.U16(0xE); i > 0; i--) {
            int size = reader.S32(section + 4);
            ByteReader body = new(bytes.Slice(section + SectionHeaderSize, size), bigEndian: false);
            var magic = bytes.Slice(section, 4);
            if (magic.SequenceEqual("LBL1"u8)) ReadLabels(body, labels);
            else if (magic.SequenceEqual("ATR1"u8)) attributes = ReadAttributes(body);
            else if (magic.SequenceEqual("TXT2"u8)) texts = ReadStrings(body, tableAt: 4, stride: 4, count: body.S32(0));
            section += SectionHeaderSize + (size + 15 & ~15);
        }

        Msbt messages = [];
        bool replace = options?.DuplicateKeyMode == MsbtDuplicateKeyMode.UseLastOccurrence;
        foreach (var (label, index) in labels) {
            MsbtEntry entry = new() { Text = texts[index], Attribute = index < attributes.Length ? attributes[index] : null };
            if (replace) messages[label] = entry;
            else messages.Add(label, entry);
        }
        return messages;
    }

    private static void ReadLabels(ByteReader body, List<(string, int)> labels)
    {
        int groups = body.S32(0);
        for (int group = 0; group < groups; group++) {
            int at = body.S32(8 + group * 8);
            for (int left = body.S32(4 + group * 8); left > 0; left--) {
                int length = body.Data[at];
                labels.Add((Encoding.UTF8.GetString(body.Data.Slice(at + 1, length)), body.S32(at + 1 + length)));
                at += 1 + length + 4;
            }
        }
    }

    private static string?[] ReadAttributes(ByteReader body)
    {
        int count = body.S32(0), size = body.S32(4);
        return size == 4 ? ReadStrings(body, tableAt: 8, stride: 4, count) : new string?[count];
    }

    /// <summary>Strings end where the next begins; the zero unit before that is the file's, not the message's.</summary>
    private static string[] ReadStrings(ByteReader body, int tableAt, int stride, int count)
    {
        var strings = new string[count];
        for (int i = 0; i < count; i++) {
            int start = body.S32(tableAt + i * stride);
            int end = i + 1 < count ? body.S32(tableAt + (i + 1) * stride) : body.Data.Length;
            var units = MemoryMarshal.Cast<byte, char>(body.Data[start..end]);
            if (units.Length > 0 && units[^1] == 0) units = units[..^1];
            strings[i] = new string(units);
        }
        return strings;
    }

    public void WriteBinary(Stream output)
    {
        bool attributes = Values.Any(entry => entry.Attribute is not null);
        using ByteWriter bytes = new(bigEndian: false);
        bytes.Append("MsgStdBn"u8);
        bytes.Reserve(HeaderSize - 8);
        bytes.Set16(8, 0xFEFF);
        bytes.Set8(0xC, Utf16);
        bytes.Set8(0xD, 3);
        bytes.Set16(0xE, (ushort)(attributes ? 3 : 2));

        // One group holds all labels, in the order of the messages.
        int section = Begin(bytes, "LBL1"u8);
        bytes.Append32(1);
        bytes.Append32((uint)Count);
        bytes.Append32(0xC);
        uint index = 0;
        foreach (string label in Keys) {
            byte[] name = Encoding.UTF8.GetBytes(label);
            bytes.Append([checked((byte)name.Length)]);
            bytes.Append(name);
            bytes.Append32(index++);
        }
        End(bytes, section);

        if (attributes) {
            section = Begin(bytes, "ATR1"u8);
            bytes.Append32((uint)Count);
            bytes.Append32(4);
            WriteStrings(bytes, section, Values.Select(entry => entry.Attribute ?? ""));
            End(bytes, section);
        }

        section = Begin(bytes, "TXT2"u8);
        bytes.Append32((uint)Count);
        WriteStrings(bytes, section, Values.Select(entry => entry.Text));
        End(bytes, section);

        bytes.Set32(0x12, (uint)bytes.Position);
        output.Write(bytes.Written);
    }

    private static int Begin(ByteWriter bytes, ReadOnlySpan<byte> magic)
    {
        int section = bytes.Position;
        bytes.Append(magic);
        bytes.Reserve(SectionHeaderSize - 4);
        return section + SectionHeaderSize;
    }

    private static void End(ByteWriter bytes, int section)
    {
        bytes.Set32(section - 12, (uint)(bytes.Position - section));
        bytes.Align(16);
    }

    private void WriteStrings(ByteWriter bytes, int section, IEnumerable<string> strings)
    {
        int offset = bytes.Reserve(Count * 4);
        foreach (string text in strings) {
            bytes.Set32(offset, (uint)(bytes.Position - section));
            offset += 4;
            bytes.Append(MemoryMarshal.AsBytes(text.AsSpan()));
            bytes.Reserve(2);
        }
    }
}
