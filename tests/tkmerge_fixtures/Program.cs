// Builds two overlapping mods and a separate Options.tkcl for tests/mod_system_check.py --options-fixture.
// The check prepares each overlapping mod on
// its own, merges only the files they share (totk_tkmerge merge --only) and compares the result with one full merge.
//
//   dotnet run --project tests/tkmerge_fixtures -p:CustomAfterMicrosoftCommonTargets=<repository>/tools/tkformats/own_formats.targets
//     -- --romfs <install> --out <dir>
//
// Writes <dir>/src/<A|B>/romfs/... (the folder mods) and <dir>/A.tkcl, <dir>/B.tkcl. What the two mods change:
// - one actor pack: A edits one BYML member, B another, and both edit a third one (TkSharp merges the pack: the first
//   two edits both stay, the third is B's when B is above A);
// - one sound file both replace with different bytes (no merger: the higher mod's file is served);
// - one sound file both replace with the same bytes (no conflict at all);
// - one sound file each that only that mod replaces.
// The files come from the game RomFS of <install>; nothing of it is written outside <dir>.
using BymlLibrary;
using SarcLibrary;
using TkSharp.Core;
using TkSharp.Core.IO.Caching;
using TkSharp.Core.Models;
using TkSharp.Data.Embedded;
using TkSharp.Packaging;
using TotkTkMerge;

string? romfs = null, outDir = null;
for (int i = 0; i < args.Length; i++) {
    if (args[i] == "--romfs" && i + 1 < args.Length) romfs = args[++i];
    else if (args[i] == "--out" && i + 1 < args.Length) outDir = args[++i];
}
if (romfs is null || outDir is null) {
    Console.Error.WriteLine("usage: tkmerge_fixtures --romfs <install> --out <dir>");
    return 1;
}

using var checksumsStream = TkEmbeddedDataSource.GetChecksumsBin();
var checksums = TkChecksums.FromStream(checksumsStream);
using var pkStream = TkEmbeddedDataSource.GetPackFileLookup();
using var lookup = new TkPackFileLookup(pkStream);
using var rom = new RecompTkRom(romfs, checksums, lookup);
// The changelog builder keeps its game-data cache in a folder it is told once; the fixtures' own folder holds it.
TkSharp.Merging.TkChangelogBuilder.Init(new FixedRom(rom), Path.Combine(outDir, "builder-cache"));

const string pack = "Pack/Actor/Item_Fruit_A.pack.zs";
const string voice = "Voice/Resource/{0}/EventFlowMsg/DmT_GE_KaraBazaAfter_Stream/DmT_GE_KaraBazaAfter_Text_{1}_b.bwav";

byte[] Vanilla(string rel)
{
    using var data = rom.GetVanilla(rel, out _);
    if (data.IsEmpty) throw new FileNotFoundException(rel);
    return data.Span.ToArray();
}

var sarc = Sarc.FromBinary(Vanilla(pack));
var members = sarc.Keys.Where(k => k.EndsWith(".bgyml", StringComparison.Ordinal)).OrderBy(k => k, StringComparer.Ordinal)
    .Where(k => Byml.FromBinary(sarc[k]).Type == BymlNodeType.Map).Take(3).ToArray();
if (members.Length < 3) throw new InvalidDataException($"{pack} has fewer than three BYML map members");

// The pack with each listed member given a new root key holding value; written uncompressed under the .zs name
// would be wrong, so it goes out compressed with the pack dictionary as the game's file is.
byte[] EditedPack(params (string Member, string Key, int Value)[] edits)
{
    var s = Sarc.FromBinary(Vanilla(pack));
    foreach (var (member, key, value) in edits) {
        var byml = Byml.FromBinary(s[member], out var endianness, out var version);
        byml.GetMap()[key] = (Byml)(value);
        using var ms = new MemoryStream();
        byml.WriteBinary(ms, endianness, version);
        s[member] = ms.ToArray();
    }
    using var raw = new MemoryStream();
    s.Write(raw);
    var buffer = raw.ToArray();
    var compressed = new byte[buffer.Length + 4096];
    int size = rom.Zstd.Compress(buffer, compressed, zsDictionaryId: 3);
    return compressed[..size];
}

byte[] Changed(byte[] data, byte salt)
{
    var copy = (byte[])data.Clone();
    for (int i = copy.Length / 2; i < copy.Length; i++) copy[i] ^= salt;
    return copy;
}

void Put(string mod, string rel, byte[] bytes)
{
    string path = Path.Combine(outDir, "src", mod, "romfs", rel.Replace('/', Path.DirectorySeparatorChar));
    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    File.WriteAllBytes(path, bytes);
}

string shared = string.Format(voice, "EUde", "002"), same = string.Format(voice, "EUde", "012");
string onlyA = string.Format(voice, "EUes", "002"), onlyB = string.Format(voice, "EUes", "012");

Put("A", pack, EditedPack((members[0], "TotkRecompFixtureA", 1), (members[2], "TotkRecompFixtureShared", 10)));
Put("B", pack, EditedPack((members[1], "TotkRecompFixtureB", 2), (members[2], "TotkRecompFixtureShared", 20)));
Put("A", shared, Changed(Vanilla(shared), 0x5A));
Put("B", shared, Changed(Vanilla(shared), 0xA5));
Put("A", same, Changed(Vanilla(same), 0x33));
Put("B", same, Changed(Vanilla(same), 0x33));
Put("A", onlyA, Changed(Vanilla(onlyA), 0x11));
Put("B", onlyB, Changed(Vanilla(onlyB), 0x22));

foreach (var mod in new[] { "A", "B" }) {
    var project = new TkProject(Path.Combine(outDir, "src", mod));
    project.Mod.Name = $"Fixture {mod}";
    project.Mod.Version = "1.0.0";
    project.Mod.Author = "TotK Recomp tests";
    using var output = File.Create(Path.Combine(outDir, $"{mod}.tkcl"));
    await project.Package(output, rom);
}

// Two mutually exclusive choices with distinct output paths make it easy to check the selected option on disk.
Put("Options", same, Changed(Vanilla(same), 0x33));
var choices = new TkProject(Path.Combine(outDir, "src", "Options"));
choices.Mod.Name = "Option fixture";
choices.Mod.Version = "1.0.0";
choices.Mod.Author = "TotK Recomp tests";
var group = new TkModOptionGroup { Name = "Voice", Type = OptionGroupType.SingleRequired };
choices.Mod.OptionGroups.Add(group);
foreach (var (name, path) in new[] { ("First", onlyA), ("Second", onlyB) }) {
    Put(name, path, Changed(Vanilla(path), 0x55));
    var option = new TkModOption { Name = name, IsDefaultSelected = name == "First" };
    group.Options.Add(option);
    choices.RegisterItem(option, Path.Combine(outDir, "src", name));
}
using (var output = File.Create(Path.Combine(outDir, "Options.tkcl")))
    await choices.Package(output, rom);

Console.WriteLine($"pack members: {string.Join(", ", members)}");
return 0;

sealed class FixedRom(ITkRom rom) : ITkRomProvider
{
    public ITkRom GetRom() => rom;
}
