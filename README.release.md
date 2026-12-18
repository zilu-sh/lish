# lish

**Lisp shell** —— 长在 brush-core 上的 homoiconic shell。

## 里面有什么

| 路径 | 是什么 | 谁加载它 |
|---|---|---|
| `lish` | 壳本体 —— **brush 的全功能版** | —— |
| `lish.so` | **lish 的共享库** —— 载荷是「在宿主里跑一段 lish，把输出拿回来」 | bash（`enable -f`）、sqlite（`.load`） |
| `zsh/lish.so` | zsh 的桥 | zsh（`zmodload`，module_path 指这个目录） |
| `lua5.4/lish.so` | lua 的桥 | lua（`require("lish")`，package.cpath 指这个目录） |

**全功能 = brush 的四块**：标准 builtin + **内建 coreutils**（ls / cp / cat …）+
**`save`**（把 shell 状态转成 JSON）+ **交互层**（readline / 补全 / 历史），
再加上我们自己的 `x_rt`（能力的调度入口）。

**为什么 zsh 与 lua 要单独的 .so**：zsh 的 `featuresarray` 只在静态符号表里
（`nm -D` 是空的）、lua 的 C API 在静态链进去的可执行文件里 ⇒ 两者都**没法在运行时解析**；
而未定义符号在 Linux 上是致命的（会把别的宿主一起打死）⇒ 这两段必须单独成 .so。

## 怎么用

```bash
# 壳
./lish -c 'x_rt sort'
./lish script.sh

# bash —— 读 stdin → 跑 → 写 stdout
export XPKG_LISH=$(pwd)/lish.so     # 桥要找 lish 本体
enable -f ./lish.so lish
echo 'echo hi' | lish

# sqlite
.load ./lish.so
select lish('echo hi');

# zsh
export XPKG_LISH=$(pwd)/lish.so
module_path=(./zsh); zmodload lish; echo 'echo hi' | lish

# lua
package.cpath = './lua5.4/?.so'
print(require("lish").run('echo hi'))
```

**验证只能在目标系统上做** —— 交叉编出来的 macOS 二进制，Linux 上跑不了。
