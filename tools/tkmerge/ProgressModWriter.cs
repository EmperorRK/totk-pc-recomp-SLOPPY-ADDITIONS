using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;
using TkSharp.Core;

namespace TotkTkMerge;

/// <summary>
/// Writes flat merged romfs output while skipping combined exefs/cheats (which are extracted per-mod
/// with Switch-only plugin filtering). Emits throttled NDJSON progress events to stdout.
/// </summary>
public sealed class ProgressModWriter : ITkModWriter
{
    private readonly string _outputRoot;
    private readonly TextWriter _jsonOut;
    private readonly bool _jsonProgress;
    private readonly long _totalItems;
    private readonly long _totalBytes;
    private readonly object _emitLock = new();
    private readonly ConcurrentDictionary<string, byte> _createdDirs = new(StringComparer.OrdinalIgnoreCase);

    private string _relativeRootFolder = string.Empty;
    private long _doneItems;
    private long _doneBytes;
    private long _lastEmitTicks;
    private string _lastFile = string.Empty;

    public long WrittenFiles => Interlocked.Read(ref _doneItems);
    public long WrittenBytes => Interlocked.Read(ref _doneBytes);

    public ProgressModWriter(string outputRoot, TextWriter jsonOut, bool jsonProgress, long totalItems, long totalBytes)
    {
        _outputRoot = Path.GetFullPath(outputRoot);
        _jsonOut = jsonOut;
        _jsonProgress = jsonProgress;
        _totalItems = totalItems;
        _totalBytes = totalBytes;
    }

    public void SetRelativeFolder(string rootFolder)
    {
        _relativeRootFolder = rootFolder;
    }

    public Stream OpenWrite(string filePath)
    {
        string norm = filePath.Replace('\\', '/').TrimStart('/');

        // ExeFS, cheats, and ips are extracted per-mod separately so per-mod status and plugin filtering stay intact.
        if (norm.StartsWith("exefs/", StringComparison.OrdinalIgnoreCase)
            || norm.StartsWith("cheats/", StringComparison.OrdinalIgnoreCase)) {
            return Stream.Null;
        }

        string combined = string.IsNullOrEmpty(_relativeRootFolder)
            ? Path.Combine(_outputRoot, norm.Replace('/', Path.DirectorySeparatorChar))
            : Path.Combine(_outputRoot, _relativeRootFolder, norm.Replace('/', Path.DirectorySeparatorChar));

        string target = ToLongPath(combined);
        if (Path.GetDirectoryName(target) is { } dir && !_createdDirs.ContainsKey(dir)) {
            Directory.CreateDirectory(dir);
            _createdDirs.TryAdd(dir, 0);
        }

        var fs = new FileStream(target, FileMode.Create, FileAccess.Write, FileShare.None, 65536);
        return new CountingWriteStream(fs, norm, this);
    }

    internal void OnFileCompleted(string relPath, long bytes)
    {
        long items = Interlocked.Increment(ref _doneItems);
        long totalBytes = Interlocked.Add(ref _doneBytes, bytes);
        Volatile.Write(ref _lastFile, relPath);

        if (!_jsonProgress) return;
        long now = Environment.TickCount64;
        long prev = Interlocked.Read(ref _lastEmitTicks);
        if (now - prev < 250) return;
        if (Interlocked.CompareExchange(ref _lastEmitTicks, now, prev) != prev) return;

        EmitProgress("merge", items, _totalItems, totalBytes, _totalBytes, relPath);
    }

    public void EmitProgress(string phase, long doneItems, long totalItems, long doneBytes, long totalBytes, string current)
    {
        if (!_jsonProgress) return;
        lock (_emitLock) {
            using var ms = new MemoryStream(256);
            using (var w = new Utf8JsonWriter(ms)) {
                w.WriteStartObject();
                w.WriteString("type", "progress");
                w.WriteString("phase", phase);
                w.WriteNumber("done_items", doneItems);
                w.WriteNumber("total_items", totalItems);
                w.WriteNumber("done_bytes", doneBytes);
                w.WriteNumber("total_bytes", totalBytes);
                w.WriteString("current", current);
                w.WriteEndObject();
            }
            _jsonOut.WriteLine(Encoding.UTF8.GetString(ms.GetBuffer(), 0, (int)ms.Length));
            _jsonOut.Flush();
        }
    }

    public static string ToLongPath(string path)
    {
        if (!OperatingSystem.IsWindows()) return path;
        string full = Path.GetFullPath(path);
        if (full.StartsWith(@"\\?\", StringComparison.Ordinal)) return full;
        if (full.StartsWith(@"\\", StringComparison.Ordinal)) return @"\\?\UNC\" + full[2..];
        return @"\\?\" + full;
    }

    private sealed class CountingWriteStream(FileStream inner, string relPath, ProgressModWriter owner) : Stream
    {
        private long _written;
        private bool _disposed;

        public override bool CanRead => false;
        public override bool CanSeek => inner.CanSeek;
        public override bool CanWrite => true;
        public override long Length => inner.Length;
        public override long Position { get => inner.Position; set => inner.Position = value; }

        public override void Write(byte[] buffer, int offset, int count)
        {
            inner.Write(buffer, offset, count);
            _written += count;
        }

        public override void Write(ReadOnlySpan<byte> buffer)
        {
            inner.Write(buffer);
            _written += buffer.Length;
        }

        public override void Flush() => inner.Flush();
        public override int Read(byte[] buffer, int offset, int count) => throw new NotSupportedException();
        public override long Seek(long offset, SeekOrigin origin) => inner.Seek(offset, origin);
        public override void SetLength(long value) => inner.SetLength(value);

        protected override void Dispose(bool disposing)
        {
            if (!_disposed) {
                _disposed = true;
                if (disposing) inner.Dispose();
                owner.OnFileCompleted(relPath, _written);
            }
            base.Dispose(disposing);
        }
    }
}
