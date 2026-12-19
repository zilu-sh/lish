#!/bin/sh
# 验一个事实：**lish 的 lua 桥只用稳定子集 ⇒ 一份 .so 通吃五档**
# （5.1 / 5.3 / 5.4 / 5.5 / Luau）—— 不必像 zulu 那样按 lua.h 编五遍。
#
# 用的稳定子集（这几个在 5.1 到 5.5 与 Luau 上签名一致）：
#   lua_newtable / lua_pushcclosure / lua_setfield / lua_tolstring / lua_pushstring
#
# 用法（在有 lua 的环境里）：
#   scripts/test-lua-tiers.sh <桥的 .so>
set -eu

BRIDGE="${1:?usage: test-lua-tiers.sh <lish-lua .so>}"
# **桥要找 lish 本体**（Rust 的 cdylib）—— 靠 XPKG_LISH 指过去
: "${XPKG_LISH:?要指到 lish 的 cdylib（XPKG_LISH=...）}"
export XPKG_LISH
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

run_one() {
    name="$1"; lua_bin="$2"
    [ -n "$lua_bin" ] && [ -x "$lua_bin" ] || { echo "  $name: 没有 ⇒ 跳过"; return 0; }
    dir="$TMP/$name"
    mkdir -p "$dir"
    cp "$BRIDGE" "$dir/lish.so"
    out=$(cd "$dir" && "$lua_bin" -e '
        local l = require("lish")
        local r = l.run("echo from-'"$name"'")
        if r:match("from-'"$name"'") then print("  ✓ " .. "'"$name"'" .. " → " .. r:gsub("\n","")) else
          print("  ✗ " .. "'"$name"'" .. " → " .. tostring(r)) os.exit(1) end
    ' 2>&1) || { echo "$out"; return 1; }
    echo "$out"
}

echo "== lua 各档 =="
FAILED=0
run_one lua5.1 "$(command -v lua5.1 || true)" || FAILED=1
run_one lua5.3 "$(command -v lua5.3 || true)" || FAILED=1
run_one lua5.4 "$(command -v lua5.4 || true)" || FAILED=1
run_one lua5.5 "$(command -v lua5.5 || true)" || FAILED=1
run_one luau   "$(command -v luau || true)" || FAILED=1
run_one lua    "$(command -v lua || true)" || FAILED=1

[ "$FAILED" -eq 0 ] && echo "全部档位都过 ✓"
exit "$FAILED"
