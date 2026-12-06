using System.Buffers.Binary;
using System.Text;
using System.Text.Json;
using Microsoft.Win32.SafeHandles;
using TkSharp.Core;
using TkSharp.Core.Exceptions;
using TkSharp.Core.IO.Buffers;
using TkSharp.Core.IO.Caching;
using TkSharp.Core.IO.Parsers;

namespace TotkTkMerge;

/// <summary>
/// ITkRom backed directly by TotK Recomp's romfs/romfs.bin + romfs-index.bin (or romfs/index.json).
/// Thread-safe random access via SafeFileHandle + RandomAccess.Read (no unpacked Switch dump needed).
/// </summary>
public sealed class RecompTkRom : ITkRom
{
    private readonly SafeFileHandle _romfsHandle;
    private readonly Dictionary<string, (long Offset, int Size)> _exact;
    private readonly Dictionary<string, (long Offset, int Size)> _nocase;
    private readonly TkChecksums _checksums;
    private readonly TkPackFileLookup _packFileLookup;

    public RecompTkRom(string installOrRomfsDir, TkChecksums checksums, TkPackFileLookup packFileLookup)
    {
        _checksums = checksums;
        _packFileLookup = packFileLookup;

        var (romfsBinPath, indexBinPath, indexJsonPath) = ResolvePaths(installOrRomfsDir);
        _romfsHandle = File.OpenHandle(romfsBinPath, FileMode.Open, FileAccess.Read, FileShare.Read, FileOptions.RandomAccess);

        try {
            (_exact, _nocase) = indexBinPath is not null
                ? LoadBinaryIndex(indexBinPath)
                : LoadJsonIndex(indexJsonPath!);

            using (var regionLangMask = ReadRaw("System/RegionLangMask.txt")) {
                if (regionLangMask.IsEmpty) {
                    throw new GameRomException("RegionLangMask.txt not found in romfs.bin.");
                }
                GameVersion = RegionLangMaskParser.ParseVersion(regionLangMask.Span, out var nsoBinaryId);
                NsoBinaryId = nsoBinaryId;
            }

            using (var zsDicRaw = ReadRaw("Pack/ZsDic.pack.zs")) {
                if (zsDicRaw.IsEmpty) {
                    throw new GameRomException("Pack/ZsDic.pack.zs not found in romfs.bin.");
                }
                using var ms = new MemoryStream(zsDicRaw.Segment.Array!, zsDicRaw.Segment.Offset, zsDicRaw.Segment.Count, writable: false);
                Zstd = new TkZstd(ms);
            }

            using (var addrRaw = ReadRaw($"System/AddressTable/Product.{GameVersion}.Nin_NX_NVN.atbl.byml.zs")) {
                if (addrRaw.IsEmpty) {
                    throw new GameRomException($"AddressTable Product.{GameVersion} not found in romfs.bin.");
                }
                AddressTable = AddressTableParser.ParseAddressTable(addrRaw.Span, Zstd);
            }

            using (var efRaw = ReadRaw($"{AddressTable["Event/EventFlow/EventFlowFileEntry.Product.byml"]}.zs")) {
                if (efRaw.IsEmpty) throw new GameRomException("EventFlowFileEntry not found in romfs.bin.");
                EventFlowVersions = EventFlowFileEntryParser.ParseFileEntry(efRaw.Span, Zstd);
            }

            using (var fxRaw = ReadRaw($"{AddressTable["Effect/EffectFileInfo.Product.Nin_NX_NVN.byml"]}.zs")) {
                if (fxRaw.IsEmpty) throw new GameRomException("EffectFileInfo not found in romfs.bin.");
                EffectVersions = EffectInfoParser.ParseFileEntry(fxRaw.Span, Zstd);
            }

            using (var aiRaw = ReadRaw($"{AddressTable["AI/FileEntry/FileEntry.Product.byml"]}.zs")) {
                if (aiRaw.IsEmpty) throw new GameRomException("AI FileEntry not found in romfs.bin.");
                AiVersions = StandardFileEntryParser.ParseStandardFileEntry(aiRaw.Span, Zstd);
            }

            using (var lgRaw = ReadRaw($"{AddressTable["Logic/FileEntry/FileEntry.Product.byml"]}.zs")) {
                if (lgRaw.IsEmpty) throw new GameRomException("Logic FileEntry not found in romfs.bin.");
                LogicVersions = StandardFileEntryParser.ParseStandardFileEntry(lgRaw.Span, Zstd);
            }

            using (var sqRaw = ReadRaw($"{AddressTable["Sequence/FileEntry/FileEntry.Product.byml"]}.zs")) {
                if (sqRaw.IsEmpty) throw new GameRomException("Sequence FileEntry not found in romfs.bin.");
                SequenceVersions = StandardFileEntryParser.ParseStandardFileEntry(sqRaw.Span, Zstd);
            }
        }
        catch {
            _romfsHandle.Dispose();
            throw;
        }
    }

    public int GameVersion { get; }
    public string NsoBinaryId { get; }
    public TkZstd Zstd { get; }
    public IDictionary<string, string> AddressTable { get; }
    public Dictionary<string, string>.AlternateLookup<ReadOnlySpan<char>> EventFlowVersions { get; }
    public Dictionary<string, string>.AlternateLookup<ReadOnlySpan<char>> EffectVersions { get; }
    public Dictionary<string, string>.AlternateLookup<ReadOnlySpan<char>> AiVersions { get; }
    public Dictionary<string, string>.AlternateLookup<ReadOnlySpan<char>> LogicVersions { get; }
    public Dictionary<string, string>.AlternateLookup<ReadOnlySpan<char>> SequenceVersions { get; }

    public RentedBuffer<byte> GetVanilla(string relativeFilePath, out bool isFoundMissing)
    {
        isFoundMissing = false;
        var raw = ReadRaw(relativeFilePath);
        if (raw.IsEmpty) {
            return _packFileLookup.GetNested(relativeFilePath, this, out isFoundMissing);
        }

        var rawSpan = raw.Span;
        if (!TkZstd.IsCompressed(rawSpan)) {
            return raw;
        }

        try {
            var decompressed = RentedBuffer<byte>.Allocate(TkZstd.GetDecompressedSize(rawSpan));
            Zstd.Decompress(rawSpan, decompressed.Span);
            return decompressed;
        }
        finally {
            raw.Dispose();
        }
    }

    public bool IsVanilla(ReadOnlySpan<char> canonical, Span<byte> src, int fileVersion)
        => _checksums.IsFileVanilla(canonical, src, fileVersion);

    public bool IsVanillaAnyVersion(ReadOnlySpan<char> canonical, Span<byte> src)
        => _checksums.IsFileVanillaAnyVersion(canonical, src);

    public void Dispose()
    {
        Zstd.Dispose();
        _romfsHandle.Dispose();
    }

    private RentedBuffer<byte> ReadRaw(string relativeFilePath)
    {
        var key = relativeFilePath.Replace('\\', '/').TrimStart('/');
        if (!_exact.TryGetValue(key, out var entry) && !_nocase.TryGetValue(key, out entry)) {
            return default;
        }

        var buf = RentedBuffer<byte>.Allocate(entry.Size);
        var span = buf.Span;
        int total = 0;
        while (total < entry.Size) {
            int n = RandomAccess.Read(_romfsHandle, span[total..], entry.Offset + total);
            if (n <= 0) {
                buf.Dispose();
                throw new EndOfStreamException($"Unexpected EOF reading '{key}' from romfs.bin at {entry.Offset + total}.");
            }
            total += n;
        }
        return buf;
    }

    private static (string RomfsBin, string? IndexBin, string? IndexJson) ResolvePaths(string dir)
    {
        // The index.json beside romfs.bin is written with that image, so it is the authoritative one: romfs-index.bin
        // beside the exe is rebuilt after a game update in the Compile step, which runs after MergeMods, so it can still
        // describe the previous version when the merge reads it. The bin is used only where no index.json exists.
        var romfsSub = Path.Combine(dir, "romfs", "romfs.bin");
        if (File.Exists(romfsSub)) {
            var idxBin = Path.Combine(dir, "romfs-index.bin");
            var idxJson = Path.Combine(dir, "romfs", "index.json");
            bool json = File.Exists(idxJson);
            return (romfsSub, json ? null : File.Exists(idxBin) ? idxBin : null, json ? idxJson : null);
        }

        var directBin = Path.Combine(dir, "romfs.bin");
        if (File.Exists(directBin)) {
            var parentIdxBin = Path.Combine(Path.GetDirectoryName(dir) ?? dir, "romfs-index.bin");
            var idxJson = Path.Combine(dir, "index.json");
            bool json = File.Exists(idxJson);
            return (directBin, json ? null : File.Exists(parentIdxBin) ? parentIdxBin : null, json ? idxJson : null);
        }

        throw new FileNotFoundException($"Could not find romfs.bin under '{dir}'.");
    }

    private static (Dictionary<string, (long, int)>, Dictionary<string, (long, int)>) LoadBinaryIndex(string path)
    {
        byte[] data = File.ReadAllBytes(path);
        if (data.Length < 24 || Encoding.ASCII.GetString(data, 0, 8) != "TOTKRFS1") {
            throw new InvalidDataException($"Invalid romfs-index.bin magic in '{path}'.");
        }

        int count = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(8, 8)));
        int stringsOffset = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(16, 8)));
        var exact = new Dictionary<string, (long, int)>(count, StringComparer.Ordinal);
        var nocase = new Dictionary<string, (long, int)>(count, StringComparer.OrdinalIgnoreCase);

        int rowPos = 24;
        for (int i = 0; i < count; i++, rowPos += 24) {
            long offset = checked((long)BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(rowPos, 8)));
            int size = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(data.AsSpan(rowPos + 8, 8)));
            int nameOff = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(rowPos + 16, 4)));
            int nameLen = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(rowPos + 20, 4)));
            // nameLen includes trailing NUL
            int utf8Len = nameLen > 0 && data[stringsOffset + nameOff + nameLen - 1] == 0 ? nameLen - 1 : nameLen;
            string name = Encoding.UTF8.GetString(data, stringsOffset + nameOff, utf8Len);
            exact[name] = (offset, size);
            nocase.TryAdd(name, (offset, size));
        }

        return (exact, nocase);
    }

    private static (Dictionary<string, (long, int)>, Dictionary<string, (long, int)>) LoadJsonIndex(string path)
    {
        byte[] bytes = File.ReadAllBytes(path);
        var reader = new Utf8JsonReader(bytes);
        var exact = new Dictionary<string, (long, int)>(65536, StringComparer.Ordinal);
        var nocase = new Dictionary<string, (long, int)>(65536, StringComparer.OrdinalIgnoreCase);

        bool inFiles = false;
        while (reader.Read()) {
            if (!inFiles) {
                if (reader.TokenType == JsonTokenType.PropertyName && reader.ValueTextEquals("files")) {
                    reader.Read(); // StartArray
                    inFiles = true;
                }
                continue;
            }

            if (reader.TokenType == JsonTokenType.EndArray) break;
            if (reader.TokenType != JsonTokenType.StartObject) continue;

            string? fpath = null;
            long foff = 0;
            int fsize = 0;
            while (reader.Read() && reader.TokenType != JsonTokenType.EndObject) {
                if (reader.TokenType != JsonTokenType.PropertyName) continue;
                if (reader.ValueTextEquals("path")) { reader.Read(); fpath = reader.GetString(); }
                else if (reader.ValueTextEquals("offset")) { reader.Read(); foff = reader.GetInt64(); }
                else if (reader.ValueTextEquals("size")) { reader.Read(); fsize = reader.GetInt32(); }
                else { reader.Read(); reader.Skip(); }
            }

            if (fpath is not null) {
                exact[fpath] = (foff, fsize);
                nocase.TryAdd(fpath, (foff, fsize));
            }
        }

        return (exact, nocase);
    }
}
