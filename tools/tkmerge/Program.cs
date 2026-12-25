using System.Diagnostics;
using System.IO.Hashing;
using System.Text;
using System.Text.Json;
using TkSharp.Core;
using TkSharp.Core.IO.Caching;
using TkSharp.Core.Models;
using TkSharp.Data.Embedded;
using TkSharp.Merging;
using ZstdSharp;

namespace TotkTkMerge;

public static class Program
{
    public static async Task<int> Main(string[] args)
    {
        if (args.Length == 0 || args[0] is "-h" or "--help") {
            Console.Error.WriteLine("Usage:");
            Console.Error.WriteLine("  totk_tkmerge inspect --romfs <install_or_romfs_dir> --mod <path> [--mod <path>...]");
            Console.Error.WriteLine("  totk_tkmerge merge --romfs <install_or_romfs_dir> --out <dir> --mod <name>=<path> [...] [--json-progress]");
            Console.Error.WriteLine("        [--index <file>]               list every RomFS file written, with its size and hash (preparing one mod)");
            Console.Error.WriteLine("        [--only <file>]                merge and write only the RomFS paths listed in <file> (the shared files)");
            Console.Error.WriteLine("        [--locales|--locale <a,b,...>] Mals locales to merge (default: all locales shipped in romfs.bin)");
            Console.Error.WriteLine("        [--base-mals <locale>=<file>]  substitute <file> as the vanilla Mals archive for <locale>");
            Console.Error.WriteLine("        [--options <name>=<id,...>]    selected option ULIDs for a .tkcl mod");
            Console.Error.WriteLine("        [--options-out <file>]         write option groups manifest (TSV) for the first .tkcl mod");
            Console.Error.WriteLine("  totk_tkmerge pack --romfs <install_or_romfs_dir> --project <TKMM project folder> --out <file.tkcl> [--cache <dir>]");
            Console.Error.WriteLine("  totk_tkmerge bench --work <dir>");
            return 1;
        }

        using var cts = new CancellationTokenSource();
        Console.CancelKeyPress += (_, e) => {
            e.Cancel = true;
            cts.Cancel();
        };

        try {
            return args[0] switch {
                "inspect" => RunInspect(args[1..]),
                "merge" => await RunMergeAsync(args[1..], cts.Token),
                "bench" => RunBench(args[1..]),
                "pack" => await RunPackAsync(args[1..], cts.Token),
                _ => throw new ArgumentException($"Unknown subcommand '{args[0]}'.")
            };
        }
        catch (OperationCanceledException) {
            Console.Error.WriteLine("Cancelled.");
            return 3;
        }
        catch (Exception ex) {
            Console.Error.WriteLine($"ERROR: {ex.GetType().Name}: {ex.Message}");
            Console.Error.WriteLine(ex.StackTrace);
            return 2;
        }
    }

    /// <summary>
    /// Fast (~150 ms) CPU Zstd + disk write micro-benchmark for cold-machine time-preview calibration.
    /// </summary>
    private static int RunBench(string[] args)
    {
        string workDir = Path.GetTempPath();
        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--work" && i + 1 < args.Length) workDir = args[++i];
        }

        Directory.CreateDirectory(workDir);
        const int bufBytes = 4 * 1024 * 1024;
        var data = new byte[bufBytes];
        for (int i = 0; i < data.Length; i++) {
            data[i] = (byte)((i * 31 + (i >> 8) * 17) & 0xFF);
        }

        var zstdSw = Stopwatch.StartNew();
        using (var comp = new Compressor(3)) {
            for (int r = 0; r < 2; r++) {
                _ = comp.Wrap(data);
            }
        }
        zstdSw.Stop();
        double zstdMbPerS = (2.0 * bufBytes / 1e6) / Math.Max(0.001, zstdSw.Elapsed.TotalSeconds);

        string tmpFile = Path.Combine(workDir, $".tkmerge-bench-{Environment.ProcessId}.tmp");
        var ioSw = Stopwatch.StartNew();
        try {
            using (var fs = new FileStream(tmpFile, FileMode.Create, FileAccess.Write, FileShare.None, 65536, FileOptions.WriteThrough)) {
                for (int r = 0; r < 2; r++) fs.Write(data, 0, data.Length);
                fs.Flush();
            }
        }
        finally {
            try { File.Delete(tmpFile); } catch { }
        }
        ioSw.Stop();
        double writeMbPerS = (2.0 * bufBytes / 1e6) / Math.Max(0.001, ioSw.Elapsed.TotalSeconds);

        using var ms = new MemoryStream(256);
        using (var w = new Utf8JsonWriter(ms)) {
            w.WriteStartObject();
            w.WriteString("type", "bench");
            w.WriteNumber("cpu_count", Environment.ProcessorCount);
            w.WriteNumber("zstd_mb_per_s", Math.Round(zstdMbPerS, 2));
            w.WriteNumber("write_mb_per_s", Math.Round(writeMbPerS, 2));
            w.WriteEndObject();
        }
        Console.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
        return 0;
    }

    /// <summary>
    /// Packs a TKMM project folder into a .tkcl (ProjectPacker), written beside --out and renamed into place when done,
    /// and prints {"type":"pack","name","option_group_count","bytes"}.
    /// </summary>
    private static async Task<int> RunPackAsync(string[] args, CancellationToken ct)
    {
        string? romfsDir = null, projectDir = null, outFile = null, cacheDir = null;
        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--romfs" && i + 1 < args.Length) romfsDir = args[++i];
            else if (args[i] == "--cache" && i + 1 < args.Length) cacheDir = args[++i];
            else if (args[i] == "--project" && i + 1 < args.Length) projectDir = args[++i];
            else if (args[i] == "--out" && i + 1 < args.Length) outFile = args[++i];
        }
        if (romfsDir is null || projectDir is null || outFile is null) {
            throw new ArgumentException("pack needs --romfs, --project and --out.");
        }
        if (!ProjectPacker.IsProject(projectDir)) {
            throw new ArgumentException($"'{projectDir}' is not a TKMM project folder (no .tkproj and no options folder).");
        }

        using var checksumsStream = TkEmbeddedDataSource.GetChecksumsBin();
        var checksums = TkChecksums.FromStream(checksumsStream);
        using var pkStream = TkEmbeddedDataSource.GetPackFileLookup();
        using var lookup = new TkPackFileLookup(pkStream);
        using var rom = new RecompTkRom(romfsDir, checksums, lookup);

        // The changelog builder needs the vanilla ROM and a folder for its game data cache (as FolderModAdapter).
        cacheDir ??= Path.Combine(Path.GetTempPath(), "totk_tkmerge-pack-cache");
        Directory.CreateDirectory(cacheDir);
        TkChangelogBuilder.Init(new FixedRomProvider(rom), cacheDir);
        var project = ProjectPacker.Load(projectDir);
        string tmp = outFile + ".part";
        try {
            await using (var fs = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None)) {
                await project.Package(fs, rom, ct);
            }
            File.Move(tmp, outFile, overwrite: true);
        }
        finally {
            if (File.Exists(tmp)) File.Delete(tmp);
        }

        using var ms = new MemoryStream(256);
        using (var w = new Utf8JsonWriter(ms)) {
            w.WriteStartObject();
            w.WriteString("type", "pack");
            w.WriteString("name", project.Mod.Name);
            w.WriteNumber("option_group_count", project.Mod.OptionGroups.Count);
            w.WriteNumber("bytes", new FileInfo(outFile).Length);
            w.WriteEndObject();
        }
        Console.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
        return 0;
    }

    private static int RunInspect(string[] args)
    {
        string? romfsDir = null;
        var modPaths = new List<string>();

        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--romfs" && i + 1 < args.Length) romfsDir = args[++i];
            else if (args[i] == "--mod" && i + 1 < args.Length) modPaths.Add(args[++i]);
        }

        var sw = Stopwatch.StartNew();
        using var ms = new MemoryStream(4096);
        using (var w = new Utf8JsonWriter(ms, new JsonWriterOptions { Indented = true })) {
            w.WriteStartObject();
            w.WriteString("type", "inspect");

            if (romfsDir is not null) {
                using var checksumsStream = TkEmbeddedDataSource.GetChecksumsBin();
                var checksums = TkChecksums.FromStream(checksumsStream);
                using var pkStream = TkEmbeddedDataSource.GetPackFileLookup();
                using var lookup = new TkPackFileLookup(pkStream);
                using var rom = new RecompTkRom(romfsDir, checksums, lookup);
                w.WriteNumber("game_version", rom.GameVersion);
                w.WriteString("nso_build_id", rom.NsoBinaryId);
                // The merge writes TkSharp's default patch (the 512 shop-parameter limit, see TkPatch) for any mod set,
                // so its presence is known before the merge runs and the preview can count the code rebuild it forces.
                w.WriteBoolean("default_patch", TkPatch.CreateWithDefaults(rom.NsoBinaryId).Entries.Count > 0);
            }

            w.WriteStartArray("mods");
            foreach (var mp in modPaths) {
                using var pkg = TkclPackage.Open(mp);
                var m = pkg.Mod;
                var changelogs = CollectDefaultChangelogs(m);

                long totalEntries = 0, sarcEntries = 0, dataEntries = 0, copyEntries = 0;
                long compressedBytes = 0, uncompressedBytes = 0;
                foreach (var kv in pkg.Entries) {
                    compressedBytes += kv.Value.CompressedLength;
                    uncompressedBytes += kv.Value.Length;
                }
                foreach (var cl in changelogs) {
                    foreach (var e in cl.ChangelogFiles) {
                        totalEntries++;
                        string c = e.Canonical;
                        if (c.EndsWith(".pack", StringComparison.OrdinalIgnoreCase)
                            || c.EndsWith(".blarc", StringComparison.OrdinalIgnoreCase)
                            || c.EndsWith(".bfarc", StringComparison.OrdinalIgnoreCase)) {
                            sarcEntries++;
                        } else if (c.EndsWith(".byml", StringComparison.OrdinalIgnoreCase)
                                   || c.EndsWith(".bgyml", StringComparison.OrdinalIgnoreCase)
                                   || c.EndsWith(".msbt", StringComparison.OrdinalIgnoreCase)
                                   || c.EndsWith(".bfevfl", StringComparison.OrdinalIgnoreCase)
                                   || c.EndsWith(".rsizetable", StringComparison.OrdinalIgnoreCase)) {
                            dataEntries++;
                        } else {
                            copyEntries++;
                        }
                    }
                }

                w.WriteStartObject();
                w.WriteString("path", mp);
                w.WriteString("id", m.Id.ToString());
                w.WriteString("name", m.Name);
                w.WriteString("version", m.Version);
                w.WriteString("author", m.Author);
                w.WriteNumber("changelog_game_version", m.Changelog.GameVersion);
                w.WriteNumber("option_group_count", m.OptionGroups.Count);
                w.WriteStartArray("option_groups");
                int grpIdx = 0;
                foreach (var grp in m.OptionGroups.OrderBy(g => g.Priority)) {
                    w.WriteStartObject();
                    w.WriteString("id", $"g{grpIdx++}");
                    w.WriteString("name", grp.Name ?? "");
                    w.WriteString("description", grp.Description ?? "");
                    w.WriteString("type", grp.Type.ToString());
                    w.WriteNumber("priority", grp.Priority);
                    var defaults = grp.DefaultSelectedOptions.Select(o => o.Id).ToHashSet();
                    w.WriteStartArray("options");
                    foreach (var opt in grp.Options.OrderBy(o => o.Priority)) {
                        w.WriteStartObject();
                        w.WriteString("id", opt.Id.ToString());
                        w.WriteString("name", opt.Name ?? "");
                        w.WriteString("description", opt.Description ?? "");
                        w.WriteNumber("priority", opt.Priority);
                        w.WriteBoolean("default_selected", defaults.Contains(opt.Id));
                        w.WriteEndObject();
                    }
                    w.WriteEndArray();
                    w.WriteEndObject();
                }
                w.WriteEndArray();
                w.WriteNumber("zip_entries", pkg.Entries.Count);
                w.WriteNumber("changelog_entries", totalEntries);
                w.WriteNumber("sarc_entries", sarcEntries);
                w.WriteNumber("data_entries", dataEntries);
                w.WriteNumber("copy_entries", copyEntries);
                w.WriteNumber("compressed_bytes", compressedBytes);
                w.WriteNumber("uncompressed_bytes", uncompressedBytes);
                w.WriteNumber("estimated_output_bytes", (long)(uncompressedBytes * 1.15));
                w.WriteNumber("mals_count", changelogs.Sum(c => c.MalsFiles.Count));
                w.WriteNumber("patch_count", changelogs.Sum(c => c.PatchFiles.Count));
                w.WriteNumber("cheat_count", changelogs.Sum(c => c.CheatFiles.Count));

                w.WriteStartArray("subsdk_plugins");
                foreach (var cl in changelogs) {
                    if (cl.Source is null) continue;
                    foreach (var sub in cl.SubSdkFiles) {
                        using var s = cl.Source.OpenRead($"exefs/{sub}");
                        var bytes = new byte[s.Length];
                        s.ReadExactly(bytes, 0, bytes.Length);
                        var kind = PluginClassifier.Classify(bytes);
                        w.WriteStartObject();
                        w.WriteString("file", sub);
                        w.WriteNumber("size", bytes.Length);
                        w.WriteString("kind", kind.ToString());
                        w.WriteBoolean("filtered", PluginClassifier.IsSwitchOnly(kind));
                        w.WriteEndObject();
                    }
                }
                w.WriteEndArray();
                w.WriteEndObject();
            }
            w.WriteEndArray();
            w.WriteNumber("inspect_ms", sw.ElapsedMilliseconds);
            w.WriteEndObject();
        }

        Console.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
        return 0;
    }

    private static async Task<int> RunMergeAsync(string[] args, CancellationToken ct)
    {
        string? romfsDir = null;
        string? outDir = null;
        string? indexFile = null;
        string? onlyFile = null;
        string? localesArg = null;
        string? optionsOutFile = null;
        bool jsonProgress = false;
        var modSpecs = new List<(string Name, string Path)>();
        var baseMalsSpecs = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var modOptions = new Dictionary<string, HashSet<string>>(StringComparer.OrdinalIgnoreCase);

        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--romfs" && i + 1 < args.Length) romfsDir = args[++i];
            else if (args[i] == "--out" && i + 1 < args.Length) outDir = args[++i];
            else if (args[i] == "--index" && i + 1 < args.Length) indexFile = args[++i];
            else if (args[i] == "--only" && i + 1 < args.Length) onlyFile = args[++i];
            else if ((args[i] == "--locales" || args[i] == "--locale") && i + 1 < args.Length) localesArg = args[++i];
            else if (args[i] == "--base-mals" && i + 1 < args.Length) {
                string raw = args[++i];
                int eq = raw.IndexOf('=');
                if (eq != 4 || eq + 1 >= raw.Length) {
                    throw new ArgumentException($"--base-mals expects <4-char-locale>=<path>, got '{raw}'.");
                }
                baseMalsSpecs[raw[..eq]] = raw[(eq + 1)..];
            }
            else if (args[i] == "--options-out" && i + 1 < args.Length) optionsOutFile = args[++i];
            else if (args[i] == "--options" && i + 1 < args.Length) {
                string raw = args[++i];
                int eq = raw.IndexOf('=');
                if (eq > 0) {
                    string mname = raw[..eq];
                    string vals = raw[(eq + 1)..];
                    var set = new HashSet<string>(
                        vals.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries),
                        StringComparer.OrdinalIgnoreCase);
                    modOptions[mname] = set;
                }
            }
            else if (args[i] == "--json-progress") jsonProgress = true;
            else if (args[i] == "--mod" && i + 1 < args.Length) {
                string raw = args[++i];
                int eq = raw.IndexOf('=');
                if (eq > 0) modSpecs.Add((raw[..eq], raw[(eq + 1)..]));
                else modSpecs.Add((Path.GetFileName(raw), raw));
            }
        }

        if (romfsDir is null || outDir is null || modSpecs.Count == 0) {
            throw new ArgumentException("merge requires --romfs, --out, and at least one --mod.");
        }

        var totalSw = Stopwatch.StartNew();
        var initSw = Stopwatch.StartNew();

        // TkMerger.MergeAsync starts one Task.Run per output file, and its zstd wrappers take locks, so blocked workers
        // make the thread pool add threads; NativeAOT's pool went past 400 of them, each holding its file's buffers
        // (17 GB peak for ZGW against 4.5 GB with 18 threads). SetMaxThreads refuses a value below the processor count
        // and then changes nothing, so the cap is the processor count, the lowest it accepts.
        int maxWorkers = Environment.ProcessorCount;
        ThreadPool.GetMaxThreads(out _, out int maxIo);
        ThreadPool.SetMinThreads(1, 1);
        if (!ThreadPool.SetMaxThreads(maxWorkers, Math.Max(maxWorkers, Math.Min(maxIo, 64)))) {
            Console.Error.WriteLine($"tkmerge: the thread pool refused a cap of {maxWorkers} workers");
        }

        var jsonOut = Console.Out;

        using var checksumsStream = TkEmbeddedDataSource.GetChecksumsBin();
        var checksums = TkChecksums.FromStream(checksumsStream);
        using var pkStream = TkEmbeddedDataSource.GetPackFileLookup();
        using var lookup = new TkPackFileLookup(pkStream);
        using var rom = new RecompTkRom(romfsDir, checksums, lookup);

        // --base-mals <locale>=<file>: the setup passes the imported 1.4.3 Brazilian Portuguese archive as EUen when the
        // player reads Portuguese on 1.2.1 (installer/merge.py ptbr_base), so the mods' message changes land on the
        // Portuguese text. It is registered after the mods' changelogs are built (below): a folder mod's messages are
        // compared with the game's own text, or every entry of a folder mod's EUen archive would count as changed.
        foreach (var (loc, hostPath) in baseMalsSpecs) {
            if (!File.Exists(hostPath)) {
                throw new FileNotFoundException($"--base-mals file for '{loc}' not found: '{hostPath}'.", hostPath);
            }
        }

        string[] allLocales = localesArg is not null
            ? localesArg.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            : (rom.AvailableLocales.Count > 0 ? rom.AvailableLocales.ToArray() : ["USen"]);

        // With --only, the merge rebuilds only the shared files: parse it before opening mods so loose folder mods only
        // build changelogs for those shared files (O(|shared|) instead of walking thousands of textures).
        HashSet<string>? only = null;
        if (onlyFile is not null) {
            only = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var line in File.ReadAllLines(onlyFile)) {
                string p = line.Trim().Replace('\\', '/');
                if (p.Length > 0) only.Add(p.StartsWith("romfs/", StringComparison.OrdinalIgnoreCase) ? p : "romfs/" + p);
            }
        }

        string builderCacheDir = Path.Combine(outDir, "builder-cache");
        var openPackages = new List<(string Name, TkclPackage? Pkg, List<TkChangelog> Changelogs)>();
        try {
            long totalItems = 0;
            long totalBytes = 0;
            foreach (var (name, path) in modSpecs) {
                ct.ThrowIfCancellationRequested();
                if (Directory.Exists(path)) {
                    var cl = FolderModAdapter.BuildChangelog(path, rom, builderCacheDir, only);
                    var cls = new List<TkChangelog> { cl };
                    totalItems += cl.ChangelogFiles.Count + cl.MalsFiles.Count;
                    openPackages.Add((name, null, cls));
                } else {
                    var pkg = TkclPackage.Open(path);
                    modOptions.TryGetValue(name, out var selectedOpts);
                    var cls = CollectChangelogs(pkg.Mod, selectedOpts);
                    totalItems += cls.Sum(c => c.ChangelogFiles.Count + c.MalsFiles.Count);
                    totalBytes += pkg.Entries.Values.Sum(v => v.Length);
                    openPackages.Add((name, pkg, cls));
                }
            }
            initSw.Stop();

            string[] locales = allLocales;
            if (only is not null) {
                locales = allLocales
                    .Where(loc => rom.FindMalsPath(loc) is { } mp && only.Contains("romfs/" + mp))
                    .ToArray();
                for (int i = 0; i < openPackages.Count; i++) {
                    var (name, pkg, cls) = openPackages[i];
                    if (pkg is not null) {
                        openPackages[i] = (name, pkg, cls.Select(cl => OnlyFor(cl, only, rom, keepMals: locales.Length > 0)).ToList());
                    }
                }
                totalItems = openPackages.Sum(p => p.Changelogs.Sum(c => c.ChangelogFiles.Count))
                    + (openPackages.Any(p => p.Changelogs.Any(c => c.MalsFiles.Count > 0)) ? locales.Length : 0);
            }
            else {
                totalItems = openPackages.Sum(p => p.Changelogs.Sum(c => c.ChangelogFiles.Count))
                    + (openPackages.Any(p => p.Changelogs.Any(c => c.MalsFiles.Count > 0)) ? locales.Length : 0);
            }

            foreach (var (loc, hostPath) in baseMalsSpecs) {
                if (rom.FindMalsPath(loc) is { } malsRel) rom.AddBaseOverride(malsRel, hostPath);
            }

            // TOTK_MODS_ORDER is highest-priority FIRST; TkMerger applies LAST-wins, so reverse!
            var orderedChangelogs = new List<TkChangelog>();
            for (int i = openPackages.Count - 1; i >= 0; i--) {
                orderedChangelogs.AddRange(openPackages[i].Changelogs);
            }

            // TkSharp has no merger for the sound-link and effect-link tables and would keep the highest mod's file.
            var linkTables = LinkTables.Combine(orderedChangelogs, rom);

            Directory.CreateDirectory(ProgressModWriter.ToLongPath(outDir));
            var writer = new ProgressModWriter(outDir, jsonOut, jsonProgress, totalItems, totalBytes, only);
            writer.EmitProgress("merge", 0, totalItems, 0, totalBytes, "");

            foreach (var table in linkTables) {
                if (table.Error is not null) {
                    Console.Error.WriteLine($"tkmerge: {table.Canonical}: {table.Error} The highest mod's file is used as it is.");
                    if (jsonProgress) EmitWarning(jsonOut, "link_table_not_merged", table.HighestSource, table.Canonical, table.Error);
                }
                else {
                    Console.Error.WriteLine($"tkmerge: {table.Canonical}: {table.Mods} mods combined, {table.Combined} entries changed "
                        + $"by more than one of them, {table.Conflicts} values where the higher mod won");
                }
            }

            // Suppress noisy Console.WriteLine calls inside BfresLibrary/dependencies so stdout stays pure JSON/NDJSON.
            Console.SetOut(TextWriter.Null);
            var mergeSw = Stopwatch.StartNew();
            try {
                var merger = new TkMerger(writer, rom, locales: locales);
                await merger.MergeAsync(orderedChangelogs, ct);
            }
            finally {
                Console.SetOut(jsonOut);
            }
            mergeSw.Stop();
            writer.EmitProgress("merge", writer.WrittenFiles, Math.Max(totalItems, writer.WrittenFiles),
                writer.WrittenBytes, Math.Max(totalBytes, writer.WrittenBytes), "");

            // Extract per-mod exefs (filtering UltraCam/WiiXLaunch) and cheats into <out>/extracted/<mod_name>/
            var exefsSw = Stopwatch.StartNew();
            var filteredPlugins = new List<(string Mod, string File, string Kind)>();
            int keptPlugins = 0, keptIps = 0, keptCheats = 0;

            // TkSharp's TkMerger always applies its own default patch (TkPatch.CreateWithDefaults, the 512
            // shop-parameter limit) on top of the mods' patches, so TKMM output always carries it and ZGW's added
            // armour entries need it. Attribute it to the highest-priority .tkcl mod: the runtime enables an archive's
            // patch sets from its own extracted\exefs folder, so a ZGW-only set still produces the same <build id>.ips.
            string? topMod = openPackages.FirstOrDefault(p => p.Pkg is not null).Name;
            var defaultPatch = TkPatch.CreateWithDefaults(rom.NsoBinaryId, shopParamLimit: 512);

            // The shared-files merge (--only) writes RomFS files only: each mod's code parts were extracted when it was
            // prepared, and the setup copies them from there. Folder mods serve their own exefs/cheats directly.
            foreach (var (name, pkg, cls) in only is null ? openPackages : []) {
                if (pkg is null) continue;
                ct.ThrowIfCancellationRequested();
                int subIdx = 1;
                var seenSubHashes = new HashSet<ulong>();
                TkPatch? mainPatch = null;

                foreach (var cl in cls) {
                    if (cl.Source is not null) {
                        foreach (var sub in cl.SubSdkFiles) {
                            using var s = cl.Source.OpenRead($"exefs/{sub}");
                            var bytes = new byte[s.Length];
                            s.ReadExactly(bytes, 0, bytes.Length);
                            var kind = PluginClassifier.Classify(bytes);
                            if (PluginClassifier.IsSwitchOnly(kind)) {
                                filteredPlugins.Add((name, sub, kind.ToString()));
                                if (jsonProgress) EmitWarning(jsonOut, "plugin_filtered", name, sub, kind.ToString());
                                continue;
                            }
                            ulong h = XxHash3.HashToUInt64(bytes);
                            if (!seenSubHashes.Add(h)) continue;
                            string dst = ProgressModWriter.Inside(outDir, "extracted", name, "exefs", $"subsdk{subIdx++}");
                            Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                            File.WriteAllBytes(dst, bytes);
                            keptPlugins++;
                        }

                        foreach (var exeFile in cl.ExeFiles) {
                            if (exeFile.Equals("main", StringComparison.OrdinalIgnoreCase)) continue;
                            using var s = cl.Source.OpenRead($"exefs/{exeFile}");
                            string dst = ProgressModWriter.Inside(outDir, "extracted", name, "exefs", exeFile);
                            Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                            using var fs = File.Create(dst);
                            s.CopyTo(fs);
                        }
                    }

                    foreach (var patch in cl.PatchFiles) {
                        if (!string.Equals(patch.NsoBinaryId, rom.NsoBinaryId, StringComparison.OrdinalIgnoreCase)) continue;
                        mainPatch ??= new TkPatch(rom.NsoBinaryId);
                        foreach (var (address, value) in patch.Entries) {
                            mainPatch.Entries[address] = value;
                        }
                    }

                    foreach (var cheat in cl.CheatFiles) {
                        string dst = ProgressModWriter.Inside(outDir, "extracted", name, "cheats", $"{cheat.Name}.txt");
                        Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                        using var fs = File.Create(dst);
                        using var swTxt = new StreamWriter(fs);
                        cheat.WriteText(swTxt);
                        keptCheats++;
                    }
                }

                if (string.Equals(name, topMod, StringComparison.OrdinalIgnoreCase) && defaultPatch.Entries.Count > 0) {
                    mainPatch ??= new TkPatch(rom.NsoBinaryId);
                    foreach (var (address, value) in defaultPatch.Entries) {
                        mainPatch.Entries.TryAdd(address, value);   // a mod's own value for a site wins
                    }
                }

                if (mainPatch is { Entries.Count: > 0 }) {
                    string dst = ProgressModWriter.Inside(outDir, "extracted", name, "exefs", $"{rom.NsoBinaryId.ToUpperInvariant()}.ips");
                    Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                    using var fs = File.Create(dst);
                    mainPatch.WriteIps(fs);
                    keptIps++;
                }
            }
            exefsSw.Stop();
            if (indexFile is not null) WriteIndex(indexFile, outDir, writer.WrittenRomfs);
            if (optionsOutFile is not null) {
                var firstPkg = openPackages.FirstOrDefault(p => p.Pkg is not null).Pkg;
                if (firstPkg is not null) WriteOptionsManifest(optionsOutFile, firstPkg.Mod);
            }
            totalSw.Stop();

            using var proc = Process.GetCurrentProcess();
            using var ms = new MemoryStream(1024);
            using (var w = new Utf8JsonWriter(ms, new JsonWriterOptions { Indented = !jsonProgress })) {
                w.WriteStartObject();
                w.WriteString("type", "done");
                w.WriteNumber("game_version", rom.GameVersion);
                w.WriteString("nso_build_id", rom.NsoBinaryId);
                w.WriteNumber("written_files", writer.WrittenFiles);
                w.WriteNumber("written_bytes", writer.WrittenBytes);
                w.WriteNumber("kept_plugins", keptPlugins);
                w.WriteNumber("kept_ips", keptIps);
                w.WriteNumber("kept_cheats", keptCheats);
                w.WriteStartArray("filtered_plugins");
                foreach (var fp in filteredPlugins) {
                    w.WriteStartObject();
                    w.WriteString("mod", fp.Mod);
                    w.WriteString("file", fp.File);
                    w.WriteString("kind", fp.Kind);
                    w.WriteEndObject();
                }
                w.WriteEndArray();
                w.WriteNumber("init_s", Math.Round(initSw.Elapsed.TotalSeconds, 2));
                w.WriteNumber("merge_s", Math.Round(mergeSw.Elapsed.TotalSeconds, 2));
                w.WriteNumber("exefs_s", Math.Round(exefsSw.Elapsed.TotalSeconds, 2));
                w.WriteNumber("total_s", Math.Round(totalSw.Elapsed.TotalSeconds, 2));
                w.WriteNumber("peak_working_set_mb", Math.Round(proc.PeakWorkingSet64 / (1024.0 * 1024.0), 1));
                var gci = GC.GetGCMemoryInfo(GCKind.Any);
                w.WriteNumber("peak_private_mb", Math.Round(proc.PeakPagedMemorySize64 / (1024.0 * 1024.0), 1));
                w.WriteNumber("gc_heap_mb", Math.Round(gci.HeapSizeBytes / (1024.0 * 1024.0), 1));
                w.WriteNumber("gc_committed_mb", Math.Round(gci.TotalCommittedBytes / (1024.0 * 1024.0), 1));
                w.WriteNumber("gc_limit_mb", Math.Round(gci.TotalAvailableMemoryBytes / (1024.0 * 1024.0), 1));
                w.WriteNumber("gc_gen2", GC.CollectionCount(2));
                w.WriteNumber("gc_gen0", GC.CollectionCount(0));
                w.WriteEndObject();
            }
            jsonOut.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
            jsonOut.Flush();
            return 0;
        }
        finally {
            foreach (var (_, pkg, _) in openPackages) pkg?.Dispose();
        }
    }

    private static void EmitWarning(TextWriter jsonOut, string code, string mod, string file, string reason)
    {
        using var ms = new MemoryStream(256);
        using (var w = new Utf8JsonWriter(ms)) {
            w.WriteStartObject();
            w.WriteString("type", "warning");
            w.WriteString("code", code);
            w.WriteString("mod", mod);
            w.WriteString("file", file);
            w.WriteString("reason", reason);
            w.WriteEndObject();
        }
        jsonOut.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
        jsonOut.Flush();
    }

    /// <summary>
    /// The RomFS paths (relative to romfs/, forward slashes) a changelog entry writes in a merge: its own file, or, for
    /// a file kept inside packs, each pack that holds it. These are the paths TkMerger.CopyToOutput and
    /// TkPackFileCollector.Write give to the writer.
    /// </summary>
    internal static IEnumerable<string> ChangelogOutputs(TkChangelogEntry e, ITkRom rom)
    {
        if (e.ArchiveCanonicals.Count == 0) {
            yield return rom.CanonicalToRelativePath(e.Canonical, e.Attributes).Replace('\\', '/');
            yield break;
        }
        foreach (var archive in e.ArchiveCanonicals) {
            yield return rom.CanonicalToRelativePath(archive, e.Attributes).Replace('\\', '/');
        }
    }

    /// <summary>
    /// A copy of cl holding only the entries that write one of the paths in only, and its Mals files (the writer drops
    /// the Mals archive when it is not listed). Code parts (patches, cheats, plugins, ExeFS files) are left out. The
    /// resource size override entry stays: TkMerger reads the mod's size table through it.
    /// </summary>
    private static TkChangelog OnlyFor(TkChangelog cl, HashSet<string> only, ITkRom rom, bool keepMals)
    {
        var copy = new TkChangelog { BuilderVersion = cl.BuilderVersion, GameVersion = cl.GameVersion, Source = cl.Source };
        foreach (var e in cl.ChangelogFiles) {
            if (e.Canonical == TkSharp.Merging.ResourceSizeTable.TkResourceSizeOverride.CANONICAL
                || ChangelogOutputs(e, rom).Any(p => only.Contains("romfs/" + p))) {
                copy.ChangelogFiles.Add(e);
            }
        }
        if (keepMals) {
            copy.MalsFiles.AddRange(cl.MalsFiles);
        }
        return copy;
    }


    /// <summary>
    /// The prepare index: one line per RomFS file the merge wrote, "path\tsize\thash" (path relative to romfs/, forward
    /// slashes; hash: XXH3-64 of the file, hex). The setup compares the indexes of the enabled mods: a path two mods
    /// write with different contents is a shared file, merged again with --only.
    /// </summary>
    private static void WriteIndex(string indexFile, string outDir, IReadOnlyCollection<string> written)
    {
        var paths = written.Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(p => p, StringComparer.Ordinal).ToArray();
        var lines = new string[paths.Length];
        Parallel.For(0, paths.Length, i => {
            string full = ProgressModWriter.Inside(outDir, paths[i]);
            using var fs = new FileStream(full, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
            var hash = new XxHash3();
            hash.Append(fs);
            lines[i] = $"{paths[i]["romfs/".Length..]}\t{fs.Length}\t{hash.GetCurrentHashAsUInt64():x16}";
        });
        string tmp = indexFile + ".tmp";
        File.WriteAllText(tmp, string.Join('\n', lines) + "\n", new UTF8Encoding(false));
        File.Move(tmp, indexFile, overwrite: true);
    }

    private static List<TkChangelog> CollectDefaultChangelogs(TkMod mod)
        => CollectChangelogs(mod, selectedOptionIds: null);

    private static List<TkChangelog> CollectChangelogs(TkMod mod, HashSet<string>? selectedOptionIds)
    {
        var list = new List<TkChangelog> { mod.Changelog };
        foreach (var grp in mod.OptionGroups.OrderBy(g => g.Priority)) {
            if (selectedOptionIds is null) {
                foreach (var opt in grp.DefaultSelectedOptions.OrderBy(o => o.Priority)) {
                    list.Add(opt.Changelog);
                }
                continue;
            }
            var ordered = grp.Options.OrderBy(o => o.Priority).ToList();
            var picked = ordered.Where(o => selectedOptionIds.Contains(o.Id.ToString())).ToList();
            if (grp.Type is OptionGroupType.Single or OptionGroupType.SingleRequired && picked.Count > 1) {
                picked = [picked[0]];
            }
            if (picked.Count == 0 && grp.Type is OptionGroupType.SingleRequired or OptionGroupType.MultiRequired) {
                picked = grp.DefaultSelectedOptions.OrderBy(o => o.Priority).ToList();
                if (picked.Count == 0 && ordered.Count > 0) picked = [ordered[0]];
            }
            foreach (var opt in picked) {
                list.Add(opt.Changelog);
            }
        }
        return list;
    }

    private static string SanitizeTsv(string? s)
        => (s ?? string.Empty).Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ').Trim();

    /// <summary>
    /// Tab-separated manifest of a .tkcl mod's option groups for runtime/mods.c (no JSON parser needed in C):
    ///   G\t&lt;group_id&gt;\t&lt;type&gt;\t&lt;group_name&gt;
    ///   O\t&lt;group_id&gt;\t&lt;opt_id&gt;\t&lt;default:0|1&gt;\t&lt;opt_name&gt;\t&lt;opt_desc&gt;
    /// </summary>
    private static void WriteOptionsManifest(string path, TkMod mod)
    {
        var lines = new List<string>();
        int grpIdx = 0;
        foreach (var grp in mod.OptionGroups.OrderBy(g => g.Priority)) {
            string gid = $"g{grpIdx++}";
            lines.Add($"G\t{gid}\t{grp.Type}\t{SanitizeTsv(grp.Name)}");
            var defaults = grp.DefaultSelectedOptions.Select(o => o.Id).ToHashSet();
            foreach (var opt in grp.Options.OrderBy(o => o.Priority)) {
                int def = defaults.Contains(opt.Id) ? 1 : 0;
                lines.Add($"O\t{gid}\t{opt.Id}\t{def}\t{SanitizeTsv(opt.Name)}\t{SanitizeTsv(opt.Description)}");
            }
        }
        if (lines.Count == 0) {
            if (File.Exists(path)) File.Delete(path);
            return;
        }
        string tmp = path + ".tmp";
        File.WriteAllText(tmp, string.Join('\n', lines) + "\n", new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }
}
