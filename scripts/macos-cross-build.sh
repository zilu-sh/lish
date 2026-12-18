#!/bin/sh
# lish 的交叉构建 —— 项目自己的那一半。
#
# ruzi 的 `scripts/build-macos.sh` 会**优先调这个脚本**
# （镜像只是工具链，wrapper 与桩的搜索路径在项目这边）。
#
# **lish 不需要 wrapper，也不需要 framework 桩** —— 它是纯 Rust：
# 没有 C++ 依赖，也不用任何 framework（编出来的 macOS 二进制只导入
# libSystem / libiconv）。所以这里只有一件事：**target 对、工具链对**。
#
#   scripts/macos-cross-build.sh aarch64-apple-darwin
#   scripts/macos-cross-build.sh x86_64-apple-darwin
set -eu

TARGET="${1:?usage: macos-cross-build.sh <apple target>}"
case "$TARGET" in
  aarch64-apple-darwin | x86_64-apple-darwin) ;;
  *) echo "not an Apple target: $TARGET" >&2; exit 1 ;;
esac

# **Apple 的 SDK 路径** —— 这台机器上没有 Xcode，zig 自带目标平台的系统头文件与
# libSystem.tbd ⇒ 不用 SDK。但 rustc 会去找 xcrun，找不到就喊一声（无害）。
#   -C link-arg=-Wl,-no_warn_duplicate_libraries ⇒ 不让 zig 对重复的库啰嗦
exec cargo zigbuild --release --target "$TARGET"
