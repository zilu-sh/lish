#!/usr/bin/env python3
"""生成 macOS 交叉编译要用的 **framework 桩**（.tbd）。

**为什么要有桩**：zig 带了目标平台的系统头文件与 libSystem.tbd，
**但没有 framework 桩** —— 全功能版把 uutils 的 coreutils 拖进来
（blake3 → objc → CoreFoundation / IOKit / Foundation）⇒ 交叉编 macOS 时
这些符号没人提供 ⇒ 链接失败。

**桩里是什么**：格式头 + 装机路径 + 符号名 ——
**没有一行是 Apple SDK 的内容**（照抄 Apple 的 .tbd 才是有法律风险的那条路）。

**符号从哪来**：**我们自己编出来的那个二进制**的导入表（`nm -u`）。
不是从 Apple SDK 里拷的。

用法：
    tools/gen-stubs.py <二进制> <输出目录>
    例：tools/gen-stubs.py target/release/lish stubs
"""

import pathlib
import subprocess
import sys

# 三个 framework —— 链接器按 <名字>.framework/<名字>.tbd 找
FRAMEWORKS = ["Foundation", "CoreFoundation", "IOKit"]

TARGETS = "x86_64-macos, arm64-macos"

OBJC_SYMBOLS = {
    "_objc_msgSend",
    "_objc_msgSendSuper",
    "_objc_msgSendSuper2",
    "_objc_msgSend_stret",
    "_objc_msgSendSuper_stret",
    "_objc_msgSendSuper2_stret",
    "_objc_msgSend_fp2ret",
    "_objc_msgSend_fpret",
    "_objc_msgSend_stret",
}


def tbd(install_name: str, symbols: list[str]) -> str:
    # **流式序列不能有尾逗号** —— 每个符号后面都加逗号 ⇒ LLD 报 MalformedYaml
    body = ",\n".join(f"                       {s}" for s in symbols)
    return f"""--- !tapi-tbd
tbd-version:     4
targets:         [ {TARGETS} ]
install-name:    '{install_name}'
exports:
  - targets:         [ {TARGETS} ]
    symbols:         [ {body}
                       ]
"""


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    binary, outdir = argv[1], pathlib.Path(argv[2])

    out = subprocess.run(["nm", "-u", str(binary)], capture_output=True, text=True).stdout
    syms = sorted(
        {l.strip().split()[-1] for l in out.splitlines() if l.strip() and l.startswith("_")}
    )
    if not syms:
        print(f"{binary}: 没有未定义符号")
        return 1

    objc = [s for s in syms if s in OBJC_SYMBOLS]
    rest = [s for s in syms if s not in OBJC_SYMBOLS]

    # **迭代补来的符号**（scripts/fix-stubs.sh 记在这）——
    # 那些是「Apple 编的那份里没有、但 zig 编的那份要」的
    extra_file = outdir / "extra-symbols.txt"
    if extra_file.exists():
        extra = [l.strip() for l in extra_file.read_text().splitlines() if l.strip()]
        extra = [s for s in extra if s not in rest]
        rest = sorted(set(rest) | set(extra))
        objc = sorted(set(objc) | {s for s in extra if s in OBJC_SYMBOLS})
        print(f"  外加 {len(extra)} 个迭代补来的符号")

    for fw in FRAMEWORKS:
        d = outdir / f"{fw}.framework"
        d.mkdir(parents=True, exist_ok=True)
        (d / f"{fw}.tbd").write_text(
            tbd(f"/System/Library/Frameworks/{fw}.framework/{fw}", rest)
        )

    # **Objective-C 运行时要单独一个桩** —— 真的 CoreFoundation **不导出**
    # `_objc_msgSend`（对着真 framework 数过：0）⇒ framework 的桩不能声称它。
    (outdir / "libobjc.tbd").write_text(tbd("/usr/lib/libobjc.dylib", objc))

    print(f"{binary}: {len(rest)} 个符号 → 三个 framework 的桩；{len(objc)} 个 objc 符号 → libobjc.tbd")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
