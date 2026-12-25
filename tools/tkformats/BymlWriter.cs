using System.Text;
using BymlLibrary.Nodes.Containers;
using BymlLibrary.Nodes.Containers.HashMap;
using TotkFormats;

namespace BymlLibrary;

/// <summary>
/// Writes a BYML document (see BymlReader for its layout): the header, the two string tables, then the root with
/// everything that does not fit in an entry after the container that refers to it. What is the same is stored once.
/// </summary>
internal sealed class BymlWriter
{
    private readonly ByteWriter _out;
    private readonly Dictionary<string, int> _keys;
    private readonly Dictionary<string, int> _strings;
    private readonly Dictionary<Byml, int> _written = new(Byml.ExactComparer.Default);

    private BymlWriter(ByteWriter output, HashSet<string> keys, HashSet<string> strings)
    {
        _out = output;
        _out.Reserve(16);
        _keys = WriteStringTable(keys, headerField: 4);
        _strings = WriteStringTable(strings, headerField: 8);
    }

    public static void Write(Byml root, Stream output, bool bigEndian, ushort version)
    {
        HashSet<string> keys = [], strings = [];
        Collect(root, keys, strings);
        BymlCompare.Hash(root, exact: true);

        using ByteWriter bytes = new(bigEndian);
        BymlWriter writer = new(bytes, keys, strings);
        bytes.Set8(0, (byte)(bigEndian ? 'B' : 'Y'));
        bytes.Set8(1, (byte)(bigEndian ? 'Y' : 'B'));
        bytes.Set16(2, version);
        if (root.Type != BymlNodeType.Null) {
            bytes.Set32(12, (uint)bytes.Position);
            writer.WriteOutside(root);
        }
        output.Write(bytes.Written);
    }

    private static void Collect(Byml? node, HashSet<string> keys, HashSet<string> strings)
    {
        switch (node?.Object) {
            case string s:
                strings.Add(s);
                break;
            case BymlArray array:
                foreach (var child in array) Collect(child, keys, strings);
                break;
            case BymlMap map:
                foreach (var (key, child) in map) {
                    keys.Add(key);
                    Collect(child, keys, strings);
                }
                break;
            case BymlHashMap32 map:
                foreach (var child in map.Values) Collect(child, keys, strings);
                break;
            case BymlHashMap64 map:
                foreach (var child in map.Values) Collect(child, keys, strings);
                break;
            case BymlArrayChangelog changelog:
                foreach (var (_, _, child, primary, secondary) in changelog) {
                    Collect(child, keys, strings);
                    Collect(primary, keys, strings);
                    Collect(secondary, keys, strings);
                }
                break;
        }
    }

    private Dictionary<string, int> WriteStringTable(HashSet<string> strings, int headerField)
    {
        Dictionary<string, int> indices = new(strings.Count);
        if (strings.Count == 0) return indices;

        string[] sorted = [.. strings];
        Array.Sort(sorted, StringComparer.Ordinal);
        int table = _out.Reserve(4 + (sorted.Length + 1) * 4);
        _out.Set32(headerField, (uint)table);
        _out.Set8(table, (byte)BymlNodeType.StringTable);
        _out.Set24(table + 1, sorted.Length);
        for (int i = 0; i < sorted.Length; i++) {
            indices[sorted[i]] = i;
            _out.Set32(table + 4 + i * 4, (uint)(_out.Position - table));
            _out.Append(Encoding.UTF8.GetBytes(sorted[i]));
            _out.Reserve(1);
        }
        _out.Set32(table + 4 + sorted.Length * 4, (uint)(_out.Position - table));
        _out.Align(4);
        return indices;
    }

    /// <summary>Writes what an entry can only refer to by its offset.</summary>
    private void WriteOutside(Byml node)
    {
        switch (node.Object) {
            case null:
                _out.Append64(node.Bits);
                break;
            case byte[] data:
                _out.Append32((uint)data.Length);
                if (node.Type == BymlNodeType.BinaryAligned) {
                    _out.Append32((uint)node.Bits);
                }
                _out.Append(data);
                break;
            case BymlArray array: {
                Begin(node.Type, array.Count);
                int types = _out.Reserve(array.Count + 3 & ~3);
                int values = _out.Reserve(array.Count * 4);
                for (int i = 0; i < array.Count; i++) WriteValue(array[i], types + i, values + i * 4);
                break;
            }
            case BymlMap map: {
                Begin(node.Type, map.Count);
                int entry = _out.Reserve(map.Count * 8);
                foreach (var (key, child) in map) {
                    _out.Set24(entry, _keys[key]);
                    WriteValue(child, entry + 3, entry + 4);
                    entry += 8;
                }
                break;
            }
            case BymlHashMap32 map: {
                Begin(node.Type, map.Count);
                int entry = _out.Reserve(map.Count * 8);
                int type = _out.Reserve(map.Count);
                foreach (var (hash, child) in map) {
                    _out.Set32(entry, hash);
                    WriteValue(child, type++, entry + 4);
                    entry += 8;
                }
                break;
            }
            case BymlHashMap64 map: {
                Begin(node.Type, map.Count);
                int entry = _out.Reserve(map.Count * 12);
                int type = _out.Reserve(map.Count);
                foreach (var (hash, child) in map) {
                    _out.Set64(entry, hash);
                    WriteValue(child, type++, entry + 8);
                    entry += 12;
                }
                break;
            }
            case BymlArrayChangelog changelog: {
                Begin(node.Type, changelog.Count);
                int entry = _out.Reserve(changelog.Count * 20);
                int types = _out.Reserve(changelog.Count * 4);
                foreach (var (index, change, child, primary, secondary) in changelog) {
                    _out.Set32(entry, (uint)index);
                    _out.Set32(entry + 4, (uint)change);
                    WriteValue(child, types, entry + 8);
                    if (primary is not null) WriteValue(primary, types + 1, entry + 12);
                    if (secondary is not null) WriteValue(secondary, types + 2, entry + 16);
                    entry += 20;
                    types += 4;
                }
                break;
            }
            default:
                throw new NotSupportedException($"A BYML file cannot have a root of type {node.Type}.");
        }
    }

    /// <summary>Pads so that the data after an aligned block's size and alignment starts on its boundary.</summary>
    private void AlignData(int alignment)
    {
        if (alignment > 4) _out.Reserve((alignment - (_out.Position + 8) % alignment) % alignment);
    }

    private void Begin(BymlNodeType type, int count)
    {
        int start = _out.Reserve(4);
        _out.Set8(start, (byte)type);
        _out.Set24(start + 1, count);
    }

    private void WriteValue(Byml node, int typeAt, int valueAt)
    {
        _out.Set8(typeAt, (byte)node.Type);
        switch (node.Type) {
            case BymlNodeType.String:
                _out.Set32(valueAt, (uint)_strings[node.GetString()]);
                break;
            case BymlNodeType.Null:
                break;
            case BymlNodeType.Bool or BymlNodeType.Int or BymlNodeType.UInt32 or BymlNodeType.Float or BymlNodeType.Changelog:
                _out.Set32(valueAt, (uint)node.Bits);
                break;
            default:
                if (!_written.TryGetValue(node, out int offset)) {
                    _out.Align(4);
                    if (node.Type == BymlNodeType.BinaryAligned) AlignData((int)node.Bits);
                    _written[node] = offset = _out.Position;
                    WriteOutside(node);
                }
                _out.Set32(valueAt, (uint)offset);
                break;
        }
    }
}
