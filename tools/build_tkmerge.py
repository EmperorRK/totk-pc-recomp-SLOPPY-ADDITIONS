"""Build the native .tkcl mod merger helper: build/tkmerge/totk_tkmerge[.exe] (TKMM-Team/TkSharp, MIT, NativeAOT).

Reads the pinned TkSharp checkout in refs/TkSharp (tools/fetch_refs.sh), publishes tools/tkmerge/totk_tkmerge.csproj
with .NET 10 NativeAOT (win-x64 on Windows, linux-x64 on Linux), and writes totk_tkmerge.id beside the executable:
a SHA-256 identity over this script, tools/tkmerge/*, tools/tkformats/*, and the pinned TkSharp commit.

TkSharp's project files ask for the packages SarcLibrary, Tkmm.BymlLibrary and MessageStudio, which are AGPL-3.0;
tools/tkformats/own_formats.targets puts our own archive, data and message code (tools/tkformats) in their place, and the
build fails if one of the three is resolved after all.

    python tools/build_tkmerge.py [--out DIR] [--id-only] [--llvm DIR --sysroot DIR]

--llvm and --sysroot (Linux) link with that LLVM's clang and lld against the sysroot's glibc instead of the host's, as
tools/build_xlate.py does: tools/make_release_linux.py passes the Steam Runtime sniper SDK so the helper runs on SteamOS
and on every distribution its other binaries run on.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TKMERGE = ROOT / "tools" / "tkmerge"
FORMATS = ROOT / "tools" / "tkformats"
TKSHARP = ROOT / "refs" / "TkSharp"
BUILD = ROOT / "build" / "tkmerge"
WIN = os.name == "nt"
EXE = "totk_tkmerge.exe" if WIN else "totk_tkmerge"
RID = "win-x64" if WIN else "linux-x64"
VSWHERE_DIR = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio" / "Installer"


def tksharp_pin() -> str:
    """The TkSharp commit pinned in tools/fetch_refs.sh."""
    for line in (ROOT / "tools" / "fetch_refs.sh").read_text(encoding="utf-8").splitlines():
        f = line.split()
        if len(f) >= 4 and f[:2] == ["fetch", "TkSharp"]:
            return f[3]
    sys.exit("tools/fetch_refs.sh pins no TkSharp commit")


def compute_id(pin: str) -> str:
    h = hashlib.sha256()
    h.update(f"tksharp:{pin}\n".encode())
    h.update(Path(__file__).read_bytes())
    for folder in (TKMERGE, FORMATS):
        for p in sorted(folder.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(folder)
            if rel.parts[0] in ("bin", "obj"):
                continue
            h.update(rel.as_posix().encode() + b"\0")
            h.update(p.read_bytes())
    return h.hexdigest()


# Packages that must not be in the merger, in lower case: their licence would cover all of it.
UNWANTED = ("sarclibrary", "tkmm.bymllibrary", "messagestudio", "vyaml")


def unwanted_packages(assets: dict) -> list[str]:
    """The names in UNWANTED that a NuGet project.assets.json resolved."""
    return sorted({lib.split("/")[0] for lib in assets.get("libraries", {}) if lib.split("/")[0].lower() in UNWANTED})


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=BUILD, help="output directory (default: build/tkmerge)")
    ap.add_argument("--id-only", action="store_true", help="only write totk_tkmerge.id next to an existing binary")
    ap.add_argument("--llvm", type=Path, help="Linux: an LLVM directory whose bin/clang and lld link the helper")
    ap.add_argument("--sysroot", type=Path, help="Linux: link against this sysroot's glibc instead of the host's")
    args = ap.parse_args()

    pin = tksharp_pin()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    ident = compute_id(pin)

    if args.id_only:
        (out / "totk_tkmerge.id").write_text(ident + "\n", encoding="utf-8", newline="\n")
        print(f"totk_tkmerge.id: {ident[:16]}")
        return 0

    if not (TKSHARP / "TkSharp.Core" / "TkSharp.Core.csproj").is_file():
        sys.exit(f"missing {TKSHARP}: run tools/fetch_refs.sh first")

    env = os.environ.copy()
    if WIN and VSWHERE_DIR.is_dir():
        env["PATH"] = str(VSWHERE_DIR) + os.pathsep + env.get("PATH", "")

    pub = out / "pub"
    t0 = time.monotonic()
    cmd = [
        "dotnet", "publish", str(TKMERGE / "totk_tkmerge.csproj"),
        "-c", "Release",
        "-r", RID,
        "-p:PublishAot=true",
        "-p:InvariantGlobalization=true",
        f"-p:TkSharpDir={TKSHARP}",
        f"-p:CustomAfterMicrosoftCommonTargets={FORMATS / 'own_formats.targets'}",
        "-o", str(pub),
    ]
    if args.llvm:
        env["PATH"] = str(args.llvm.resolve() / "bin") + os.pathsep + env.get("PATH", "")
        cmd += ["-p:CppCompilerAndLinker=clang", "-p:LinkerFlavor=lld"]
    if args.sysroot:
        cmd.append(f"-p:SysRoot={args.sysroot.resolve()}")
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, env=env, check=True)

    found = unwanted_packages(json.loads((TKMERGE / "obj" / "project.assets.json").read_text(encoding="utf-8")))
    if found:
        sys.exit(f"the merger was built with {', '.join(found)} (AGPL-3.0): tools/tkformats must take their place")

    built = pub / EXE
    if not built.is_file():
        sys.exit(f"dotnet publish did not produce {built}")
    shutil.copy2(built, out / EXE)
    (out / "totk_tkmerge.id").write_text(ident + "\n", encoding="utf-8", newline="\n")
    dt = time.monotonic() - t0
    print(f"totk_tkmerge: {out / EXE} ({(out / EXE).stat().st_size / (1 << 20):.1f} MiB), id {ident[:16]}, {dt:.1f} s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
