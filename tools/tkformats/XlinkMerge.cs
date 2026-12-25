namespace TotkFormats;

/// <summary>
/// Combines the changes several mods make to one link table. Each mod ships the whole file, so a mod's changes are where
/// it differs from the game's file: a call, trigger, parameter or condition it adds, changes or takes out. Mods are
/// applied from the lowest to the highest; where two change the same value, the higher one's stays.
/// </summary>
public sealed class XlinkMerge
{
    private readonly Xlink _game;
    private readonly SortedDictionary<uint, XlinkUser> _users;
    private readonly HashSet<string> _names, _enumNames;

    /// <summary>Values two mods set differently, where the higher mod's was taken.</summary>
    public int Conflicts { get; private set; }
    /// <summary>Users more than one mod changed and whose changes were combined.</summary>
    public int Combined { get; private set; }

    public XlinkMerge(Xlink game)
    {
        _game = game;
        _users = new(game.Users);
        _names = new(game.Names, StringComparer.Ordinal);
        _enumNames = new(game.EnumNames, StringComparer.Ordinal);
    }

    public Xlink Result => new() {
        Version = _game.Version, Definitions = _game.Definitions, Users = _users, Names = [.. _names], EnumNames = [.. _enumNames],
    };

    /// <summary>
    /// Adds a mod on top of the ones added so far. <paramref name="sameVersion"/> false says that the mod's file was made
    /// for another version of the game: what it lacks may be new in this version, so nothing is taken out for it.
    /// </summary>
    public void Add(Xlink mod, bool sameVersion = true)
    {
        if (mod.Version != _game.Version || !mod.Definitions.AsSpan().SequenceEqual(_game.Definitions)) {
            throw new InvalidDataException("The mod's link table has other parameter definitions than the game's.");
        }
        _names.UnionWith(mod.Names);
        _enumNames.UnionWith(mod.EnumNames);
        foreach (var (hash, theirs) in mod.Users) {
            var game = _game.Users.GetValueOrDefault(hash);
            if (game is not null && game.Same(theirs)) continue;
            if (!_users.TryGetValue(hash, out var ours) || game is not null && game.Same(ours)) {
                _users[hash] = theirs;
                if (sameVersion || game is null) continue;
                ours = game;
            }
            if (ours.Same(theirs)) continue;
            if (!ReferenceEquals(ours, game)) Combined++;
            _users[hash] = User(game ?? new XlinkUser(), ours, theirs, sameVersion);
        }
    }

    private XlinkUser User(XlinkUser game, XlinkUser ours, XlinkUser theirs, bool remove)
    {
        var user = Combine(game, ours, theirs, remove);
        // One mod took a call out that the other one plays: keep both mods' calls then.
        if (remove && !user.TargetsExist()) user = Combine(game, ours, theirs, remove: false);
        return user.TargetsExist() ? user : theirs;
    }

    private XlinkUser Combine(XlinkUser game, XlinkUser ours, XlinkUser theirs, bool remove) => new() {
        Unknown00 = Pick(game.Unknown00, ours.Unknown00, theirs.Unknown00),
        Unknown06 = Pick(game.Unknown06, ours.Unknown06, theirs.Unknown06),
        LocalProperties = ours.LocalProperties.Union(theirs.LocalProperties, StringComparer.Ordinal)
            .Order(Comparer<string>.Create(XlinkWriter.CompareNames)).ToArray(),
        Params = theirs.Params.Select((p, i) => i < game.Params.Length ? Pick(game.Params[i], ours.Params[i], p) : p).ToArray(),
        Calls = Calls(game.Calls, ours.Calls, theirs.Calls, remove),
        Slots = List(game.Slots, ours.Slots, theirs.Slots, static s => s.Name, static (a, b) => a == b, remove, byName: true,
            (g, o, t) => new XlinkSlot(t.Name, Pick(g?.Unknown0C ?? o.Unknown0C, o.Unknown0C, t.Unknown0C),
                new(List(g?.Actions.Values ?? [], o.Actions.Values, t.Actions.Values, static a => a.Name, static (a, b) => a == b, remove, byName: true,
                    (ga, oa, ta) => new XlinkAction(ta.Name, Pick(ga?.Unknown0A ?? oa.Unknown0A, oa.Unknown0A, ta.Unknown0A),
                        new(Triggers(ga?.Triggers.Values ?? [], oa.Triggers.Values, ta.Triggers.Values, static x => x.Guid, remove))))))),
        Properties = List(game.Properties, ours.Properties, theirs.Properties, static p => $"{p.Name}#{p.IsGlobal}", static (a, b) => a == b,
            remove, byName: false,
            (g, o, t) => t with { Triggers = new(Triggers(g?.Triggers.Values ?? [], o.Triggers.Values, t.Triggers.Values, static x => x.Guid, remove)) }),
        Always = Triggers(game.Always, ours.Always, theirs.Always, static x => x.Guid, remove),
    };

    private T Pick<T>(T game, T ours, T theirs)
    {
        var same = EqualityComparer<T>.Default;
        if (same.Equals(theirs, game) || same.Equals(theirs, ours)) return ours;
        if (!same.Equals(ours, game)) Conflicts++;
        return theirs;
    }

    private T[] Triggers<T>(T[] game, T[] ours, T[] theirs, Func<T, uint> guid, bool remove) where T : class, IEquatable<T>
        => List(game, ours, theirs, t => guid(t).ToString("x8"), static (a, b) => a.Equals(b), remove, byName: false, (g, o, t) => {
            if (g is null || !g.Equals(o)) Conflicts++;
            return t;
        });

    private XlinkCall[] Calls(XlinkCall[] game, XlinkCall[] ours, XlinkCall[] theirs, bool remove)
        => List(game, ours, theirs, static c => c.Key, static (a, b) => a.Same(b), remove, byName: false, (g, o, t) => Call(g, o, t, remove));

    private XlinkCall Call(XlinkCall? game, XlinkCall ours, XlinkCall theirs, bool remove)
    {
        if (game is null) {
            Conflicts++;
            return theirs;
        }

        // What the call is: an asset's parameters combine one by one and a container's children call by call. A grid's
        // cells belong to its children, and a container whose kind or property changed is another choice, so those are
        // taken from one mod whole.
        var body = theirs;
        if (game.Params is { } gp && ours.Params is { } op && theirs.Params is { } tp) {
            body = new XlinkCall { Name = theirs.Name, Params = Params(gp, op, tp) };
        }
        else if (game.Container is { Grid: null, JumpTarget: null } box && box == ours.Container && box == theirs.Container) {
            body = new XlinkCall { Name = theirs.Name, Container = box, Children = Calls(game.Children, ours.Children, theirs.Children, remove) };
        }
        else if (SameBody(game, theirs) || SameBody(ours, theirs)) {
            body = ours;
        }
        else if (!SameBody(game, ours)) {
            Conflicts++;
        }
        return new XlinkCall {
            Name = theirs.Name, Guid = theirs.Guid,
            Flags = Pick(game.Flags, ours.Flags, theirs.Flags),
            EmitCount = Pick(game.EmitCount, ours.EmitCount, theirs.EmitCount),
            Unknown1C = Pick(game.Unknown1C, ours.Unknown1C, theirs.Unknown1C),
            Condition = Pick(game.Condition, ours.Condition, theirs.Condition),
            Params = body.Params, Container = body.Container, Children = body.Children,
            UnusedCondition = ours.UnusedCondition, LeftoverParent = ours.LeftoverParent,
        };
    }

    private static bool SameBody(XlinkCall a, XlinkCall b) => a.Params == b.Params && a.Container == b.Container
        && XlinkUser.Same(a.Children, b.Children, static (x, y) => x.Same(y));

    private XlinkParams Params(XlinkParams game, XlinkParams ours, XlinkParams theirs)
    {
        var g = game.Entries.Values.ToDictionary(e => e.Bit, e => (XlinkValue?)e.Value);
        var o = ours.Entries.Values.ToDictionary(e => e.Bit, e => (XlinkValue?)e.Value);
        var t = theirs.Entries.Values.ToDictionary(e => e.Bit, e => (XlinkValue?)e.Value);
        var merged = new List<(int, XlinkValue)>();
        for (int bit = 0; bit < 64; bit++) {
            if (Pick(g.GetValueOrDefault(bit), o.GetValueOrDefault(bit), t.GetValueOrDefault(bit)) is { } value) merged.Add((bit, value));
        }
        return new XlinkParams(new(merged.ToArray()));
    }

    /// <summary>
    /// Combines two changed copies of a list whose items are known by a key. An item only theirs has goes behind the item
    /// it follows in theirs; a list both keep in name order (<paramref name="byName"/>) stays in name order.
    /// </summary>
    private static T[] List<T>(T[] game, T[] ours, T[] theirs, Func<T, string> key, Func<T, T, bool> same, bool remove, bool byName,
        Func<T?, T, T, T> merge) where T : class
    {
        if (remove && XlinkUser.Same(game, ours, same)) return theirs;
        if (XlinkUser.Same(game, theirs, same) || XlinkUser.Same(ours, theirs, same)) return ours;

        string[] ourKeys = XlinkUser.Keys(ours, key), theirKeys = XlinkUser.Keys(theirs, key), gameKeys = XlinkUser.Keys(game, key);
        var inGame = gameKeys.Zip(game).ToDictionary(e => e.First, e => e.Second, StringComparer.Ordinal);
        var inTheirs = theirKeys.Zip(theirs).ToDictionary(e => e.First, e => e.Second, StringComparer.Ordinal);

        var keys = new List<string>();
        var items = new Dictionary<string, T>(StringComparer.Ordinal);
        for (int i = 0; i < ours.Length; i++) {
            string k = ourKeys[i];
            var g = inGame.GetValueOrDefault(k);
            if (!inTheirs.TryGetValue(k, out var t)) {
                if (remove && g is not null && same(g, ours[i])) continue;   // theirs took it out, nobody changed it
                items[k] = ours[i];
            }
            else if (same(ours[i], t) || g is not null && same(g, t)) items[k] = ours[i];
            else if (g is not null && same(g, ours[i])) items[k] = remove ? t : merge(g, ours[i], t);
            else items[k] = merge(g, ours[i], t);
            keys.Add(k);
        }
        int after = -1;
        for (int i = 0; i < theirs.Length; i++) {
            string k = theirKeys[i];
            if (!items.ContainsKey(k)) {
                // ours took it out: it stays out unless theirs changed it
                if (remove && inGame.TryGetValue(k, out var g) && same(g, theirs[i])) continue;
                items[k] = theirs[i];
                keys.Insert(++after, k);
            }
            else {
                after = keys.IndexOf(k);
            }
        }
        if (byName && Sorted(ourKeys) && Sorted(theirKeys)) keys.Sort(XlinkWriter.CompareNames);
        return keys.Select(k => items[k]).ToArray();
    }

    private static bool Sorted(string[] names) => names.Zip(names.Skip(1)).All(p => XlinkWriter.CompareNames(p.First, p.Second) <= 0);
}
