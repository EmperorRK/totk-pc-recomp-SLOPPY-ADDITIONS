"""Inspect a decompressed sound-link (XLNK, 64-bit layout) file: list one user's asset calls with their switch
conditions, and find conditions that can serve as "never matches" for the sound mutes in runtime/sound_mutes.c.

Usage:
  python tools/slink_probe.py FILE.bslnk --user UI_DoCommand_00        # calls of one user, with their conditions
  python tools/slink_probe.py FILE.bslnk --find-asset Sys_Do_Invalid   # which users' calls play an asset
  python tools/slink_probe.py FILE.bslnk --never                       # candidate never-matching int conditions

The file comes from the game's romfs (SLink2/slink2.Product.*.bslnk.zs, zstd removed); keep it under build/.
The layout here is the one runtime/sound_mutes.c reads; the two must agree.
"""
import argparse
import struct
import zlib

NONE = 0xFFFFFFFF


class Slink:
    def __init__(self, data: bytes):
        if data[:4] != b"XLNK":
            raise SystemExit("not an XLNK file")
        self.d = data
        self.version = self.u32(8)
        if self.version < 0x21:
            raise SystemExit(f"version 0x{self.version:x}: only the 64-bit layout is handled")
        self.overwrite = self.u64(0x18)
        local_names = self.u64(0x20)
        num_local, num_enum = self.s32(0x28), self.s32(0x2C)
        self.ex_region = self.u64(0x40)
        self.num_user = self.s32(0x48)
        self.cond_table = self.u64(0x50)
        self.name_table = self.u64(0x58)
        self.hashes = 0x60
        self.offsets = self.align(self.hashes + self.num_user * 4)
        pdt = self.align(self.offsets + self.num_user * 8)
        self.num_user_params = self.s32(pdt + 4)
        num_asset_params = self.s32(pdt + 8)
        num_trig_params = self.s32(pdt + 0x10)
        defs = self.align(pdt + 0x14)
        pool = defs + (self.num_user_params + num_asset_params + num_trig_params) * 24
        self.asset_param_names = [self.cstr(pool + self.u64(defs + (self.num_user_params + i) * 24))
                                  for i in range(num_asset_params)]
        self.asset_param_table = self.align(pdt + self.u32(pdt))
        self.enum_names = [self.name(self.u64(local_names + (num_local + i) * 8)) for i in range(num_enum)]

    def u16(self, at): return struct.unpack_from("<H", self.d, at)[0]
    def u32(self, at): return struct.unpack_from("<I", self.d, at)[0]
    def s32(self, at): return struct.unpack_from("<i", self.d, at)[0]
    def u64(self, at): return struct.unpack_from("<Q", self.d, at)[0]
    @staticmethod
    def align(x): return (x + 7) & ~7

    def cstr(self, at):
        end = self.d.index(b"\0", at)
        return self.d[at:end].decode("utf-8", "replace")

    def name(self, pos): return self.cstr(self.name_table + pos)

    def user_at(self, name):
        h = zlib.crc32(name.encode())
        for i in range(self.num_user):
            if self.u32(self.hashes + i * 4) == h:
                return self.u64(self.offsets + i * 8)
        return None

    def users(self):
        names = {}
        at = self.name_table
        while at < len(self.d):
            s = self.cstr(at)
            names.setdefault(zlib.crc32(s.encode()), s)
            at += len(s.encode()) + 1
        for i in range(self.num_user):
            yield names.get(self.u32(self.hashes + i * 4), f"#{i}"), self.u64(self.offsets + i * 8)

    def calls(self, at):
        """(index, file offset of the call, key name, flag, param-set offset, condition offset)"""
        num_local = self.u16(at + 4)
        num_call = self.s32(at + 8)
        p = at + 0x38 + num_local * 8 + self.num_user_params * 4 + num_call * 2
        p = (p + 3) & ~3
        for i in range(num_call):
            c = p + i * 0x30
            yield i, c, self.name(self.u64(c)), self.u16(c + 0xA), self.u32(c + 0x20), self.u32(c + 0x28)

    def condition(self, pos):
        at = self.cond_table + pos
        kind = self.u32(at) & 0xFF
        if kind != 0:
            return f"container-type {kind}"
        ptype, cmp_, is_global = self.d[at + 4], self.d[at + 5], self.d[at + 7]
        value = self.u32(at + 0xC)
        if ptype == 0:
            return f"enum {self.name(self.u64(at + 0x10)) if is_global else '?'}"
        return f"type {ptype} cmp {cmp_} global {is_global} value {struct.unpack('<i', struct.pack('<I', value))[0]}"

    def asset_name(self, ps):
        """RuntimeAssetName of a leaf call's param set, if it has one."""
        pp = self.asset_param_table + ps
        mask = self.u64(pp)
        k = 0
        for bit in range(64):
            if not mask & (1 << bit):
                continue
            raw = self.u32(pp + 8 + k * 4)
            k += 1
            if bit < len(self.asset_param_names) and self.asset_param_names[bit] == "RuntimeAssetName" and raw >> 24 == 1:
                return self.name(raw & 0xFFFFFF)
        return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--user")
    ap.add_argument("--find-asset")
    ap.add_argument("--never", action="store_true")
    a = ap.parse_args()
    s = Slink(open(a.file, "rb").read())
    print(f"version 0x{s.version:x}, {s.num_user} users")
    if a.user:
        at = s.user_at(a.user)
        if at is None:
            raise SystemExit("no such user")
        for i, c, key, flag, ps, cond in s.calls(at):
            what = "container" if flag & 1 else (s.asset_name(ps) or "-")
            cs = "-" if cond == NONE else f"@{cond:#x} {s.condition(cond)}"
            print(f"{i:3} {c:#09x} {key:40} {what:28} {cs}")
    if a.find_asset:
        for uname, at in s.users():
            for i, c, key, flag, ps, cond in s.calls(at):
                if not flag & 1 and s.asset_name(ps) == a.find_asset:
                    print(f"{uname:40} {i:3} {key:44} cond {'-' if cond == NONE else hex(cond)}")
    if a.never:
        seen = {}
        for uname, at in s.users():
            for i, c, key, flag, ps, cond in s.calls(at):
                if cond == NONE or cond in seen:
                    continue
                ca = s.cond_table + cond
                if s.u32(ca) & 0xFF == 0 and s.d[ca + 4] in (1, 4) and s.d[ca + 5] == 0 and not s.d[ca + 7]:
                    v = s.s32(ca + 0xC)
                    if v < 0 or v >= 1000:
                        seen[cond] = (v, uname, key)
        for cond, (v, uname, key) in sorted(seen.items(), key=lambda kv: kv[1][0])[:30]:
            print(f"@{cond:#x} value {v} ({uname} / {key})")


if __name__ == "__main__":
    main()
