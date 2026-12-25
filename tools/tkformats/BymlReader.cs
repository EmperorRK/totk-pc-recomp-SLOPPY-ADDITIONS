using System.Text;
using BymlLibrary.Nodes.Containers;
using BymlLibrary.Nodes.Containers.HashMap;
using Revrs;
using TotkFormats;

namespace BymlLibrary;

/// <summary>
/// Reads a BYML document. The header names a table of map keys, a table of strings and the root container. Each container
/// starts with its type byte and a 24 bit count; an entry holds a number, a string's index, or the offset of what does
/// not fit in four bytes. Nodes the file stores once but refers to twice become separate nodes, as the merge changes them
/// in place.
/// </summary>
internal readonly ref struct BymlReader
{
    private readonly ByteReader _data;
    private readonly string[] _keys;
    private readonly string[] _strings;

    private BymlReader(ByteReader data)
    {
        _data = data;
        _keys = ReadStringTable(data, data.S32(4));
        _strings = ReadStringTable(data, data.S32(8));
    }

    public static Byml Read(ReadOnlySpan<byte> data, out Endianness endianness, out ushort version)
    {
        if (data.Length < 16) throw new InvalidDataException("The BYML file is too short.");
        bool big = (data[0], data[1]) switch {
            ((byte)'Y', (byte)'B') => false,
            ((byte)'B', (byte)'Y') => true,
            _ => throw new InvalidDataException("The BYML file has an unknown signature.")
        };
        endianness = big ? Endianness.Big : Endianness.Little;
        ByteReader reader = new(data, big);
        version = reader.U16(2);
        int root = reader.S32(12);
        return root == 0 ? new Byml() : new BymlReader(reader).ReadContainer(root);
    }

    private static string[] ReadStringTable(ByteReader data, int table)
    {
        if (table == 0) return [];
        if (data.Data[table] != (byte)BymlNodeType.StringTable) throw new InvalidDataException("The BYML string table is damaged.");
        var strings = new string[data.U24(table + 1)];
        for (int i = 0; i < strings.Length; i++) {
            int start = table + data.S32(table + 4 + i * 4);
            int end = table + data.S32(table + 8 + i * 4) - 1;
            strings[i] = Encoding.UTF8.GetString(data.Data[start..end]);
        }
        return strings;
    }

    private Byml ReadContainer(int offset)
    {
        var type = (BymlNodeType)_data.Data[offset];
        int count = _data.U24(offset + 1);
        int entries = offset + 4;
        switch (type) {
            case BymlNodeType.Array: {
                BymlArray array = new(count);
                int values = entries + (count + 3 & ~3);
                for (int i = 0; i < count; i++) array.Add(ReadValue(_data.Data[entries + i], values + i * 4));
                return array;
            }
            case BymlNodeType.Map: {
                BymlMap map = new(count);
                for (int i = 0; i < count; i++) {
                    int entry = entries + i * 8;
                    map[_keys[_data.U24(entry)]] = ReadValue(_data.Data[entry + 3], entry + 4);
                }
                return map;
            }
            case BymlNodeType.HashMap32: {
                BymlHashMap32 map = new(count);
                int types = entries + count * 8;
                for (int i = 0; i < count; i++) {
                    map[_data.U32(entries + i * 8)] = ReadValue(_data.Data[types + i], entries + i * 8 + 4);
                }
                return map;
            }
            case BymlNodeType.HashMap64: {
                BymlHashMap64 map = new(count);
                int types = entries + count * 12;
                for (int i = 0; i < count; i++) {
                    map[_data.U64(entries + i * 12)] = ReadValue(_data.Data[types + i], entries + i * 12 + 8);
                }
                return map;
            }
            case BymlNodeType.ArrayChangelog: {
                // Per entry the index, the change, and the values of the node and its two keys; after all of them the
                // three types per entry, padded to four bytes. Type 0 is a key that is not there.
                BymlArrayChangelog changelog = new(count);
                int types = entries + count * 20;
                for (int i = 0; i < count; i++) {
                    int entry = entries + i * 20;
                    int type3 = types + i * 4;
                    changelog.Add((_data.S32(entry), (BymlChangeType)_data.U32(entry + 4),
                        ReadValue(_data.Data[type3], entry + 8),
                        _data.Data[type3 + 1] == 0 ? null : ReadValue(_data.Data[type3 + 1], entry + 12),
                        _data.Data[type3 + 2] == 0 ? null : ReadValue(_data.Data[type3 + 2], entry + 16)));
                }
                return changelog;
            }
            default:
                throw new NotSupportedException($"BYML containers of type 0x{(byte)type:x2} are not supported.");
        }
    }

    private Byml ReadValue(byte type, int at)
    {
        switch ((BymlNodeType)type) {
            case BymlNodeType.String:
                return _strings[_data.S32(at)];
            case BymlNodeType.Bool:
                return _data.U32(at) != 0;
            case BymlNodeType.Int:
                return _data.S32(at);
            case BymlNodeType.UInt32:
                return _data.U32(at);
            case BymlNodeType.Float:
                return BitConverter.UInt32BitsToSingle(_data.U32(at));
            case BymlNodeType.Int64:
                return (long)_data.U64(_data.S32(at));
            case BymlNodeType.UInt64:
                return _data.U64(_data.S32(at));
            case BymlNodeType.Double:
                return BitConverter.UInt64BitsToDouble(_data.U64(_data.S32(at)));
            case BymlNodeType.Null:
                return new Byml();
            case BymlNodeType.Changelog:
                return (BymlChangeType)_data.U32(at);
            case BymlNodeType.Binary: {
                int blob = _data.S32(at);
                return _data.Data.Slice(blob + 4, _data.S32(blob)).ToArray();
            }
            case BymlNodeType.BinaryAligned: {
                int blob = _data.S32(at);
                return Byml.Aligned(_data.Data.Slice(blob + 8, _data.S32(blob)).ToArray(), _data.S32(blob + 4));
            }
            default:
                return ReadContainer(_data.S32(at));
        }
    }
}
