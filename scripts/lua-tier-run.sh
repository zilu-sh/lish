#!/bin/bash
# 在容器里把 lua 五档验一遍：
#   编 lish 本体（arm64 linux）→ 编桥 → 逐档 load → 跑一段
#
# **为什么在容器里编**：本机是 macOS，验不了 linux 的产物；
# 而容器里得就地编（架构要对 ✓ —— 别拿别的架构的产物去跑）。
set -e
apt-get update -qq >/dev/null 2>&1
apt-get install -y -qq lua5.1 lua5.3 lua5.4 lua5.1-dev lua5.3-dev lua5.4-dev gcc >/dev/null 2>&1
MULTI=$(dirname $(find /usr/include -name 'lua5.4-deb-multiarch.h' 2>/dev/null | head -1))
echo "multiarch: $MULTI"
# 桥：**用 gcc 编**（不是 zig cc）——
#   zig cc 会把**系统**的 glibc 头文件拉进来，和 zig 自带的那套打架
#   （__time64_t 之类）⇒ 本机编就用本机的编译器；
#   跨平台编（macOS）才用 zig（见 scripts/build-hosts.sh）。
#   Debian 的 lua 头文件在 multiarch 里 ⇒ 要多一个 -I
gcc -shared -fPIC -O2 -I /usr/include/lua5.4 -I "$MULTI" \
  -o /tmp/lish-lua.so shim/lish_lua.c
ls -la /tmp/lish-lua.so | awk '{print "桥:", $5, "字节"}'
# lish 本体
cargo zigbuild --release --target aarch64-unknown-linux-gnu 2>&1 | tail -2
ls -la target/aarch64-unknown-linux-gnu/release/liblish.so | awk '{print "本体:", $5, "字节"}'
XPKG_LISH=/src/target/aarch64-unknown-linux-gnu/release/liblish.so \
  sh scripts/test-lua-tiers.sh /tmp/lish-lua.so
