#!/usr/bin/env python3
"""读 PE 头：ImageBase / DllCharacteristics / 导入的 DLL。

为什么需要它：

1. **固定基址**。MSYS2/Cygwin 的 fork 是模拟的 —— 父进程把内存镜像复制给子进程，
   地址必须一模一样。所以被 cygwin 系运行时加载的 DLL，ImageBase 必须固定、
   DynamicBase（ASLR）必须关掉。msys-2.0.dll 自己就固定在 0x180000000。
   这条约束是口头的知识，很容易忘；做成检查，就跑不掉。

2. **运行库依赖**。Windows 上 mingw 与 MSVC 的 CRT 不可互换，
   MSVC 版又默认链动态 CRT（要 vcruntime140.dll）。哪些 DLL 缺了会加载失败，
   看导入表最准 —— 不用猜。

用法：
    check_pe.py <file.pe> [--require-fixed-base] [--require-imports A,B]

    --require-fixed-base   DYNAMIC_BASE 被置位就退出非 0
    --require-imports      逗号分隔；列出的每个 DLL 都得在导入表里，缺一个退出非 0
"""

import struct
import sys

MACHINE = {
    0x014C: "i386",
    0x8664: "x86_64",
    0xAA64: "arm64",
    0x01C0: "arm",
    0x01C4: "armv7",
}

DLL_CHARACTERISTICS = [
    (0x0020, "HIGH_ENTROPY_VA"),
    (0x0040, "DYNAMIC_BASE"),
    (0x0080, "FORCE_INTEGRITY"),
    (0x0100, "NX_COMPAT"),
    (0x0200, "NO_ISOLATION"),
    (0x0400, "NO_SEH"),
    (0x0800, "NO_BIND"),
    (0x1000, "APPCONTAINER"),
    (0x4000, "GUARD_CF"),
    (0x8000, "TERMINAL_SERVER_AWARE"),
]

IMAGE_DIRECTORY_ENTRY_IMPORT = 1


class PEError(Exception):
    pass


class PE:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ":
            raise PEError("不是 PE 文件（没有 MZ 头）")
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe_off : pe_off + 4] != b"PE\0\0":
            raise PEError("PE 签名不对")
        coff = pe_off + 4
        self.machine, self.n_sections = struct.unpack_from("<HH", data, coff)
        opt_size = struct.unpack_from("<H", data, coff + 16)[0]
        self.characteristics = struct.unpack_from("<H", data, coff + 18)[0]
        opt = coff + 20
        magic = struct.unpack_from("<H", data, opt)[0]
        self.pe32plus = magic == 0x20B
        if magic not in (0x10B, 0x20B):
            raise PEError(f"optional header magic 不认识：{magic:#x}")
        if self.pe32plus:
            self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
            dd = opt + 112
        else:
            self.image_base = struct.unpack_from("<I", data, opt + 28)[0]
            dd = opt + 96
        self.dll_characteristics = struct.unpack_from("<H", data, opt + 70)[0]
        self.sections = []
        sec = opt + opt_size
        for i in range(self.n_sections):
            off = sec + i * 40
            name = data[off : off + 8].rstrip(b"\0").decode("ascii", "replace")
            vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, off + 8)
            self.sections.append(
                {
                    "name": name,
                    "vaddr": vaddr,
                    "vsize": vsize,
                    "rawptr": rawptr,
                    "rawsize": rawsize,
                }
            )
        self._data_dirs = dd

    def rva_to_offset(self, rva):
        for s in self.sections:
            if s["vaddr"] <= rva < s["vaddr"] + max(s["vsize"], s["rawsize"]):
                return s["rawptr"] + (rva - s["vaddr"])
        raise PEError(f"RVA {rva:#x} 不在任何 section 里")

    def cstr(self, offset):
        end = self.d.index(b"\0", offset)
        return self.d[offset:end].decode("ascii", "replace")

    def imports(self):
        """导入表里的 DLL 名（去重，保持顺序）。"""
        dir_rva, _size = struct.unpack_from("<II", self.d, self._data_dirs + IMAGE_DIRECTORY_ENTRY_IMPORT * 8)
        if not dir_rva:
            return []
        off = self.rva_to_offset(dir_rva)
        names = []
        while True:
            desc = self.d[off : off + 20]
            if len(desc) < 20 or desc == b"\0" * 20:
                break
            name_rva = struct.unpack_from("<I", desc, 12)[0]
            if not name_rva:
                break
            names.append(self.cstr(self.rva_to_offset(name_rva)))
            off += 20
        return names

    def has_dynamic_base(self):
        return bool(self.dll_characteristics & 0x0040)

    def char_flags(self):
        return [name for bit, name in DLL_CHARACTERISTICS if self.dll_characteristics & bit]


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    flags = [a for a in argv[1:] if a.startswith("--")]
    if len(args) != 1:
        print(__doc__)
        return 2

    path = args[0]
    with open(path, "rb") as f:
        data = f.read()
    try:
        pe = PE(data)
    except PEError as e:
        print(f"{path}: {e}")
        return 2

    imp = pe.imports()
    print(f"file            {path}")
    print(f"machine         {MACHINE.get(pe.machine, hex(pe.machine))}")
    print(f"image_base      {pe.image_base:#x}")
    print(f"dll_character   {pe.dll_characteristics:#06x}  {' '.join(pe.char_flags())}")
    print(f"dynamic_base    {'ON (ASLR)' if pe.has_dynamic_base() else 'off (fixed)'}")
    print(f"imports         {', '.join(imp) if imp else '(none)'}")

    rc = 0
    if "--require-fixed-base" in flags and pe.has_dynamic_base():
        print(f"FAIL: {path} 开了 DYNAMIC_BASE —— 被 MSYS2/Cygwin 加载会因 fork 模拟的地址冲突而出事")
        rc = 1
    if "--require-imports" in flags:
        f = flags[flags.index("--require-imports") + 1]
        want = [x.strip().lower() for x in f.split(",") if x.strip()]
        have = [x.lower() for x in imp]
        for w in want:
            if w not in have:
                print(f"FAIL: {path} 没有导入 {w}（实际：{', '.join(imp) or '无'}）")
                rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
