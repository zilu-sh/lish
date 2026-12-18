#!/bin/sh
# 交叉编 macOS 目标 —— **需要 framework 桩**。
#
# zig 带了目标平台的系统头文件与 libSystem.tbd，**但没有 framework 桩**：
# 全功能版把 uutils 的 coreutils 拖进来（blake3 → objc → CoreFoundation / IOKit /
# Foundation）⇒ 交叉编 macOS 时这些符号没人提供 ⇒ 链接失败。
#
# ⇒ `stubs/` 下的 .tbd 是**我们自己写的**：格式头 + 装机路径 + 符号名 ——
# **没有一行是 Apple SDK 的内容**（照抄 Apple 的 .tbd 才是有法律风险的那条路）。
# 符号从**我们自己编出来的那个二进制**的导入表里读。
#
# 用法（在 ruzi 镜像里）：
#   scripts/macos-cross-build.sh aarch64-apple-darwin
set -eu

TARGET="${1:?usage: macos-cross-build.sh <apple target>}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
STUBS="$ROOT/stubs"

# **桩的搜索路径**：
#   -F <目录>   给 framework（Foundation.framework/Foundation.tbd）
#   -L <目录> -lobjc  给 Objective-C 运行时（libobjc.tbd）
export RUSTFLAGS="${RUSTFLAGS:-} -C link-arg=-F$STUBS -C link-arg=-L$STUBS"

exec cargo zigbuild --release --target "$TARGET"
