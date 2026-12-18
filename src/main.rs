//! lish —— brush-core 的壳，加上我们自己的原生能力调度。
//!
//! 为什么自己写这个壳，而不是等 brush 上游出插件机制：
//! 上游还在 0.x，接口会动。我们只注册**一个** builtin（`x_rt`），
//! 能力一律通过自己的 vtable 契约接进来 —— 上游怎么改都伤不到能力侧。
//!
//! 用法：
//!   lish script.sh [args...]       跑脚本
//!   lish -c 'x_rt sort'            跑一条命令
//!   XPKG_CORE_SORT=/path/sortcore.so 指定 core（默认取 exe 旁边的 sortcore.so）

mod builtin;
mod hostvtable;
mod loader;

use brush_core::builtins::Registration;
use brush_core::{ProfileLoadBehavior, RcLoadBehavior, Shell};
use std::ffi::OsString;
use std::process::ExitCode;

/// 起 shell 之前先把环境里**不是合法 UTF-8 的变量值**清掉。
///
/// brush 继承环境变量时用的是 `std::env::vars()` —— 它要求每个值都是合法 UTF-8，
/// 遇到一个不是的就 panic（Rust std 的行为：`into_string().unwrap()`）。
/// 实测能被打死的：某些 shell 会把 `_`（上一条命令的路径）写成带坏字节的值。
///
/// 与其让 shell 起不来，不如丢掉一个没人用的环境变量。
fn sanitize_env() {
    let bad: Vec<OsString> = std::env::vars_os()
        .filter_map(|(k, v)| v.into_string().err().map(|_| k))
        .collect();
    for k in bad {
        eprintln!("lish: 环境变量 {:?} 的值不是合法 UTF-8，已丢掉", k);
        std::env::remove_var(k);
    }
}

#[tokio::main]
async fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    if argv.is_empty() {
        eprintln!("用法：lish <脚本> [参数...] | lish -c '命令'");
        return ExitCode::from(2);
    }

    sanitize_env();

    // brush-core 自己没有 builtin —— 标准的那一套（export / unset / . / eval…）
    // 在 brush-builtins 里。我们把它装上，再加自己那一个调度 builtin。
    let builtins = brush_builtins::default_builtins::<brush_core::extensions::DefaultShellExtensions>(
        brush_builtins::BuiltinSet::BashMode,
    );

    let mut shell = match Shell::builder()
        .profile(ProfileLoadBehavior::Skip)
        .rc(RcLoadBehavior::Skip)
        .builtins(builtins)
        .builtin("x_rt", Registration::of::<builtin::XRt>())
        .build()
        .await
    {
        Ok(s) => s,
        Err(e) => {
            eprintln!("lish: 起 shell 失败: {e}");
            return ExitCode::from(1);
        }
    };

    let result = if argv[0] == "-c" {
        let cmd = argv.get(1).cloned().unwrap_or_default();
        shell.run_dash_c_command(cmd).await
    } else {
        shell.run_script(&argv[0], argv[1..].iter().cloned()).await
    };

    match result {
        Ok(r) => {
            let code: u8 = r.exit_code.into();
            ExitCode::from(code)
        }
        Err(e) => {
            eprintln!("lish: {e}");
            ExitCode::from(1)
        }
    }
}
