using System.IO.Compression;
using Revrs.Extensions;
using TkSharp.Core;
using TkSharp.Core.IO.Serialization;
using TkSharp.Core.Models;
using static TkSharp.Core.IO.Serialization.TkBinaryWriter;

namespace TotkTkMerge;

/// <summary>
/// Zero-extract reader for .tkcl (TKMP + embedded ZIP) archives.
/// Parses TkMod metadata directly from the TKMP header and serves ZIP entries thread-safely
/// via ThreadLocal&lt;ZipArchive&gt; without unpacking 44k files to disk first.
/// </summary>
public sealed class TkclPackage : IDisposable
{
    public string FilePath { get; }
    public TkMod Mod { get; }
    public long ZipOffset { get; }
    public IReadOnlyDictionary<string, ZipEntryMeta> Entries => _entries;

    private readonly Dictionary<string, ZipEntryMeta> _entries;
    private readonly Dictionary<string, string> _exactLookup;
    private readonly Dictionary<string, string> _romfsLogicalLookup;
    private readonly ThreadLocal<ZipHandle> _threadZip;

    public readonly record struct ZipEntryMeta(string RawKey, long CompressedLength, long Length);

    private sealed class ZipHandle : IDisposable
    {
        public readonly FileStream FileStream;
        public readonly SubReadStream SubStream;
        public readonly ZipArchive Archive;

        public ZipHandle(string path, long zipOffset)
        {
            FileStream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 65536, FileOptions.RandomAccess);
            SubStream = new SubReadStream(FileStream, zipOffset);
            Archive = new ZipArchive(SubStream, ZipArchiveMode.Read, leaveOpen: false);
        }

        public void Dispose()
        {
            Archive.Dispose();
            SubStream.Dispose();
            FileStream.Dispose();
        }
    }

    private TkclPackage(
        string filePath,
        TkMod mod,
        long zipOffset,
        Dictionary<string, ZipEntryMeta> entries,
        Dictionary<string, string> exactLookup,
        Dictionary<string, string> romfsLogicalLookup)
    {
        FilePath = filePath;
        Mod = mod;
        ZipOffset = zipOffset;
        _entries = entries;
        _exactLookup = exactLookup;
        _romfsLogicalLookup = romfsLogicalLookup;
        _threadZip = new ThreadLocal<ZipHandle>(() => new ZipHandle(filePath, zipOffset), trackAllValues: true);
    }

    public static TkclPackage Open(string path)
    {
        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 65536);
        uint magic = fs.Read<uint>();
        if (magic != TKPK_MAGIC) {
            throw new InvalidDataException($"'{path}' is not a valid .tkcl package (bad magic 0x{magic:X8}).");
        }

        uint version = fs.Read<uint>();
        if (version != TKPK_VERSION) {
            throw new InvalidDataException($"'{path}' uses unsupported TKMP version {version} (expected {TKPK_VERSION}).");
        }

        var provider = new LazyTkclProvider();
        var ctx = new TkModContext();
        TkMod mod = TkBinaryReader.ReadTkMod(ctx, fs, provider);
        long zipOffset = fs.Position;

        // Read central directory once to build fast normalized lookup tables. TKMM writes the zip's offsets from the
        // end of the header (ZGW's archive); TkSharp's TkProject.Package writes them from the start of the file, as it
        // compiles the zip into the stream that already holds the header. A zip read from the header's end that does
        // not open is read again from the file's start.
        ZipArchive zip;
        try {
            zip = new ZipArchive(new SubReadStream(fs, zipOffset), ZipArchiveMode.Read, leaveOpen: true);
            _ = zip.Entries;
        }
        catch (InvalidDataException) {
            zipOffset = 0;
            zip = new ZipArchive(new SubReadStream(fs, 0), ZipArchiveMode.Read, leaveOpen: true);
        }
        using var zipOwner = zip;

        var entries = new Dictionary<string, ZipEntryMeta>(zip.Entries.Count, StringComparer.OrdinalIgnoreCase);
        var exactLookup = new Dictionary<string, string>(zip.Entries.Count, StringComparer.OrdinalIgnoreCase);
        var romfsLogicalLookup = new Dictionary<string, string>(zip.Entries.Count, StringComparer.OrdinalIgnoreCase);

        foreach (var e in zip.Entries) {
            if (string.IsNullOrEmpty(e.Name)) continue; // skip directory entries
            string norm = e.FullName.Replace('\\', '/').TrimStart('/');
            entries[norm] = new ZipEntryMeta(e.FullName, e.CompressedLength, e.Length);
            exactLookup.TryAdd(norm, e.FullName);

            // Index romfs bucket-stripped logical paths for both root ("romfs/TKMM001/...") and options ("<optId>/romfs/TKMM001/...")
            int romfsIdx = norm.IndexOf("romfs/", StringComparison.OrdinalIgnoreCase);
            if (romfsIdx == 0 || (romfsIdx > 0 && norm[romfsIdx - 1] == '/')) {
                string prefix = norm[..romfsIdx];
                string underRomfs = norm[(romfsIdx + 6)..];
                string stripped = StripBucketPrefixes(underRomfs);
                if (stripped.Length != underRomfs.Length) {
                    romfsLogicalLookup.TryAdd($"{prefix}romfs/{stripped}", e.FullName);
                }
            }
        }

        var pkg = new TkclPackage(path, mod, zipOffset, entries, exactLookup, romfsLogicalLookup);
        provider.Bind(pkg, ctx.Id.ToString());
        return pkg;
    }

    public Stream OpenEntryStream(string prefix, string relativeFilePath)
    {
        if (!TryResolveRawKey(prefix, relativeFilePath, out var rawKey)) {
            throw new FileNotFoundException($"Entry '{prefix}{relativeFilePath}' not found in '{FilePath}'.");
        }

        var handle = _threadZip.Value!;
        var entry = handle.Archive.GetEntry(rawKey)
            ?? throw new FileNotFoundException($"Zip entry '{rawKey}' missing in '{FilePath}'.");

        // Materialize into a MemoryStream so .Length and simultaneous open streams on the same thread always work.
        int size = checked((int)entry.Length);
        byte[] buf = new byte[size];
        using (var zs = entry.Open()) {
            zs.ReadExactly(buf, 0, size);
        }
        return new MemoryStream(buf, 0, size, writable: false, publiclyVisible: true);
    }

    public bool EntryExists(string prefix, string relativeFilePath)
        => TryResolveRawKey(prefix, relativeFilePath, out _);

    private bool TryResolveRawKey(string prefix, string relativeFilePath, out string rawKey)
    {
        string norm = relativeFilePath.Replace('\\', '/').TrimStart('/');
        string full = string.IsNullOrEmpty(prefix) ? norm : $"{prefix}{norm}";

        if (_exactLookup.TryGetValue(full, out rawKey!)) return true;
        if (_romfsLogicalLookup.TryGetValue(full, out rawKey!)) return true;

        // Also handle callers passing already-bucketed or stripped romfs paths
        int romfsIdx = full.IndexOf("romfs/", StringComparison.OrdinalIgnoreCase);
        if (romfsIdx == 0 || (romfsIdx > 0 && full[romfsIdx - 1] == '/')) {
            string pfx = full[..romfsIdx];
            string under = full[(romfsIdx + 6)..];
            string stripped = StripBucketPrefixes(under);
            string candidate = $"{pfx}romfs/{stripped}";
            if (_exactLookup.TryGetValue(candidate, out rawKey!) || _romfsLogicalLookup.TryGetValue(candidate, out rawKey!)) {
                return true;
            }
        }

        rawKey = string.Empty;
        return false;
    }

    private static string StripBucketPrefixes(string path)
    {
        while (path.StartsWith("TKMM", StringComparison.OrdinalIgnoreCase)) {
            int i = 4;
            while (i < path.Length && char.IsDigit(path[i])) i++;
            if (i == 4 || i >= path.Length || path[i] != '/') break;
            path = path[(i + 1)..];
        }
        return path;
    }

    public void Dispose()
    {
        if (_threadZip.IsValueCreated || _threadZip.Values.Count > 0) {
            foreach (var h in _threadZip.Values) {
                h.Dispose();
            }
        }
        _threadZip.Dispose();
    }

    private sealed class LazyTkclProvider : ITkSystemProvider
    {
        private readonly List<ZipSystemSource> _sources = [];

        public ITkModWriter GetSystemWriter(TkModContext context, bool enableRomfsBucketing = true)
            => throw new NotSupportedException("Read-only .tkcl provider.");

        public ITkSystemSource GetSystemSource(string relativeFolderPath)
        {
            var src = new ZipSystemSource(relativeFolderPath);
            _sources.Add(src);
            return src;
        }

        public void Bind(TkclPackage pkg, string modIdStr)
        {
            foreach (var src in _sources) {
                src.Bind(pkg, modIdStr);
            }
        }
    }

    private sealed class ZipSystemSource(string rawRelativeFolderPath) : ITkSystemSource
    {
        private TkclPackage? _pkg;
        private string _prefix = string.Empty;

        public void Bind(TkclPackage pkg, string modIdStr)
        {
            _pkg = pkg;
            string norm = rawRelativeFolderPath.Replace('\\', '/').Trim('/');
            if (string.Equals(norm, modIdStr, StringComparison.OrdinalIgnoreCase)) {
                _prefix = string.Empty;
            } else if (norm.StartsWith(modIdStr + "/", StringComparison.OrdinalIgnoreCase)) {
                _prefix = norm[(modIdStr.Length + 1)..] + "/";
            } else if (!string.IsNullOrEmpty(norm)) {
                _prefix = norm + "/";
            } else {
                _prefix = string.Empty;
            }
        }

        public Stream OpenRead(string relativeFilePath)
            => (_pkg ?? throw new InvalidOperationException("Source not bound.")).OpenEntryStream(_prefix, relativeFilePath);

        public bool Exists(string relativeFilePath)
            => (_pkg ?? throw new InvalidOperationException("Source not bound.")).EntryExists(_prefix, relativeFilePath);

        public ITkSystemSource GetRelative(string relativeSourcePath)
        {
            var next = new ZipSystemSource(string.IsNullOrEmpty(_prefix)
                ? relativeSourcePath
                : $"{_prefix}{relativeSourcePath.Replace('\\', '/').TrimStart('/')}");
            if (_pkg is not null) next.Bind(_pkg, string.Empty);
            return next;
        }
    }

    /// <summary>
    /// Seekable read-only window over an underlying Stream starting at baseOffset.
    /// </summary>
    private sealed class SubReadStream(Stream inner, long baseOffset) : Stream
    {
        private long _pos;
        private readonly long _length = inner.Length - baseOffset;

        public override bool CanRead => true;
        public override bool CanSeek => true;
        public override bool CanWrite => false;
        public override long Length => _length;
        public override long Position
        {
            get => _pos;
            set => Seek(value, SeekOrigin.Begin);
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            inner.Position = baseOffset + _pos;
            int max = (int)Math.Min(count, _length - _pos);
            if (max <= 0) return 0;
            int n = inner.Read(buffer, offset, max);
            _pos += n;
            return n;
        }

        public override long Seek(long offset, SeekOrigin origin)
        {
            long target = origin switch {
                SeekOrigin.Begin => offset,
                SeekOrigin.Current => _pos + offset,
                SeekOrigin.End => _length + offset,
                _ => throw new ArgumentOutOfRangeException(nameof(origin))
            };
            if (target < 0 || target > _length) throw new ArgumentOutOfRangeException(nameof(offset));
            _pos = target;
            return _pos;
        }

        public override void Flush() { }
        public override void SetLength(long value) => throw new NotSupportedException();
        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    }
}
