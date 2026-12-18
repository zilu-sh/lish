//! lish —— **brush 的全功能版**，加上我们自己的原生能力调度。
//!
//! 全功能 = brush 的四块：
//! - brush-builtins（标准的那套）
//! - brush-coreutils-builtins（内建 coreutils：ls / cp / mv …）
//! - brush-experimental-builtins（`save`：把 shell 状态转成 JSON）
//! - brush-interactive（readline / 补全 / 历史）
//! 加上**我们自己的 `x_rt`** —— 能力的调度入口。
//!
//! 用法：
//!   lish                交互
//!   lish script.sh      跑脚本
//!   lish -c 'cmd'       跑一条命令

use brush_interactive::{InteractiveShell, ReedlineInputBackend, ShellRef, UIOptions};
use std::process::ExitCode;

#[tokio::main]
async fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();

    lish::sanitize_env();

    // **先把内建 coreutils 的注册表装上**（幂等）——
    // 必须在 dispatch 之前：dispatch 要查这张表
    brush_shell::bundled::install_default_providers();

    // **内建 coreutils 的 dispatch** —— 它们是「同一个二进制里的另一个入口」：
    // 脚本里的 `ls` 会走到 `--invoke-bundled` 那条路，由应用层接住并就地执行。
    // （brush 自己的 app 就是这么做的，见 brush-shell 的 entry::run。）
    if let Some(code) = brush_shell::bundled::maybe_dispatch() {
        return ExitCode::from(code as u8);
    }

    let shell = match lish::build_shell().await {
        Ok(s) => s,
        Err(e) => {
            eprintln!("lish: {e}");
            return ExitCode::from(1);
        }
    };
    let shell_ref = ShellRef::new(tokio::sync::Mutex::new(shell));

    // —— 交互（readline / 补全 / 历史）——
    // **终端才用 reedline**；不是终端（管道 / CI）就用 minimal 后端 ——
    // brush 自己的 app 也是这么分的。
    if argv.is_empty() {
        use std::io::IsTerminal;
        let ui = UIOptions::default();
        let options = brush_interactive::InteractiveOptions::default();

        if std::io::stdin().is_terminal() {
            let mut input = match ReedlineInputBackend::new(&ui, &shell_ref) {
                Ok(i) => i,
                Err(e) => {
                    eprintln!("lish: {e}");
                    return ExitCode::from(1);
                }
            };
            let mut interactive = match InteractiveShell::new(&shell_ref, &mut input, &options) {
                Ok(i) => i,
                Err(e) => {
                    eprintln!("lish: {e}");
                    return ExitCode::from(1);
                }
            };
            if let Err(e) = interactive.run_interactively().await {
                eprintln!("lish: {e}");
                return ExitCode::from(1);
            }
        } else {
            let mut input = brush_interactive::MinimalInputBackend;
            let mut interactive = match InteractiveShell::new(&shell_ref, &mut input, &options) {
                Ok(i) => i,
                Err(e) => {
                    eprintln!("lish: {e}");
                    return ExitCode::from(1);
                }
            };
            if let Err(e) = interactive.run_interactively().await {
                eprintln!("lish: {e}");
                return ExitCode::from(1);
            }
        }
        return ExitCode::SUCCESS;
    }

    // —— 脚本 / -c ——
    let result = {
        let mut shell = shell_ref.lock().await;
        if argv[0] == "-c" {
            let cmd = argv.get(1).cloned().unwrap_or_default();
            shell.run_dash_c_command(cmd).await
        } else {
            shell.run_script(&argv[0], argv[1..].iter().cloned()).await
        }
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
