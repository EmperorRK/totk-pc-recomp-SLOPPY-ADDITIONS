using TkSharp.Core;
using TkSharp.Core.Models;
using TotkFormats;

namespace TotkTkMerge;

/// <summary>
/// Combines the sound-link and effect-link tables (SLink2/*.bslnk, ELink2/*.belnk) of the mods in a merge. The game has
/// one of each for all its sounds and effects, so every mod with sounds or effects of its own ships the whole file.
/// </summary>
public static class LinkTables
{
    /// <summary>What happened to one table. Error is set when the files could not be combined.</summary>
    public sealed record Outcome(string Canonical, int Mods, int Combined, int Conflicts, string? Error, string HighestSource);

    private const int ZsDictionary = 1;   // zs.zsdic, the one the game's own tables are packed with

    private static bool IsLinkTable(TkChangelogEntry e) => e.Type is ChangelogEntryType.Copy && e.ArchiveCanonicals.Count == 0
        && (e.Canonical.StartsWith("SLink2/", StringComparison.Ordinal) && e.Canonical.EndsWith(".bslnk", StringComparison.Ordinal)
            || e.Canonical.StartsWith("ELink2/", StringComparison.Ordinal) && e.Canonical.EndsWith(".belnk", StringComparison.Ordinal));

    /// <summary>
    /// Adds one changelog on top of <paramref name="changelogs"/> (lowest mod first) with each table that two or more of
    /// them write, combined. TkMerger copies the highest changelog's file, which is then the combined one, and enters
    /// its size in the resource size table.
    /// </summary>
    public static List<Outcome> Combine(List<TkChangelog> changelogs, ITkRom rom)
    {
        var outcomes = new List<Outcome>();
        var files = new Dictionary<string, byte[]>(StringComparer.Ordinal);
        var top = new TkChangelog { BuilderVersion = 0, GameVersion = rom.GameVersion, Source = new CombinedFiles(files) };

        foreach (var group in changelogs.Where(c => c.Source is not null)
                     .SelectMany(c => c.ChangelogFiles.Where(IsLinkTable).Select(e => (Entry: e, Source: c.Source!)))
                     .GroupBy(x => x.Entry.Canonical, StringComparer.Ordinal).Where(g => g.Count() > 1).ToArray()) {
            var highest = group.Last();
            string gamePath = rom.CanonicalToRelativePath(highest.Entry.Canonical, highest.Entry.Attributes);
            try {
                using var vanilla = rom.GetVanilla(gamePath, out _);
                if (vanilla.IsEmpty) throw new InvalidDataException("The game has no such file to compare with.");
                var merge = new XlinkMerge(Xlink.Read(vanilla.Span.ToArray()));
                int? gameVersion = FileVersion(gamePath);
                foreach (var (entry, source) in group) {
                    var (path, version) = SourcePath(entry, rom.GameVersion);
                    using var stream = source.OpenRead(path);
                    using var data = rom.Zstd.Decompress(stream);
                    merge.Add(Xlink.Read(data.Span.ToArray()), version is null || version == gameVersion);
                }

                byte[] table = merge.Result.Write();
                bool packed = highest.Entry.Attributes.HasFlag(TkFileAttributes.HasZsExtension);
                using var compressed = packed ? rom.Zstd.Compress(table, ZsDictionary) : default;
                files["romfs/" + highest.Entry.Canonical] = packed ? compressed.Span.ToArray() : table;
                top.ChangelogFiles.Add(new TkChangelogEntry(highest.Entry.Canonical, ChangelogEntryType.Copy, highest.Entry.Attributes,
                    highest.Entry.ZsDictionaryId));
                outcomes.Add(new(highest.Entry.Canonical, group.Count(), merge.Combined, merge.Conflicts, null, ""));
            }
            catch (InvalidDataException ex) {
                outcomes.Add(new(highest.Entry.Canonical, group.Count(), 0, 0, ex.Message, highest.Source.ToString() ?? ""));
            }
        }

        if (top.ChangelogFiles.Count > 0) changelogs.Add(top);
        return outcomes;
    }

    /// <summary>
    /// Where a changelog keeps the file, and the file version in its name. A changelog can hold one per game version;
    /// the choice is TkMerger's (GetRelativeRomFsPath, GetBestVersion): the newest one the installed game is not older than.
    /// </summary>
    private static (string Path, int? Version) SourcePath(TkChangelogEntry entry, int gameVersion)
    {
        if (entry.Versions.Count == 0) return (Path.Combine("romfs", entry.Canonical), null);
        int version = entry.Versions.LastOrDefault(v => gameVersion >= v, entry.Versions[0]);
        return (Path.Combine("romfs", $"{entry.Canonical}{version}"), version);
    }

    /// <summary>The number in a file name such as slink2.Product.110.bslnk.zs.</summary>
    private static int? FileVersion(string path)
        => Path.GetFileName(path).Split('.').Select(part => int.TryParse(part, out int n) ? n : (int?)null).FirstOrDefault(n => n is not null);

    private sealed class CombinedFiles(Dictionary<string, byte[]> files) : ITkSystemSource
    {
        private static string Key(string path) => path.Replace('\\', '/');
        public Stream OpenRead(string relativeFilePath) => new MemoryStream(files[Key(relativeFilePath)], writable: false);
        public bool Exists(string relativeFilePath) => files.ContainsKey(Key(relativeFilePath));
        public ITkSystemSource GetRelative(string relativeSourcePath) => this;
    }
}
