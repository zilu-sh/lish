#!/bin/sh
# **自愈**：把 macOS 交叉编译缺的 framework 符号一点点补上，直到链接过。
#
# 为什么要迭代：桩的符号要从 **zig 编的那份二进制**里读（Apple 的链接器会把
# 被 strip 掉的代码的引用丢掉 ⇒ Apple 那份是子集 ⇒ 直接用会缺符号），
# 而 zig 那份正卡在缺符号上 —— 鸡生蛋。**解法：让链接器自己报缺谁，补谁。**
#
# 补来的符号进 `stubs/extra-symbols.txt`（一行一个），
# 再由 `tools/gen-stubs.py` 写进三个 framework 的桩。
#
# 用法：
#   scripts/fix-stubs.sh [轮数上限]
set -eu

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
ROUNDS="${1:-8}"
EXTRA="$ROOT/stubs/extra-symbols.txt"
LOG="${TMPDIR:-/tmp}/lish-mac-cross.log"

cd "$ROOT"
mkdir -p stubs
[ -f "$EXTRA" ] || : > "$EXTRA"

round=1
while [ "$round" -le "$ROUNDS" ]; do
    echo "==> 第 $round 轮"
    # 编（只编那个最小的目标，够知道缺什么就行）
    if docker run --rm -v "$ROOT:/src" -w /src -v ruzi-cargo:/cargo -e CARGO_HOME=/cargo \
        ghcr.io/sumimi-dev/ruzi sh -c 'sh scripts/macos-cross-build.sh aarch64-apple-darwin' \
        > "$LOG" 2>&1; then
        echo "==> 编过了 ✓"
        exit 0
    fi

    # 缺什么？
    missing=$(grep -oE 'undefined symbol: [_A-Za-z][_A-Za-z0-9]*' "$LOG" \
        | sed 's/.*: //' | sort -u || true)
    if [ -z "$missing" ]; then
        echo "==> 不是缺符号的问题，看日志："
        tail -25 "$LOG"
        exit 1
    fi
    n=$(printf '%s\n' "$missing" | wc -l | tr -d ' ')
    echo "==> 缺 $n 个符号，补上"
    printf '%s\n' "$missing" >> "$EXTRA"
    python3 tools/gen-stubs.py target/release/lish stubs >/dev/null 2>&1 || true
    round=$((round+1))
done

echo "==> $ROUNDS 轮还没编过，最后一轮的日志："
tail -25 "$LOG"
exit 1
