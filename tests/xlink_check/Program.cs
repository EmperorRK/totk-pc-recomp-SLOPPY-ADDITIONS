// Checks the sound-link and effect-link code (tools/tkformats/Xlink.cs, XlinkMerge.cs) on decompressed tables of the
// game and of mods. The files come from your own game (SLink2/slink2.Product.*.bslnk.zs, ELink2/elink2.Product.*.belnk.zs,
// zstd removed); keep them under build/.
//
//   dotnet run --project tests/xlink_check -- <game file> [<mod file>...] [--out <merged file>]
//
// - every file is read, written and read again: the entries, the counts of calls and triggers and the parameter sets
//   must be the same;
// - two made-up mods edit the same entry of the game's file in different and in the same places, and the merge must
//   keep both edits, let the higher mod win where they clash, honour removals and keep a call that is still played;
// - with mod files, they are merged in the order given (lowest first) and every entry a mod changed alone must come out
//   as that mod has it; an entry two mods changed must hold every call either of them added.
using System.Buffers.Binary;
using TotkFormats;

string? output = null;
var files = new List<string>();
for (int i = 0; i < args.Length; i++) {
    if (args[i] == "--out" && i + 1 < args.Length) output = args[++i];
    else files.Add(args[i]);
}
if (files.Count == 0) {
    Console.Error.WriteLine("usage: xlink_check <game file> [<mod file>...] [--out <merged file>]");
    return 2;
}

int failures = 0;
void Check(bool ok, string what)
{
    if (ok) return;
    failures++;
    Console.WriteLine($"FAIL: {what}");
}

// Totals read straight from the file, without Xlink's reader.
static (long Calls, long Assets, long Actions, long ActionTriggers, long Properties, long PropertyTriggers, long Always) Totals(byte[] d)
{
    int U(int at) => BinaryPrimitives.ReadInt32LittleEndian(d.AsSpan(at));
    int n = U(0x48), table = 0x60 + 4 * n + 7 & ~7;
    long[] t = new long[7];
    for (int i = 0; i < n; i++) {
        int u = U(table + 8 * i);
        int[] fields = [8, 0xC, 0x18, 0x1C, 0x20, 0x24, 0x28];
        for (int k = 0; k < 7; k++) t[k] += U(u + fields[k]);
    }
    return (t[0], t[1], t[2], t[3], t[4], t[5], t[6]);
}

static long Triggers((long, long, long Actions, long ActionTriggers, long, long PropertyTriggers, long Always) t) => t.ActionTriggers + t.PropertyTriggers + t.Always;
static bool SameTables(Xlink a, Xlink b) => a.Users.Keys.SequenceEqual(b.Users.Keys) && a.Users.All(u => u.Value.Same(b.Users[u.Key]));

var tables = new List<Xlink>();
foreach (string file in files) {
    byte[] data = File.ReadAllBytes(file);
    var table = Xlink.Read(data);
    byte[] written = table.Write();
    string name = Path.GetFileName(file);
    Check(SameTables(table, Xlink.Read(written)), $"{name}: the written file reads back differently");
    Check(table.Users.Values.All(u => u.TargetsExist()), $"{name}: a trigger or jump leads to no call");
    // A mod's file may hold triggers for calls that are not there, which the reader leaves out; the game's has none.
    var before = Totals(data);
    var after = Totals(written);
    Check(before == after || tables.Count > 0 && before with { ActionTriggers = 0, PropertyTriggers = 0, Always = 0 } == after with { ActionTriggers = 0, PropertyTriggers = 0, Always = 0 }
        && Triggers(before) >= Triggers(after), $"{name}: counts changed from {before} to {after}");
    int[] same = [0xC, 0x10, 0x28, 0x2C, 0x48];   // asset values and sets, local names, enum names, users
    if (tables.Count == 0) {
        foreach (int at in same) Check(data.AsSpan(at, 4).SequenceEqual(written.AsSpan(at, 4)), $"{name}: header count {at:x} changed");
    }
    Console.WriteLine($"{name}: {table.Users.Count} entries, {before.Calls} calls, {before.ActionTriggers} action triggers, "
        + $"{data.Length} -> {written.Length} bytes{(before == after ? "" : $", {Triggers(before) - Triggers(after)} dead triggers left out")}");
    tables.Add(table);
}

// ---- made-up mods
var game = tables[0];
static XlinkCall Copy(XlinkCall c, uint? emit = null, XlinkParams? set = null, XlinkCall[]? children = null) => new() {
    Name = c.Name, Guid = c.Guid, Flags = c.Flags, EmitCount = emit ?? c.EmitCount, Unknown1C = c.Unknown1C, Condition = c.Condition,
    UnusedCondition = c.UnusedCondition, Params = set ?? c.Params, Container = c.Container, Children = children ?? c.Children, LeftoverParent = c.LeftoverParent,
};
static XlinkCall New(string name, XlinkCall like) => new() { Name = name, Guid = 0x12345678, EmitCount = 1, Params = like.Params };
static XlinkUser With(XlinkUser u, XlinkCall[]? calls = null, XlinkSlot[]? slots = null, XlinkAlwaysTrigger[]? always = null) => new() {
    Unknown00 = u.Unknown00, Unknown06 = u.Unknown06, LocalProperties = u.LocalProperties, Params = u.Params, Calls = calls ?? u.Calls,
    Slots = slots ?? u.Slots, Properties = u.Properties, Always = always ?? u.Always,
};
Xlink Mod(uint hash, XlinkUser user)
{
    var users = new SortedDictionary<uint, XlinkUser>(game.Users) { [hash] = user };
    return new Xlink { Version = game.Version, Definitions = game.Definitions, Users = users, Names = game.Names, EnumNames = game.EnumNames };
}
XlinkUser Merge(uint hash, out XlinkMerge merge, bool sameVersion, params XlinkUser[] mods)
{
    merge = new XlinkMerge(game);
    foreach (var m in mods) merge.Add(Mod(hash, m), sameVersion);
    return Xlink.Read(merge.Result.Write()).Users[hash];
}
static XlinkParams Direct(XlinkParams p, int index, uint value)
{
    var list = p.Entries.Values.ToArray();
    list[index] = (list[index].Bit, new XlinkValue(0, value));
    return new XlinkParams(new(list));
}

// An entry with asset calls of two parameters or more, a container, and actions that play calls.
var (key, entry) = game.Users.First(u => u.Value.Calls.Count(c => c.Params?.Entries.Values.Length > 1) >= 3
    && u.Value.Calls.Any(c => c.Container is { Grid: null, JumpTarget: null } && c.Children.Length > 1)
    && u.Value.Slots.Any(s => s.Actions.Values.Length > 1));
int first = Array.FindIndex(entry.Calls, c => c.Params?.Entries.Values.Length > 1);
int box = Array.FindIndex(entry.Calls, c => c.Container is { Grid: null, JumpTarget: null } && c.Children.Length > 1);
XlinkCall[] Replace(int at, XlinkCall call) { var list = entry.Calls.ToArray(); list[at] = call; return list; }

{   // each mod adds a call at the end; and two parameters of one call, one per mod
    var call = entry.Calls[first];
    var low = With(entry, [.. Replace(first, Copy(call, set: Direct(call.Params!, 0, 0x3F000001))), New("LowMod", call)]);
    var high = With(entry, [.. Replace(first, Copy(call, set: Direct(call.Params!, 1, 0x3F000002))), New("HighMod", call)]);
    var m = Merge(key, out var merge, true, low, high);
    Check(m.Calls.Any(c => c.Name == "LowMod") && m.Calls.Any(c => c.Name == "HighMod"), "both mods' added calls are kept");
    Check(m.Calls.Length == entry.Calls.Length + 2, "no other call appears or goes");
    Check(m.Calls[first].Params!.Entries.Values[0].Value.Data is 0x3F000001u && m.Calls[first].Params!.Entries.Values[1].Value.Data is 0x3F000002u,
        "two parameters of one call are combined");
    Check(merge.Conflicts == 0 && merge.Combined == 1, $"no clash is counted ({merge.Conflicts}, {merge.Combined})");
}
{   // the same value in both: the higher mod's
    var m = Merge(key, out var merge, true, With(entry, Replace(first, Copy(entry.Calls[first], emit: 7))), With(entry, Replace(first, Copy(entry.Calls[first], emit: 9))));
    Check(m.Calls[first].EmitCount == 9 && merge.Conflicts == 1, "the higher mod wins a clash and it is counted");
}
{   // a child added by each mod, in one container
    var parent = entry.Calls[box];
    var like = entry.Calls[first];
    var low = With(entry, Replace(box, Copy(parent, children: [New("LowChild", like), .. parent.Children])));
    var high = With(entry, Replace(box, Copy(parent, children: [.. parent.Children, New("HighChild", like)])));
    var names = Merge(key, out _, true, low, high).Calls[box].Children.Select(c => c.Name).ToArray();
    Check(names.Length == parent.Children.Length + 2 && names[0] == "LowChild" && names[^1] == "HighChild", "children keep their places");
}
{   // a removal stays with the same game version, and not when the mod is for another one
    var played = new HashSet<string>(entry.Slots.SelectMany(s => s.Actions.Values).SelectMany(a => a.Triggers.Values).Select(t => t.Target)
        .Concat(entry.Properties.SelectMany(p => p.Triggers.Values).Select(t => t.Target)).Concat(entry.Always.Select(t => t.Target)));
    XlinkUser.Walk(entry.Calls, "", (c, _) => { if (c.Container?.JumpTarget is { } j) played.Add(j); });
    int free = Array.FindIndex(entry.Calls, c => c.Params is not null && !played.Contains(c.Key) && entry.Calls.Count(o => o.Key == c.Key) == 1);
    int other = Array.FindIndex(entry.Calls, c => c.Params is not null && c != entry.Calls[free]);
    var gone = entry.Calls[free];
    var low = With(entry, entry.Calls.Where(c => c != gone).ToArray());
    var high = With(entry, Replace(other, Copy(entry.Calls[other], emit: 5)));
    Check(Merge(key, out _, true, low, high).Calls.All(c => c.Key != gone.Key), "a call one mod took out stays out");
    Check(Merge(key, out _, false, low, high).Calls.Any(c => c.Key == gone.Key), "a mod for another game version takes nothing out");
    // the other mod plays the removed call: it stays
    var trigger = new XlinkAlwaysTrigger(0x7777, 0, new(0), gone.Key, null);
    var kept = Merge(key, out _, true, low, With(entry, always: [.. entry.Always, trigger]));
    Check(kept.TargetsExist() && kept.Calls.Any(c => c.Key == gone.Key) && kept.Always.Any(t => t.Guid == 0x7777), "a call still played is kept");
}
{   // an action added by each mod: the list stays in name order
    int at = Array.FindIndex(entry.Slots, s => s.Actions.Values.Length > 1);
    var slot = entry.Slots[at];
    XlinkUser AddAction(string name)
    {
        var actions = slot.Actions.Values.Append(new XlinkAction(name, 0, slot.Actions.Values[0].Triggers)).OrderBy(a => a.Name, StringComparer.Ordinal).ToArray();
        var slots = entry.Slots.ToArray();
        slots[at] = slot with { Actions = new(actions) };
        return With(entry, slots: slots);
    }
    var names = Merge(key, out _, true, AddAction("Zz_Low"), AddAction("Aa_High")).Slots[at].Actions.Values.Select(a => a.Name).ToArray();
    Check(names.Contains("Zz_Low") && names.Contains("Aa_High") && names.SequenceEqual(names.Order(StringComparer.Ordinal)), "actions stay in name order");
}

// ---- real mods
if (files.Count > 1) {
    var merge = new XlinkMerge(game);
    foreach (var mod in tables.Skip(1)) merge.Add(mod);
    byte[] written = merge.Result.Write();
    var result = Xlink.Read(written);
    Check(result.Users.Values.All(u => u.TargetsExist()), "a trigger or jump of the merged file leads to no call");
    int alone = 0, together = 0;
    foreach (var (hash, user) in result.Users) {
        var vanilla = game.Users.GetValueOrDefault(hash);
        var changed = tables.Skip(1).Select(t => t.Users.GetValueOrDefault(hash)).Where(u => u is not null && (vanilla is null || !vanilla.Same(u))).ToArray();
        if (changed.Length == 0) Check(vanilla is not null && vanilla.Same(user), $"{hash:x8}: nobody changed it, yet it differs");
        else if (changed.Length == 1) { alone++; Check(changed[0]!.Same(user), $"{hash:x8}: differs from the only mod that changed it"); }
        else {
            together++;
            var has = new HashSet<string>();
            XlinkUser.Walk(user.Calls, "", (_, path) => has.Add(path));
            var known = new HashSet<string>();
            XlinkUser.Walk(vanilla?.Calls ?? [], "", (_, path) => known.Add(path));
            foreach (var mod in changed) XlinkUser.Walk(mod!.Calls, "", (_, path) => Check(known.Contains(path) || has.Contains(path), $"{hash:x8}: {path} is missing"));
        }
    }
    Console.WriteLine($"merged: {result.Users.Count} entries, {alone} changed by one mod, {together} by more, {merge.Conflicts} clashes, {written.Length} bytes");
    if (output is not null) File.WriteAllBytes(output, written);
}
else if (output is not null) File.WriteAllBytes(output, game.Write());

Console.WriteLine(failures == 0 ? "xlink_check: ok" : $"xlink_check: {failures} failures");
return failures == 0 ? 0 : 1;
