# Reads and writes Electron asar archives, and updates the archive hash an Electron exe checks at start.
#
# An asar archive is a little-endian header followed by the file data:
#   uint32 4 | uint32 header size | uint32 header payload size | uint32 JSON length | JSON | padding to 4 bytes
# and the data starts 8 + header size bytes into the file. The JSON is a tree of {"files": {name: entry}} where a file
# entry holds its size, its offset into the data as a decimal string and, for Electron's integrity check, the SHA256 of
# the whole file plus one SHA256 per 4 MiB block. When the exe's EmbeddedAsarIntegrityValidation fuse is on, Electron
# also compares the SHA256 of the header JSON with the value stored in the exe, so a rebuilt archive needs that value
# replaced (Set-ExeAsarIntegrity).

$script:AsarBlockSize = 4194304
Add-Type -AssemblyName System.Web.Extensions

function Get-Sha256Hex {
    param([byte[]] $Bytes, [int] $Offset = 0, [int] $Count = -1)
    if ($Count -lt 0) { $Count = $Bytes.Length - $Offset }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { return (-join ($sha.ComputeHash($Bytes, $Offset, $Count) | ForEach-Object { $_.ToString('x2') })) }
    finally { $sha.Dispose() }
}

function Get-AsarIntegrity {
    # The integrity block Electron expects for one file's bytes.
    param([byte[]] $Bytes)
    $blocks = New-Object System.Collections.Generic.List[string]
    for ($at = 0; $at -lt $Bytes.Length -or ($at -eq 0 -and $Bytes.Length -eq 0); $at += $script:AsarBlockSize) {
        $blocks.Add((Get-Sha256Hex -Bytes $Bytes -Offset $at -Count ([Math]::Min($script:AsarBlockSize, $Bytes.Length - $at))))
        if ($Bytes.Length -eq 0) { break }
    }
    return [ordered]@{ algorithm = 'SHA256'; hash = (Get-Sha256Hex -Bytes $Bytes); blockSize = $script:AsarBlockSize; blocks = $blocks.ToArray() }
}

function Read-AsarIndex {
    # Every file in the archive: an ordered map from "/dir/name" to its header entry, plus where the data starts.
    param([Parameter(Mandatory = $true)][string] $Path)
    $fs = [IO.File]::OpenRead($Path)
    try {
        $reader = New-Object IO.BinaryReader($fs)
        $null = $reader.ReadUInt32()
        $headerSize = $reader.ReadUInt32()
        $null = $reader.ReadUInt32()
        $jsonLength = $reader.ReadUInt32()
        $jsonBytes = $reader.ReadBytes([int] $jsonLength)
    }
    finally { $fs.Dispose() }
    $serializer = New-Object System.Web.Script.Serialization.JavaScriptSerializer
    $serializer.MaxJsonLength = [int]::MaxValue
    $root = $serializer.DeserializeObject([Text.Encoding]::UTF8.GetString($jsonBytes))
    $files = [ordered]@{}
    # Depth-first in header order, so a rebuilt archive keeps the original order.
    function Add-Node($prefix, $node) {
        foreach ($name in $node['files'].Keys) {
            $entry = $node['files'][$name]
            $path = "$prefix/$name"
            if ($entry.ContainsKey('files')) { Add-Node $path $entry }
            elseif ($entry.ContainsKey('link')) { throw "The archive holds a link ($path); this tool does not handle links." }
            elseif ($entry.ContainsKey('unpacked') -and $entry['unpacked']) { throw "The archive holds an unpacked file ($path); this tool does not handle those." }
            else { $files[$path] = $entry }
        }
    }
    Add-Node '' $root
    return [pscustomobject]@{
        Path = $Path
        DataOffset = 8 + [int64] $headerSize
        HeaderSha256 = (Get-Sha256Hex -Bytes $jsonBytes)
        Files = $files
    }
}

function Read-AsarFile {
    param([Parameter(Mandatory = $true)] $Index, [Parameter(Mandatory = $true)][string] $FilePath)
    $entry = $Index.Files[$FilePath]
    if ($null -eq $entry) { throw "The archive has no file $FilePath." }
    $fs = [IO.File]::OpenRead($Index.Path)
    try {
        $fs.Position = $Index.DataOffset + [int64] $entry['offset']
        $buffer = New-Object byte[] ([int] $entry['size'])
        $read = 0
        while ($read -lt $buffer.Length) {
            $n = $fs.Read($buffer, $read, $buffer.Length - $read)
            if ($n -le 0) { throw "The archive ends inside $FilePath." }
            $read += $n
        }
        return ,$buffer
    }
    finally { $fs.Dispose() }
}

function ConvertTo-JsonString {
    param([string] $Text)
    $sb = New-Object Text.StringBuilder ($Text.Length + 2)
    [void] $sb.Append('"')
    foreach ($ch in $Text.ToCharArray()) {
        switch ($ch) {
            '"' { [void] $sb.Append('\"') }
            '\' { [void] $sb.Append('\\') }
            default {
                if ([int] $ch -lt 0x20) { [void] $sb.Append(('\u{0:x4}' -f [int] $ch)) } else { [void] $sb.Append($ch) }
            }
        }
    }
    [void] $sb.Append('"')
    return $sb.ToString()
}

function Write-AsarHeaderNode {
    param([Text.StringBuilder] $Sb, $Node)
    [void] $Sb.Append('{"files":{')
    $first = $true
    foreach ($name in $Node.Keys) {
        if (-not $first) { [void] $Sb.Append(',') }
        $first = $false
        [void] $Sb.Append((ConvertTo-JsonString $name)).Append(':')
        $child = $Node[$name]
        if ($child -is [System.Collections.Specialized.OrderedDictionary] -and -not $child.Contains('__file')) {
            Write-AsarHeaderNode -Sb $Sb -Node $child
        }
        else {
            $f = $child['__file']
            [void] $Sb.Append('{"size":').Append($f.Size)
            if ($f.Executable) { [void] $Sb.Append(',"executable":true') }
            [void] $Sb.Append(',"offset":"').Append($f.Offset).Append('"')
            $i = $f.Integrity
            [void] $Sb.Append(',"integrity":{"algorithm":"SHA256","hash":"').Append($i['hash'])
            [void] $Sb.Append('","blockSize":').Append($i['blockSize']).Append(',"blocks":[')
            [void] $Sb.Append((($i['blocks'] | ForEach-Object { '"' + $_ + '"' }) -join ','))
            [void] $Sb.Append(']}}')
        }
    }
    [void] $Sb.Append('}}')
}

function Write-Asar {
    # Writes an archive from a list of entries in order. Each entry is a hashtable with Path ("/dir/name") and one of
    # Bytes (new content), FilePath (a file on disk, read when it is needed) or FromIndex + FromPath (copied unchanged
    # from another archive, keeping its integrity).
    # Returns the SHA256 of the new header JSON, the value the exe must carry.
    param([Parameter(Mandatory = $true)][string] $OutPath, [Parameter(Mandatory = $true)] $Entries)
    $tree = [ordered]@{}
    $offset = [int64] 0
    $plan = New-Object System.Collections.Generic.List[object]
    foreach ($e in $Entries) {
        if ($e.ContainsKey('Bytes')) {
            $size = [int64] $e.Bytes.Length
            $integrity = Get-AsarIntegrity -Bytes $e.Bytes
            $executable = $false
        }
        elseif ($e.ContainsKey('FilePath')) {
            $bytes = [IO.File]::ReadAllBytes($e.FilePath)
            $size = [int64] $bytes.Length
            $integrity = Get-AsarIntegrity -Bytes $bytes
            $executable = $false
        }
        else {
            $src = $e.FromIndex.Files[$e.FromPath]
            $size = [int64] $src['size']
            $integrity = $src['integrity']
            if ($null -eq $integrity) { $integrity = Get-AsarIntegrity -Bytes (Read-AsarFile -Index $e.FromIndex -FilePath $e.FromPath) }
            $executable = [bool] ($src.ContainsKey('executable') -and $src['executable'])
        }
        $parts = $e.Path.TrimStart('/').Split('/')
        $node = $tree
        for ($k = 0; $k -lt $parts.Length - 1; $k++) {
            if (-not $node.Contains($parts[$k])) { $node[$parts[$k]] = [ordered]@{} }
            $node = $node[$parts[$k]]
        }
        $node[$parts[-1]] = [ordered]@{ '__file' = [pscustomobject]@{ Size = $size; Offset = $offset; Integrity = $integrity; Executable = $executable } }
        $plan.Add($e)
        $offset += $size
    }
    $sb = New-Object Text.StringBuilder
    Write-AsarHeaderNode -Sb $sb -Node $tree
    $json = [Text.Encoding]::UTF8.GetBytes($sb.ToString())
    $pad = (4 - ($json.Length % 4)) % 4
    $payloadSize = 4 + $json.Length + $pad
    $headerSize = 4 + $payloadSize

    $out = [IO.File]::Create($OutPath)
    $sources = @{}
    try {
        $w = New-Object IO.BinaryWriter($out)
        $w.Write([uint32] 4); $w.Write([uint32] $headerSize); $w.Write([uint32] $payloadSize); $w.Write([uint32] $json.Length)
        $w.Write($json); if ($pad) { $w.Write((New-Object byte[] $pad)) }
        $copyBuffer = New-Object byte[] 1048576
        foreach ($e in $plan) {
            if ($e.ContainsKey('Bytes')) { $w.Write($e.Bytes); continue }
            if ($e.ContainsKey('FilePath')) { $w.Write([IO.File]::ReadAllBytes($e.FilePath)); continue }
            $idx = $e.FromIndex
            if (-not $sources.ContainsKey($idx.Path)) { $sources[$idx.Path] = [IO.File]::OpenRead($idx.Path) }
            $in = $sources[$idx.Path]
            $src = $idx.Files[$e.FromPath]
            $in.Position = $idx.DataOffset + [int64] $src['offset']
            $left = [int64] $src['size']
            while ($left -gt 0) {
                $n = $in.Read($copyBuffer, 0, [int] [Math]::Min($copyBuffer.Length, $left))
                if ($n -le 0) { throw "The source archive ends inside $($e.FromPath)." }
                $w.Write($copyBuffer, 0, $n)
                $left -= $n
            }
        }
        $w.Flush()
    }
    finally {
        $out.Dispose()
        foreach ($s in $sources.Values) { $s.Dispose() }
    }
    return (Get-Sha256Hex -Bytes $json)
}

function Set-ExeAsarIntegrity {
    # Replaces the app.asar header hash Electron keeps in the exe's INTEGRITY resource. The value has a fixed length
    # (64 hex digits), so it is overwritten in place.
    param([Parameter(Mandatory = $true)][string] $ExePath, [Parameter(Mandatory = $true)][string] $OldHex, [Parameter(Mandatory = $true)][string] $NewHex)
    $bytes = [IO.File]::ReadAllBytes($ExePath)
    $needle = [Text.Encoding]::ASCII.GetBytes('"file":"resources\\app.asar","alg":"SHA256","value":"' + $OldHex + '"')
    # Latin-1 maps each byte to one char, so string offsets are byte offsets.
    $text = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
    $needleText = [Text.Encoding]::ASCII.GetString($needle)
    $at = $text.IndexOf($needleText, [StringComparison]::Ordinal)
    if ($at -lt 0) { throw 'The exe does not hold the expected app.asar hash; is it the stock ZGW 1.0.8 portable?' }
    if ($text.IndexOf($needleText, $at + 1, [StringComparison]::Ordinal) -ge 0) {
        throw 'The exe holds the app.asar hash twice; refusing to guess which one Electron reads.'
    }
    $text = $null
    $valueAt = $at + $needle.Length - 1 - 64
    $newBytes = [Text.Encoding]::ASCII.GetBytes($NewHex)
    [Array]::Copy($newBytes, 0, $bytes, $valueAt, 64)
    [IO.File]::WriteAllBytes($ExePath, $bytes)
}
