//! 唯一的 builtin：`x_rt` —— 总调度。
//!
//! 为什么只注册一个：上游 brush-core 还在 0.x，API 会动。
//! 业务逻辑全收敛在这一个 builtin 里，接口是我们自己的（vtable），
//! 上游怎么改都伤不到能力侧。

use crate::hostvtable::{HostCtx, XpkgHostVtable};
use crate::loader::{core_path, Core};
use brush_core::builtins::{Builtin, ContentOptions, ContentType, Invocation, ParseArgs, UsageError};
use brush_core::extensions::DefaultShellExtensions;
use brush_core::{Error, ExecutionContext, ExecutionResult};
use std::sync::OnceLock;

pub struct XRt {
    args: Vec<String>,
}

/// core 只载一次 —— dlopen 是最贵的一步，之后热路径只走 vtable。
static CORE: OnceLock<Result<Core, String>> = OnceLock::new();

fn core() -> Result<&'static Core, String> {
    CORE.get_or_init(|| {
        let p = core_path();
        Core::load(&p).map_err(|e| format!("{}: {e}", p.display()))
    })
    .as_ref()
    .map_err(|e| e.clone())
}

impl ParseArgs for XRt {
    fn content(name: &str, content_type: ContentType, _options: &ContentOptions) -> Result<String, Error> {
        Ok(match content_type {
            ContentType::ShortUsage => format!("{name} <能力> [参数...]"),
            ContentType::ShortDescription => format!("{name} —— 调度原生能力"),
            _ => format!(
                "{name} —— 调度原生能力\n\n\
                 能力来自 core .so（XPKG_CORE_SORT 指定，或 exe 旁边的 sortcore.so）。\n\
                 现在有：sort（读 stdin，按行排序，写 stdout）\n"
            ),
        })
    }

    fn parse(invocation: Invocation<'_>) -> Result<Self, UsageError> {
        let args = invocation.args().iter().map(|a| a.to_string()).collect();
        Ok(Self { args })
    }
}

impl Builtin<DefaultShellExtensions> for XRt {
    type Error = Error;

    async fn execute(
        self,
        mut context: ExecutionContext<'_, DefaultShellExtensions>,
    ) -> Result<ExecutionResult, Self::Error> {
        let cap = self.args.first().map(|s| s.as_str()).unwrap_or("");
        match dispatch(cap, &mut context) {
            Ok(()) => Ok(ExecutionResult::new(0)),
            Err(msg) => {
                use std::io::Write;
                let mut err = context.shell.stderr();
                let _ = writeln!(err, "x_rt: {msg}");
                Ok(ExecutionResult::new(1))
            }
        }
    }
}

fn dispatch(
    cap: &str,
    context: &mut ExecutionContext<'_, DefaultShellExtensions>,
) -> Result<(), String> {
    let core = core()?;

    // 宿主侧的上下文：变量走 shell，I/O 走**当前命令的那一份**（带重定向）
    let mut host_ctx = HostCtx::new(context);

    // 把宿主侧的表交给核心：能力要回写宿主变量，靠的就是它。
    // SAFETY: 能力只在本次调用期间回调，ctx 在这段时间里活着。
    let mut host = unsafe { XpkgHostVtable::for_ctx(&mut host_ctx) };
    core.bind_host(&mut host as *mut _ as *mut std::ffi::c_void)?;

    match cap {
        "sort" => {
            use std::io::{Read, Write};
            let mut input = Vec::new();
            host_ctx
                .stdin
                .read_to_end(&mut input)
                .map_err(|e| format!("读 stdin 失败: {e}"))?;
            let sorted = core.sort(&input)?;
            host_ctx
                .stdout
                .write_all(&sorted)
                .map_err(|e| format!("写 stdout 失败: {e}"))?;

            // 「能力 → 宿主」这一趟：让核心把第一行写进 shell 的变量里。
            // 宿主侧看到的就是作用域里多了一个变量。
            if let Some(first) = sorted.iter().position(|&b| b == b'\n') {
                let line = String::from_utf8_lossy(&sorted[..first]).to_string();
                core.put_var("XPKG_SORTED_FIRST", &line)?;
            }
            Ok(())
        }
        "" => Err("要哪个能力？比如：x_rt sort".into()),
        other => Err(format!("不认识的能力：{other}（现在有：sort）")),
    }
}
