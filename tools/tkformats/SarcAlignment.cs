using System.Buffers.Binary;

namespace SarcLibrary;

/// <summary>
/// On which boundary a file inside an archive starts: shader and model containers are used where they lie in memory and
/// need the most, light and environment settings (AAMP) a little. Textures (BNTX), shaders (BNSH) and
/// other files with the console's common header say themselves what they need.
/// </summary>
internal static class SarcAlignment
{
    public static int Of(string name, ReadOnlySpan<byte> data) => Math.Max(OfExtension(name), OfHeader(data));

    /// <summary>
    /// The common header: eight bytes of signature, the version, a byte order mark, the boundary as a power of two at byte
    /// 14, and the file's own size at byte 28.
    /// </summary>
    private static int OfHeader(ReadOnlySpan<byte> data)
        => data.Length >= 0x20 && data[0xC] == 0xFF && data[0xD] == 0xFE && data[0xE] < 16
           && BinaryPrimitives.ReadInt32LittleEndian(data[0x1C..]) == data.Length
            ? 1 << data[0xE]
            : 1;

    private static int OfExtension(string name) => Path.GetExtension(name) switch {
        ".genvres" or ".bofx" or ".gtx" => 0x2000,
        ".bfres" or ".sharc" or ".sharcb" or ".bffnt" => 0x1000,
        ".byml" or ".baglmf" => 0x80,
        ".baglatex" or ".baglblm" or ".baglccr" or ".baglclwd" or ".baglcube" or ".bagldof" or ".baglenv" or ".baglenvset"
            or ".baglfila" or ".bagllmap" or ".baglshpp" or ".bglght" or ".bgsdw" => 8,
        _ => 4
    };
}
