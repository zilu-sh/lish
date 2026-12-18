#!/bin/sh
# 编能力侧的两件产物：**core**（纯计算）与 **shim**（各宿主的桥）。
#
# 一个 core + 一份 shim 通吃多宿主：
#   bash   <name>_struct (+ 可选 <name>_builtin_load)
#   zsh    裸 setup_/features_/enables_/boot_/cleanup_/finish_
#   python PyInit_<name>（abi3，不 include Python.h）
#   sqlite sqlite3_extension_init（api_routines，不链 libsqlite3）
#   duckdb <filebase>_init_c_api（C_STRUCT，末尾带 512 字节元数据尾）
#   node   napi_register_module_v1
#
# **在这里编的是 zig cc**（镜像里就有 zig 0.17.1）——
# macOS / Linux / Windows 的产物都从一台 Linux 上编出来。
#
# 用法：
#   scripts/build-abilities.sh [zig 目标] [名字]
#   不给目标 = **原生**（当前机器的平台）—— CI 在自己的 runner 上编时用这个
#   例：scripts/build-abilities.sh aarch64-macos sort
set -eu

TARGET="${1:-}"
NAME="${2:-xpkgsort}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OUT="${XPKG_OUT:-$ROOT/out}"
EXT=so
case "${TARGET:-$(uname -s)}" in *windows*|MINGW*|MSYS*) EXT=dll ;; esac
mkdir -p "$OUT"

# 不给目标 → 原生：不传 -target
TFLAG=""
[ -n "$TARGET" ] && TFLAG="-target $TARGET"

# **宿主依赖的头文件**：
#   SQLITE_INC —— sqlite amalgamation 自带的那份 sqlite3ext.h
#                 （**不要用系统那份**：macOS SDK 的会自己 define
#                   SQLITE_OMIT_LOAD_EXTENSION，api_routines 宏全失效）
#   DUCKDB_INC —— duckdb 的 C ABI 头文件
#   NODE_INC   —— node 的头文件（只取类型，函数全走运行时解析）
SQLITE_INC="${SQLITE_INC:-}"
DUCKDB_INC="${DUCKDB_INC:-}"
NODE_INC="${NODE_INC:-}"

# 跨宿主符号一律弱符号或运行时解析 —— Linux 上未定义符号是致命的
# （一个宿主专属的未定义符号会把所有宿主一起打死）
NOZSH=""
case "${TARGET:-$(uname -s)}" in *windows*|MINGW*|MSYS*) NOZSH="-DNO_ZSH" ;; esac

# **macOS 的 dylib 允许未定义符号**（zsh 那两个弱符号要它们）——
# 原生构建里传的就是这个；交叉编译时也得传，否则链接器直接报错。
UNDEF=""
case "${TARGET:-$(uname -s)}" in *darwin*|*Darwin*|*macos*|*MacOS*) UNDEF="-undefined dynamic_lookup" ;; esac

# duckdb 段要 duckdb 的头文件；没有就只编主 shim
DUCK_OBJ=""
if [ -n "$DUCKDB_INC" ] && [ -f "$DUCKDB_INC/duckdb.h" ]; then
    DUCK_OBJ="$OUT/xpkgsort_duck.o"
    zig cc -c -fPIC -O2 $TFLAG $NOZSH \
        -I "$ROOT/core" -I "$DUCKDB_INC" -o "$DUCK_OBJ" "$ROOT/shim/xpkgsort_duck.c"
fi

# node 段：只 include 头文件取类型，函数全走运行时解析
NODE_OBJ=""
if [ -n "$NODE_INC" ] && [ -f "$NODE_INC/node_api.h" ]; then
    NODE_OBJ="$OUT/xpkgsort_node.o"
    zig cc -c -fPIC -O2 $TFLAG -DNAPI_VERSION=8 \
        -I "$ROOT/core" -I "$NODE_INC" -o "$NODE_OBJ" "$ROOT/shim/xpkgsort_node.c"
fi

# **core**：纯计算，零宿主依赖
zig cc -shared -fPIC -O2 $TFLAG \
    -I "$ROOT/core" -o "$OUT/sortcore.$EXT" "$ROOT/core/sortcore.c"

# **shim**：所有段**一次链接**成同一个 .so
# （zig cc 不能把 .so 当输入，而事后重链会冲掉 duckdb 的 512 字节元数据尾）
zig cc -shared -fPIC -O2 $TFLAG $NOZSH $UNDEF \
    -I "$ROOT/core" ${SQLITE_INC:+-I "$SQLITE_INC"} \
    -o "$OUT/$NAME.$EXT" "$ROOT/shim/xpkgsort_main.c" $DUCK_OBJ $NODE_OBJ

# duckdb 要求 .so 末尾带 512 字节元数据尾（8x32 字段 + 256 签名区）
if [ -n "$DUCK_OBJ" ]; then
    python3 "$ROOT/tools/add_meta.py" "$OUT/$NAME.$EXT" "${DUCK_PLATFORM:-}" \
        v1.2.0 0.1.0 C_STRUCT 2>/dev/null || true
fi

# macOS 上 sqlite 会自己补 .dylib 后缀 → 备一份同名副本
case "${TARGET:-$(uname -s)}" in *darwin*|*Darwin*|*macos*|*MacOS*) ln -sf "$NAME.$EXT" "$OUT/$NAME.dylib" ;; esac
# Windows 上 python 只认 .pyd —— **用 mingw/UCRT 那份**（它和 python 3.8+ 同一套 CRT）
case "${TARGET:-$(uname -s)}" in *windows*|MINGW*|MSYS*) cp "$OUT/$NAME.$EXT" "$OUT/$NAME.pyd" ;; esac

echo "built: $OUT/sortcore.$EXT $OUT/$NAME.$EXT"
