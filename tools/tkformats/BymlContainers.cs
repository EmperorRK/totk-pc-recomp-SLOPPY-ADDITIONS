using BymlLibrary.Nodes.Containers;

namespace BymlLibrary.Nodes.Containers
{
    /// <summary>What comparing and hashing need from the containers with keys.</summary>
    internal interface IBymlKeyed
    {
        bool SameEntries(IBymlKeyed other, IEqualityComparer<Byml> values);
        ulong HashEntries(ulong h, bool exact);
    }

    /// <summary>
    /// Entries in key order, the order the file stores and searches. The keys and values are two sorted arrays: reading
    /// appends to them, which costs nothing extra, and a document of many small maps stays small.
    /// </summary>
    public abstract class BymlKeyedNode<TKey> : SortedList<TKey, Byml>, IBymlNode, IBymlKeyed where TKey : notnull
    {
        ulong IBymlNode.WriteHash { get; set; }

        private protected BymlKeyedNode(IComparer<TKey> comparer) : base(comparer) { }
        private protected BymlKeyedNode(int capacity, IComparer<TKey> comparer) : base(capacity, comparer) { }
        private protected BymlKeyedNode(IDictionary<TKey, Byml> entries, IComparer<TKey> comparer) : base(entries, comparer) { }

        private protected abstract ulong HashKey(TKey key);

        bool IBymlKeyed.SameEntries(IBymlKeyed other, IEqualityComparer<Byml> values)
        {
            if (other is not BymlKeyedNode<TKey> node || node.Count != Count) return false;
            for (int i = 0; i < Count; i++) {
                if (!GetKeyAtIndex(i).Equals(node.GetKeyAtIndex(i))) return false;
                if (!values.Equals(GetValueAtIndex(i), node.GetValueAtIndex(i))) return false;
            }
            return true;
        }

        ulong IBymlKeyed.HashEntries(ulong h, bool exact)
        {
            for (int i = 0; i < Count; i++) {
                h = BymlCompare.Mix(h, HashKey(GetKeyAtIndex(i)));
                h = BymlCompare.Mix(h, BymlCompare.Hash(GetValueAtIndex(i), exact));
            }
            return h;
        }
    }

    public sealed class BymlMap : BymlKeyedNode<string>
    {
        public BymlMap() : base(StringComparer.Ordinal) { }
        internal BymlMap(int capacity) : base(capacity, StringComparer.Ordinal) { }
        public BymlMap(IDictionary<string, Byml> entries) : base(entries, StringComparer.Ordinal) { }
        private protected override ulong HashKey(string key) => (uint)key.GetHashCode();
    }

    /// <summary>A list; equal to another only if it is the same list, as the merge uses lists as dictionary keys.</summary>
    public sealed class BymlArray : List<Byml>, IBymlNode
    {
        ulong IBymlNode.WriteHash { get; set; }

        public BymlArray() { }
        public BymlArray(int capacity) : base(capacity) { }
        public BymlArray(IEnumerable<Byml> nodes) : base(nodes) { }
    }

    /// <summary>
    /// The changes a mod makes to a list: at which index, what, the new node, and for lists whose entries have a name or a
    /// hash, those keys, so that the entry is found again in a list another mod changed.
    /// </summary>
    public sealed class BymlArrayChangelog : List<(int Index, BymlChangeType Change, Byml Node, Byml? KeyPrimary, Byml? KeySecondary)>, IBymlNode
    {
        ulong IBymlNode.WriteHash { get; set; }

        public BymlArrayChangelog() { }
        internal BymlArrayChangelog(int capacity) : base(capacity) { }

        public void Add((int index, BymlChangeType change, Byml node) entry) => Add((entry.index, entry.change, entry.node, null, null));

        public new void Add((int index, BymlChangeType change, Byml node, Byml? keyPrimary, Byml? keySecondary) entry) => base.Add(entry);
    }
}

namespace BymlLibrary.Nodes.Containers.HashMap
{
    public sealed class BymlHashMap32 : BymlKeyedNode<uint>
    {
        public BymlHashMap32() : base(Comparer<uint>.Default) { }
        internal BymlHashMap32(int capacity) : base(capacity, Comparer<uint>.Default) { }
        public BymlHashMap32(IDictionary<uint, Byml> entries) : base(entries, Comparer<uint>.Default) { }
        private protected override ulong HashKey(uint key) => key;
    }

    public sealed class BymlHashMap64 : BymlKeyedNode<ulong>
    {
        public BymlHashMap64() : base(Comparer<ulong>.Default) { }
        internal BymlHashMap64(int capacity) : base(capacity, Comparer<ulong>.Default) { }
        public BymlHashMap64(IDictionary<ulong, Byml> entries) : base(entries, Comparer<ulong>.Default) { }
        private protected override ulong HashKey(ulong key) => key;
    }
}
