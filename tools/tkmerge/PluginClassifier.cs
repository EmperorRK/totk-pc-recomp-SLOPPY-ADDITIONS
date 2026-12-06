using System.Buffers.Binary;
using System.Text;

namespace TotkTkMerge;

/// <summary>
/// Classifies Switch NSO exlaunch plugins (exefs/subsdk*) by inspecting decompressed NSO sections.
/// Matches the reviewed ZGW heuristic: check ZGW first (ZGW binaries reference "UltraCam" strings),
/// then UltraCam, then WiiXLaunch/wxlm.
/// </summary>
public static class PluginClassifier
{
    public enum PluginKind
    {
        Unknown,
        Zgw,
        UltraCam,
        WiiXLaunch
    }

    public static bool IsSwitchOnly(PluginKind kind)
        => kind is PluginKind.UltraCam or PluginKind.WiiXLaunch;

    public static PluginKind Classify(ReadOnlySpan<byte> nsoBytes)
    {
        var image = TryDecompressNso(nsoBytes) ?? nsoBytes.ToArray();
        ReadOnlySpan<byte> span = image;

        // Check ZGW first because ZGW contains "UltraCam" strings internally.
        if (ContainsAscii(span, "ZGW_Exefs"u8) || ContainsAscii(span, "ZGW Exefs"u8) || ContainsAscii(span, "ZGW"u8) && ContainsAscii(span, "ZELDAISCUTE"u8)) {
            return PluginKind.Zgw;
        }
        if (ContainsAscii(span, "UltraCam"u8)) {
            return PluginKind.UltraCam;
        }
        if (ContainsAscii(span, "WiiXLaunch"u8) || ContainsAscii(span, "wiixlaunch"u8) || ContainsAscii(span, "wxlm"u8)) {
            return PluginKind.WiiXLaunch;
        }
        return PluginKind.Unknown;
    }

    private static bool ContainsAscii(ReadOnlySpan<byte> haystack, ReadOnlySpan<byte> needle)
        => haystack.IndexOf(needle) >= 0;

    /// <summary>
    /// Decompresses NSO0 text/rodata/data sections (supports LZ4-compressed segments per NSO flags bits 0..2).
    /// </summary>
    private static byte[]? TryDecompressNso(ReadOnlySpan<byte> data)
    {
        if (data.Length < 0x100 || Encoding.ASCII.GetString(data[..4]) != "NSO0") {
            return null;
        }

        uint flags = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(0x0C, 4));
        using var ms = new MemoryStream(data.Length * 2);

        // Segment headers: text @ 0x10 (size @ 0x60), ro @ 0x20 (size @ 0x64), data @ 0x30 (size @ 0x68)
        int[] headerOffsets = [0x10, 0x20, 0x30];
        int[] compSizeOffsets = [0x60, 0x64, 0x68];

        for (int i = 0; i < 3; i++) {
            int fileOff = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(headerOffsets[i], 4)));
            int decompSize = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(headerOffsets[i] + 8, 4)));
            int compSize = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(compSizeOffsets[i], 4)));

            if (decompSize <= 0 || compSize <= 0 || fileOff < 0 || fileOff + compSize > data.Length) {
                continue;
            }

            var src = data.Slice(fileOff, compSize);
            bool compressed = (flags & (1u << i)) != 0;
            if (!compressed) {
                ms.Write(src);
            } else {
                var dst = new byte[decompSize];
                if (Lz4BlockDecompress(src, dst) > 0) {
                    ms.Write(dst);
                }
            }
        }

        return ms.ToArray();
    }

    private static int Lz4BlockDecompress(ReadOnlySpan<byte> src, Span<byte> dst)
    {
        int s = 0, d = 0;
        while (s < src.Length) {
            byte token = src[s++];
            int litLen = token >> 4;
            if (litLen == 15) {
                byte b;
                do {
                    if (s >= src.Length) return -1;
                    b = src[s++];
                    litLen += b;
                } while (b == 255);
            }
            if (s + litLen > src.Length || d + litLen > dst.Length) return -1;
            src.Slice(s, litLen).CopyTo(dst.Slice(d, litLen));
            s += litLen;
            d += litLen;

            if (s >= src.Length) break;
            if (s + 2 > src.Length) return -1;
            int offset = src[s] | (src[s + 1] << 8);
            s += 2;
            if (offset <= 0 || offset > d) return -1;

            int matchLen = (token & 0x0F) + 4;
            if ((token & 0x0F) == 15) {
                byte b;
                do {
                    if (s >= src.Length) return -1;
                    b = src[s++];
                    matchLen += b;
                } while (b == 255);
            }
            if (d + matchLen > dst.Length) return -1;

            for (int i = 0; i < matchLen; i++) {
                dst[d] = dst[d - offset];
                d++;
            }
        }
        return d;
    }
}
