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
        bool jsonProgress = false;
        var modSpecs = new List<(string Name, string Path)>();

        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--romfs" && i + 1 < args.Length) romfsDir = args[++i];
            else if (args[i] == "--out" && i + 1 < args.Length) outDir = args[++i];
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

        var openPackages = new List<(string Name, TkclPackage Pkg, List<TkChangelog> Changelogs)>();
        try {
            long totalItems = 0;
            long totalBytes = 0;
            foreach (var (name, path) in modSpecs) {
                ct.ThrowIfCancellationRequested();
                var pkg = TkclPackage.Open(path);
                var cls = CollectDefaultChangelogs(pkg.Mod);
                totalItems += cls.Sum(c => c.ChangelogFiles.Count + c.MalsFiles.Count);
                totalBytes += pkg.Entries.Values.Sum(v => v.Length);
                openPackages.Add((name, pkg, cls));
            }
            initSw.Stop();

            // TOTK_MODS_ORDER is highest-priority FIRST; TkMerger applies LAST-wins, so reverse!
            var orderedChangelogs = new List<TkChangelog>();
            for (int i = openPackages.Count - 1; i >= 0; i--) {
                orderedChangelogs.AddRange(openPackages[i].Changelogs);
            }

            Directory.CreateDirectory(ProgressModWriter.ToLongPath(outDir));
            var writer = new ProgressModWriter(outDir, jsonOut, jsonProgress, totalItems, totalBytes);
            writer.EmitProgress("merge", 0, totalItems, 0, totalBytes, "");

            // Suppress noisy Console.WriteLine calls inside BfresLibrary/dependencies so stdout stays pure JSON/NDJSON.
            Console.SetOut(TextWriter.Null);
            var mergeSw = Stopwatch.StartNew();
            try {
                var merger = new TkMerger(writer, rom, locales: ["USen"]);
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
            // armour entries need it. Attribute it to the highest-priority mod: the runtime enables an archive's patch
            // sets from its own extracted\exefs folder, so a ZGW-only set still produces the same <build id>.ips.
            string topMod = openPackages[0].Name;
            var defaultPatch = TkPatch.CreateWithDefaults(rom.NsoBinaryId, shopParamLimit: 512);

            foreach (var (name, _, cls) in openPackages) {
                ct.ThrowIfCancellationRequested();
                string modExtDir = Path.Combine(outDir, "extracted", name);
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
                            string dst = ProgressModWriter.ToLongPath(Path.Combine(modExtDir, "exefs", $"subsdk{subIdx++}"));
                            Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                            File.WriteAllBytes(dst, bytes);
                            keptPlugins++;
                        }

                        foreach (var exeFile in cl.ExeFiles) {
                            if (exeFile.Equals("main", StringComparison.OrdinalIgnoreCase)) continue;
                            using var s = cl.Source.OpenRead($"exefs/{exeFile}");
                            string dst = ProgressModWriter.ToLongPath(Path.Combine(modExtDir, "exefs", exeFile));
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
                        string dst = ProgressModWriter.ToLongPath(Path.Combine(modExtDir, "cheats", $"{cheat.Name}.txt"));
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
                    string dst = ProgressModWriter.ToLongPath(Path.Combine(modExtDir, "exefs", $"{rom.NsoBinaryId.ToUpperInvariant()}.ips"));
                    Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                    using var fs = File.Create(dst);
                    mainPatch.WriteIps(fs);
                    keptIps++;
                }
            }
            exefsSw.Stop();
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
            foreach (var (_, pkg, _) in openPackages) pkg.Dispose();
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

    private static List<TkChangelog> CollectDefaultChangelogs(TkMod mod)
    {
        var list = new List<TkChangelog> { mod.Changelog };
        foreach (var grp in mod.OptionGroups.OrderBy(g => g.Priority)) {
            foreach (var opt in grp.DefaultSelectedOptions.OrderBy(o => o.Priority)) {
                list.Add(opt.Changelog);
            }
        }
        return list;
    }
}
