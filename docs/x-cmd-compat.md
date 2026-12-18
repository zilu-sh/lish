# x-cmd 兼容性实测（lish vs bash）

> 2026-12-18 实测。环境：macOS arm64，brush-core 0.6.0 + brush-builtins 0.3.0，
> x-cmd v7（`~/.x-cmd.root`，脚本 518 行 POSIX sh）。

---

## 一句话

**引导脚本跑通了，`x ls` 这类常用命令能用；`x cat` 还不通。**
brush 与 bash 逐条比对下来，**shell 语言本身不是问题** ——
差的是 x-cmd 用到的两个**约定**。

---

## 先决条件：brush-core 自己**一个 builtin 都没有**

`brush-core` 0.6.0 里**没有任何 builtin 实现** —— `export` / `unset` / `.` / `eval` /
`test` / `local` 全都不存在，全靠 PATH 上的外部程序。

**没有它们，x-cmd 的引导脚本根本跑不起来**（连 `.` 都没有，source 不了）。

⇒ 必须加 **`brush-builtins`**（0.3.0 正好依赖 `brush-core ^0.6.0`，是配对的）：

```rust
let builtins = brush_builtins::default_builtins::<DefaultShellExtensions>(
    brush_builtins::BuiltinSet::BashMode,
);
Shell::builder().builtins(builtins).builtin("x_rt", …)
```

---

## 跑通了的部分

```
$ lish -c '. ~/.x-cmd.root/X; command -v x'
x
```

**引导脚本零错误跑完**（`~/.x-cmd.root/X` → `v/x7/X` → `mod/xrc/latest`），
`x ls`、`x cat` 之外的常用命令**能用**（跟 bash 输出一样）。

## 逐条比对（lish ≡ bash）

| 特性 | 结果 |
|---|---|
| 输入重定向 `<` | ✓ 一致 |
| `export` / `unset` / `eval` / `local` / `.` / `source` | ✓ 一致 |
| `test` / `[`（含 `!`、数值比较） | ✓ 一致（连报错格式都一样：`[: : integer expression expected`） |
| alias 展开（含**带冒号的名字**） | ✓ 一致 —— 但**前提是 `shopt -s expand_aliases`** |
| `set -o` / `set +o` / pipefail | ✓ 一致 |

**alias 那条值得单说**：x-cmd 的模块加载机制是一组**带冒号的 alias**
（`alias xrc:mod=___x_cmd_source_inner`），而 bash 默认**只在交互 shell 里展开 alias**。
x-cmd 的引导第 73 行有 `shopt -s expand_aliases` —— brush 也认这个选项，
两边都靠它才展开。**这条是 x-cmd 与 shell 的耦合点，不是 brush 的缺口。**

---

## 还没通的：`x cat`

```
bash : x cat --help  →  打出 x-cmd 模块自己的帮助（模块加载成功）
lish : x cat --help  →  什么都没有（3 次 `error: command not found: `，命令名是空的）
```

**已排除**：环境变量（两边 9 个 `___X_CMD*` 完全一致）、alias 机制、输入重定向、
test 语义、`set`/pipefail。

**嫌疑**（下一个查这里）：

1. **`local IFS=" $___X_CMD_UNSEENCHAR_NEWLINE"`** —— x-cmd 用**私用区字符当换行**，
   brush 的 IFS 处理可能与之不合。
2. **brush 的 `set` builtin 与 bash 语义不同** —— bash 的 `set` 列变量，brush 的似乎列函数。

---

## 对路线选择的意义

Windows 上没有能 loadable builtins 的 bash。
**lish 能跑 x-cmd 的引导脚本** ⇒ 这条路线可行 —— 但要先把上面那个缺口补上。
缺口是**约定层**的（冒号 alias + unseen char 的 IFS），两条路可走：
**要么 brush 补，要么 x-cmd 换个写法。**

---

## 相关

- [mneme#6](https://github.com/zilu-sh/mneme/issues/6) —— 这个 issue 的现场
- [mneme 调研汇总](https://github.com/zilu-sh/mneme/blob/main/wiki/02-架构设计/xpkg-调研汇总.md)
