#!/bin/sh
# 把 CI 的产物打成**每个平台一个 tar.xz**（发布的形式）。
#
# 为什么是 tar.xz 而不是散文件：
#   - x-cmd pkg 那套就是 tar.xz（`download_file_ext: tar.xz`）—— 顺手就一致了
#   - 一个平台一个包，用户解压就知道该用哪个
#   - 压缩比可观：10 MB 的二进制 → 2~3 MB
#
# 用法：
#   scripts/package-release.sh <CI 产物的目录> <输出目录>
#   例：scripts/package-release.sh /tmp/lish-artifacts /tmp/lish-pkg
set -eu

SRC="${1:?usage: package-release.sh <artifacts dir> <out dir>}"
OUT="${2:?usage: package-release.sh <artifacts dir> <out dir>}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
mkdir -p "$OUT"

for d in "$SRC"/lish-*; do
    [ -d "$d" ] || continue
    t="$(basename "$d")"; t="${t#lish-}"
    src="$d/out/$t"
    [ -d "$src" ] || continue

    p="$OUT/lish-$t"
    rm -rf "$p"; mkdir -p "$p/zsh" "$p/lua5.4"

    # 壳本体
    cp "$d/target/$t/release/lish" "$p/lish" 2>/dev/null ||
        cp "$d/target/$t/release/lish.exe" "$p/lish.exe" 2>/dev/null || true
    # lish 的共享库（bash / sqlite）
    cp "$src/lish.so" "$p/lish.so" 2>/dev/null || true
    # zsh 与 lua 的桥（各一个目录）
    cp "$src/zsh/lish.so" "$p/zsh/lish.so" 2>/dev/null || true
    cp "$src/lua5.4/lish.so" "$p/lua5.4/lish.so" 2>/dev/null || true

    # **说明**（每个包里都带一份）
    cp "$ROOT/README.release.md" "$p/README.md" 2>/dev/null || true
done

# 打包
cd "$OUT"
for d in lish-*/; do
    tar cf - "$d" | xz -9 -T0 > "$(basename "$d").tar.xz"
    rm -rf "$d"
done
ls -la *.tar.xz
