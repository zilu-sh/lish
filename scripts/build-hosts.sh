#!/bin/sh
# 编「让宿主加载 lish」的那几件产物：
#
#   lish.so            —— Rust 的 cdylib：**bash / sqlite**（还有 python / node 的入口）
#   zsh/lish.so        —— C 桥：**zsh**（弱符号，见那个 C 文件顶上的说明）
#   lua5.4/lish.so     —— C 桥：**lua**（宿主符号 dlsym 不到）
#
# 为什么不是一个 .so：zsh 的 `featuresarray` 只在静态符号表里、lua 的 C API
# 在静态链进去的可执行文件里 ⇒ 两者都**没法在运行时解析**；
# 而未定义符号在 Linux 上是致命的（会把别的宿主一起打死）⇒ 这两段必须单独成 .so。
#
# 用法：
#   scripts/build-hosts.sh <zig 目标> <rust 三元组> [lua 头文件目录]
set -eu

TARGET="${1:?usage: build-hosts.sh <zig target> <rust triple> [lua inc]}"
TRIPLE="${2:?usage: build-hosts.sh <zig target> <rust triple> [lua inc]}"
LUA_INC="${3:-}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OUT="${XPKG_OUT:-$ROOT/out/$TRIPLE}"
mkdir -p "$OUT/zsh" "$OUT/lua5.4"

# —— lish 本体（Rust 的 cdylib）——
# cargo 已经编好了 target/<triple>/release/liblish.so —— 换个名字（宿主按名字找）
LIB="$ROOT/target/$TRIPLE/release/liblish.so"
[ -f "$LIB" ] || LIB="$ROOT/target/$TRIPLE/release/lish.dll"
if [ -f "$LIB" ]; then
    cp "$LIB" "$OUT/lish.so"
    [ -f "$OUT/lish.dll" ] || cp "$LIB" "$OUT/lish.dll"
fi

# —— zsh 桥 ——
# 弱符号（featuresarray / handlefeatures）⇒ macOS 的 dylib 要 dynamic_lookup
UNDEF=""
case "$TARGET" in *darwin*|*Darwin*|*macos*|*MacOS*) UNDEF="-undefined dynamic_lookup" ;; esac
zig cc -shared -fPIC -O2 -target "$TARGET" $UNDEF \
    -o "$OUT/zsh/lish.so" "$ROOT/shim/lish_zsh.c"

# —— lua 桥 ——
# lua 的 C API 符号由宿主解析 ⇒ 扩展里留着未定义符号（所有 lua 扩展都这样）
if [ -n "$LUA_INC" ] && [ -f "$LUA_INC/lua.h" ]; then
    zig cc -shared -fPIC -O2 -target "$TARGET" $UNDEF \
        -I "$LUA_INC" -o "$OUT/lua5.4/lish.so" "$ROOT/shim/lish_lua.c"
else
    echo "（没有 lua 头文件 → lua 桥跳过）" >&2
fi

echo "built: $OUT (lish.so + zsh/lish.so + lua5.4/lish.so)"
