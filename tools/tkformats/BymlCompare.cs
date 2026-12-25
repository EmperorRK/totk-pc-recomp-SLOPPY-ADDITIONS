using BymlLibrary.Nodes.Containers;

namespace BymlLibrary;

/// <summary>Walks two nodes of the same type side by side, and hashes one.</summary>
internal static class BymlCompare
{
    public static bool Same(Byml x, Byml y, IEqualityComparer<Byml> children)
    {
        switch (x.Object, y.Object) {
            case (null, null):
                return x.Bits == y.Bits;
            case (string a, string b):
                return a == b;
            case (byte[] a, byte[] b):
                return x.Bits == y.Bits && a.AsSpan().SequenceEqual(b);
            case (BymlArray a, BymlArray b): {
                if (a.Count != b.Count) return false;
                for (int i = 0; i < a.Count; i++) {
                    if (!children.Equals(a[i], b[i])) return false;
                }
                return true;
            }
            case (BymlArrayChangelog a, BymlArrayChangelog b): {
                if (a.Count != b.Count) return false;
                for (int i = 0; i < a.Count; i++) {
                    var (p, q) = (a[i], b[i]);
                    if (p.Index != q.Index || p.Change != q.Change || !children.Equals(p.Node, q.Node)
                        || !children.Equals(p.KeyPrimary, q.KeyPrimary) || !children.Equals(p.KeySecondary, q.KeySecondary)) {
                        return false;
                    }
                }
                return true;
            }
            case (IBymlKeyed a, IBymlKeyed b):
                return a.SameEntries(b, children);
            default:
                return false;
        }
    }

    /// <summary>
    /// With <paramref name="exact"/> on, every bit counts and each container keeps its result for the writer. With it off,
    /// floating point numbers count only by type: nearly equal numbers are equal to Byml.ValueEqualityComparer and so must
    /// hash the same.
    /// </summary>
    public static ulong Hash(Byml? node, bool exact)
    {
        if (node is null) return 1;
        ulong h = Mix(0x9E3779B97F4A7C15, (ulong)node.Type);
        if (!exact && node.Type is BymlNodeType.Float or BymlNodeType.Double) return h;

        switch (node.Object) {
            case null:
                return Mix(h, node.Bits);
            case string s:
                return Mix(h, (ulong)(uint)s.GetHashCode() << 32 | (uint)s.Length);
            case byte[] data: {
                HashCode bytes = new();
                bytes.AddBytes(data);
                return Mix(Mix(h, node.Bits), (uint)bytes.ToHashCode());
            }
            case BymlArray array:
                foreach (var child in array) h = Mix(h, Hash(child, exact));
                break;
            case BymlArrayChangelog changelog:
                foreach (var (index, change, child, primary, secondary) in changelog) {
                    h = Mix(h, (ulong)(uint)index << 32 | (uint)change);
                    h = Mix(Mix(Mix(h, Hash(child, exact)), Hash(primary, exact)), Hash(secondary, exact));
                }
                break;
            case IBymlKeyed keyed:
                h = keyed.HashEntries(h, exact);
                break;
        }

        if (exact) ((IBymlNode)node.Object).WriteHash = h;
        return h;
    }

    public static ulong Mix(ulong h, ulong value)
    {
        h = (h ^ value) * 0xFF51AFD7ED558CCD;
        return h ^ h >> 32;
    }
}
