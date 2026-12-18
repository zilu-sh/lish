# lish

> **L**isp **sh**ell —— 长在 brush-core 上的 homoiconic shell。
> zilu-sh 的从属项目：依赖 zilu（内嵌运行时），服务 x-cmd（效率上限）。

**lish = bash 兼容的壳（brush-core）+ 进程内嵌的 zilu 与 awk（零 fork）+ lisp 语法直达语法树（内核即语法树）。**

三门前端语法 —— shell 语法、lisp 表达式、lua（经 zilu）—— 汇到同一个异步执行内核；
所有重活走进程内 vtable，不走 fork/exec。

---

## 为什么是 brush（战略判断）

x-cmd 的效率要发挥到极致，壳引擎是天花板。Windows 加速那轮讨论摆过三条路（zilu-sh/mneme#1），
brush 是唯一「可公开影响」的：

| 路线 | 可影响性 | 效率模型 | 兼容性 |
|---|---|---|---|
| 重编 MSYS2 bash | 不可（GNU C，fork 模型动不了） | 单点 builtin 加速 | 全兼容 |
| **brush-core** | **可**（开源 Rust，上游活跃，API 够用） | **全局异步零 fork** | 3%~4% 边缘差异 |
| 自研壳 | 完全可控 | 完全可控 | 从零开始 |

- brush-core 0.6.0 的接口已读源码确认够用：
  `ShellBuilder::builtin` / `Builtin<SE>` trait / `ExecutionContext`（stdin/stdout/stderr）/
  `Shell::run_string` / `Shell::run_script`
- **加法是我们自己的**：lish 只注册一个调度 builtin（`x_rt`），能力按自建 vtable 挂载，
  不吃上游插件机制。上游 0.x → 1.0 的变动只落在薄桥一层
- 已实测进宿主矩阵：macOS / ubuntu / windows CI 全绿（zilu-sh/mneme `feat/xpkg` 分支）

## 三根柱子

### 1. brush-core：壳引擎

- POSIX/bash 语义兼容 —— x-cmd 现有脚本照跑，边缘差异列清单逐个绕
- 异步运行时：命令编排与管道不靠 fork
- 对 brush-core 的依赖收敛在一层薄桥：**对内固定名字，对外允许上游 API 变**
  （照抄 zilu `src/bridge/lua_bridge.inc` 的模式）

### 2. zilu 与 awk：进程内嵌

走 xpkg 的「一份 core + 一份 shim」体系：

- 能力侧 `xpkg_vtable` 一个字不改
- lish 实现宿主侧 `xpkg_host_vtable`（变量读写 / 环境 / 标准 I/O）——
  stdio 取 `ExecutionContext` 那份（带当前命令的重定向），**不取** `Shell` 那份
- **zilu**（Zig + Luau sandbox 运行时，Zig std 作原生插件）作为内嵌脚本运行时 ——
  lua 五档 ABI（5.1 / 5.3 / 5.4 / 5.5 / Luau）里的 Luau 档先行
- **awk** 作为进程内能力 —— 脚本里最高频的 fork 源之一，内嵌后文本处理不再出进程
  （实现选型开放：Rust awk 实现 / C ABI 包装）

### 3. lisp 语法：语法树内核

- lisp 的读入器直接产出 shell 的 AST —— **S-expr 就是语法树，语法树是内核的一等公民**
- shell 命令与 lisp form 汇到同一 IR：可检查、可变换、可求值
- 由此拿到 shell 一直缺的东西：
  - **宏** —— 对命令与管道做元编程
  - 结构化的错误与静态检查
  - 把「脚本」当数据传（生成、变换、缓存求值计划）

## 架构

```
   shell 语法          lisp 读入器         lua（经 zilu）
       │                  │                  │
       ▼                  ▼                  ▼
 ┌────────────────────────────────────────────────┐
 │      lish 内核 = 语法树 + 求值器                 │
 │      （brush-core 异步执行引擎承载）              │
 └────────────────────────────────────────────────┘
       │ x_rt 调度 builtin（宿主侧 vtable）
       ▼
 xpkg shim → core（能力侧 vtable）
 zilu 运行时 │ awk 能力 │ sort/… │ sqlite / duckdb（经能力分发）
```

## 路线

| Phase | 内容 | 判据 |
|---|---|---|
| **P0** | **brush-core 起 lish 壳，注册 `x_rt`，载入 sortcore** | **✅ 已达成**（mneme#2 判据全过：macOS / ubuntu / windows CI 全绿） |
| P1 | zilu（Luau 档）内嵌；awk 选型 spike | lua 里调到 awk / sort 能力，零 fork |
| P2 | lisp 读入器 → AST：定 IR 与求值器，shell↔lisp 互操作 | 宏可用；变量 / 管道 / 重定向语义映射定案 |
| P3 | x-cmd 实战 | 核心引导脚本全量跑通 + 真实工作流性能对照 |

性能基线（zilu-sh/mneme 实测）：bash fork/exec 2.98 ms → builtin 944 ns（约 3000 倍）；
vtable 热路径 564.7 ns ≈ 静态直连。lish 的目标是把这个差距在真实工作流里兑现。

## 先例与差异

scsh（Scheme shell）、Es shell、Rash（Racket）证明过 homoiconic shell 成立。
lish 的差异：**bash 兼容底盘**（不另起一门语法生态）+ **进程内能力体系**（xpkg vtable）
+ **面向 x-cmd 生态落地**。

## 相关

- [zilu-sh/zilu](https://github.com/zilu-sh/zilu) —— 内嵌运行时（lish 是它的宿主之一；依赖方向：lish → zilu）
- [zilu-sh/mneme](https://github.com/zilu-sh/mneme) —— 宿主矩阵与 xpkg 架构（`feat/xpkg` 分支：
  `wiki/02-架构设计/xpkg-跨宿主原生能力架构.md`、`logs/2026-12-18-xpkg-宿主矩阵.tsv`）
- [reubeno/brush](https://github.com/reubeno/brush) —— 上游壳引擎，公开影响对象
- x-cmd —— 最终受益生态

## 发布

**v0.1.0** —— <https://github.com/zilu-sh/lish/releases/tag/v0.1.0>

**每个平台一个 tar.xz**（macOS / Linux 各两个架构 + Windows x64），
包里是 **两件**：

| | |
|---|---|
| **壳** | `lish` —— lish 本体 |
| **共享库** | `lish.so` —— **让宿主加载 lish**：载荷是「在宿主里跑一段 lish，把输出拿回来」<br>`zsh/lish.so`、`lua5.4/lish.so` —— zsh 与 lua 的桥（见下） |

```bash
# bash
export XPKG_LISH=$(pwd)/lish.so     # 桥要找 lish 本体
enable -f ./lish.so lish
echo 'echo hi' | lish

# sqlite
.load ./lish.so
select lish('echo hi');

# zsh
module_path=(./zsh); zmodload lish
# lua
package.cpath = './lua5.4/?.so'
print(require("lish").run('echo hi'))
```

**为什么 zsh 与 lua 要单独的 .so**：zsh 的 `featuresarray` 只在静态符号表里
（`nm -D` 是空的）、lua 的 C API 在静态链进去的可执行文件里 ⇒ 两者都
**没法在运行时解析**；而未定义符号在 Linux 上是致命的（会把别的宿主一起打死）
⇒ 这两段必须单独成 .so（Windows 上 PE 更严 ⇒ 连 lua 桥也不编）。

## 全功能：brush 的四块 + 我们自己的调度

| | |
|---|---|
| **brush-builtins** | 标准的那套（cd / export / test / …） |
| **brush-coreutils-builtins** | **内建 coreutils** —— `ls` / `cp` / `cat` …（同一个二进制里的另一个入口） |
| **brush-experimental-builtins** | `save` —— 把 shell 状态转成 JSON（查「作用域里到底有什么」就靠它） |
| **brush-interactive** | 交互层：readline / 补全 / 历史（终端用 reedline，管道用 minimal） |
| **我们自己的 `x_rt`** | 能力的调度入口 |

```bash
lish -c 'ls /tmp'          # 内建的 ls
lish -c 'save'             # 状态转 JSON
lish -c 'x_rt sort'        # 我们的调度
```

**依赖全部走 git、钉同一个 commit** —— crates.io 上的 brush-core 0.6.0 与仓里的 main
是**两个不同的 crate 实例** ⇒ 类型对不上（"multiple different versions of crate `brush_core`"）。

## 实现

```
src/
├── main.rs        起 brush shell、注册 builtin、跑脚本
├── builtin.rs     x_rt —— 唯一的调度 builtin
├── loader.rs      载 core .so，按能力侧 vtable 驱动
└── hostvtable.rs  宿主侧 vtable 的 brush 实现
docs/
└── x-cmd-compat.md   x-cmd 兼容性实测（lish vs bash）
```

**brush-core 自己零 builtin** —— 标准的那套（`export` / `.` / `test` / `eval`）
在 **`brush-builtins`** 里（0.3.0 正好配 `brush-core ^0.6.0`）。
少了它，连 source 都做不到。

```bash
cargo build --release
XPKG_CORE_SORT=/path/sortcore.so ./target/release/lish -c 'x_rt sort'
```

## 构建：Linux runner + ruzi 容器（不用 mac runner）

GitHub 的 macOS runner 要排队（实测等了 15 分钟没排上），而 **macOS 的产物在 Linux 上就能编**
—— zig 带目标平台的系统头文件与 `libSystem.tbd`。

```yaml
docker run --rm -v "$PWD:/src" -w /src -v lish-cargo:/cargo -e CARGO_HOME=/cargo \
  ghcr.io/sumimi-dev/ruzi cargo zigbuild --release --target aarch64-apple-darwin
```

**lish 不需要 wrapper，也不需要 framework 桩** —— 它是纯 Rust，没有 C++ 依赖，
也不用任何 framework（编出来的 macOS 二进制只导入 libSystem / libiconv）。
所以项目这边只有一份薄脚本：[scripts/macos-cross-build.sh](scripts/macos-cross-build.sh)。

实测（macOS arm64 本机验交叉产物）：

| | 原生编 | 交叉编（Linux + ruzi） |
|---|---|---|
| 能不能跑 | ✓ | ✓ |
| 导入符号数 | 170 | **264**（LLD 把死代码的引用也记进去了） |
| 启动中位数 | 4.1 ms | 3.7 ms（噪声内 —— lish 太小，dyld 那点绑定开销测不出来） |

**验证只能在目标系统上做** —— 交叉编出来的 macOS 二进制，Linux 上跑不了。
CI 只管「编出来」；能不能跑，由目标系统上的探针说话。

CI 现状（`.github/workflows/build.yml`）：**五个目标全绿，全在 Linux runner 上**
—— aarch64/x86_64 的 apple-darwin、aarch64/x86_64 的 linux-gnu、x86_64 的 windows-gnu。
**不用 mac runner**（它要排队）。

## 开放问题

- [ ] license（对齐 zilu？）
- [ ] awk 内嵌的实现选型
- [ ] lisp 方言核（自定小核 vs 现成 scheme 实现）
- [ ] brush-core 跟进策略（锁 0.6 vs 追 main）
- [ ] lisp 与 shell 的变量 / 作用域模型怎么合（lisp 里怎么读 `$VAR`）
