//! **lish 作为共享库** —— 让 sqlite / lua / bash / zsh 这些宿主加载它。
//!
//! 载荷只有一个：**在宿主里跑一段 lish，把输出拿回来**。
//!
//! 为什么不复用 C 那套 shim：那份 shim 的载荷是「一个排序能力」——
//! 现在要的是 **lish 自己**。而且宿主入口全在 Rust 里，就不必再让一个 .so
//! 去 dlopen 另一个 .so（少一跳，少一份要分发的文件）。
//!
//! **宿主入口一览**：
//! | 宿主 | 入口符号 | 提供什么 |
//! |---|---|---|
//! | sqlite | `sqlite3_extension_init` | 函数 `lish(text)` → 输出 |
//! | lua | `luaopen_lish` | `lish.run(text)` → 输出 |
//! | bash | `lish_struct`（+ `lish_builtin_load`） | builtin `lish`：读 stdin → 跑 → 写 stdout |
//! | zsh | `setup_` / `features_` / … | 同上 |
//!
//! **lua 只用稳定子集**（`lua_newtable` / `lua_pushcclosure` / `lua_setfield` /
//! `lua_tolstring` / `lua_pushlstring`）—— 这几个在 5.1 到 5.5 与 Luau 上签名一致，
//! **一份 .so 通吃五档**，不必像 zulu 那样按 lua.h 编五遍。

pub mod builtin;
pub mod hostvtable;
pub mod loader;

use brush_core::extensions::DefaultShellExtensions;
use brush_core::Shell;
use std::ffi::{c_char, c_int, c_void, CStr, CString};

// ---------------------------------------------------------------------
// 载荷：跑一段 lish，把 stdout 收回来
// ---------------------------------------------------------------------

/// 起 shell 之前先把环境里**不是合法 UTF-8 的变量值**清掉。
///
/// brush 继承环境变量时用的是 `std::env::vars()` —— 它要求每个值都是合法 UTF-8，
/// 遇到一个不是的就 panic（Rust std 的行为：`into_string().unwrap()`）。
/// 实测能被打死的：某些 shell 会把 `_`（上一条命令的路径）写成带坏字节的值。
///
/// 与其让 shell 起不来，不如丢掉一个没人用的环境变量。
pub fn sanitize_env() {
    use std::ffi::OsString;
    let bad: Vec<OsString> = std::env::vars_os()
        .filter_map(|(k, v)| v.into_string().err().map(|_| k))
        .collect();
    for k in bad {
        eprintln!("lish: 环境变量 {:?} 的值不是合法 UTF-8，已丢掉", k);
        std::env::remove_var(k);
    }
}

/// 起一个**全功能**的 lish shell。
///
/// 全功能 = brush 的四块拼起来：
/// - **brush-builtins** —— 标准的那套（cd / export / test / …）
/// - **brush-coreutils-builtins** —— 内建 coreutils（ls / cp / mv …，经 bundled 的 shim 注册）
/// - **brush-experimental-builtins** —— 实验性 builtin（`save`：把 shell 状态转成 JSON）
/// - **交互层**（brush-interactive）—— readline / 补全 / 历史
/// 加上**我们自己的 `x_rt`** —— 能力的调度入口。
pub async fn build_shell() -> Result<Shell<DefaultShellExtensions>, String> {
    use brush_core::{ProfileLoadBehavior, RcLoadBehavior};

    // **coreutils 的 dispatch 表要先装上**（bundled 机制：命令先走 dispatch，
    // 找不到才走 PATH 里的外部程序）
    brush_shell::bundled::install_default_providers();

    let mut builtins = brush_builtins::default_builtins::<DefaultShellExtensions>(
        brush_builtins::BuiltinSet::BashMode,
    );
    // 实验性的（save 等）
    for (name, reg) in brush_experimental_builtins::experimental_builtins::<DefaultShellExtensions>() {
        builtins.insert(name, reg);
    }

    let mut shell = Shell::builder()
        .profile(ProfileLoadBehavior::Skip)
        .rc(RcLoadBehavior::Skip)
        .builtins(builtins)
        .builtin("x_rt", brush_core::builtins::Registration::of::<crate::builtin::XRt>())
        .build()
        .await
        .map_err(|e| format!("起 shell 失败：{e}"))?;

    // **coreutils 作为 shell 的 shim 注册进去** —— 这样脚本里的 `ls` 是内建的
    brush_shell::bundled::register_shims(&mut shell);
    Ok(shell)
}

/// 跑一段 lish，返回输出。
pub fn run_script(text: &str) -> Result<String, String> {

    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .map_err(|e| format!("起 tokio 失败：{e}"))?;

    rt.block_on(async {
        let mut shell = build_shell().await?;

        // **输出收进临时文件** —— 管道会死锁（先跑完再读，64 KB 就满），
        // 文件没有这个问题。
        let path = std::env::temp_dir().join(format!("lish-out-{}.txt", std::process::id()));
        let file = std::fs::File::create(&path).map_err(|e| format!("建临时文件失败：{e}"))?;
        shell.open_files_mut().set_fd(1, file.into());

        let params = shell.default_exec_params();
        let result = shell
            .run_string(text, &brush_core::SourceInfo::default(), &params)
            .await;

        let out = std::fs::read_to_string(&path).unwrap_or_default();
        let _ = std::fs::remove_file(&path);

        result.map_err(|e| format!("跑出错：{e}"))?;
        Ok(out)
    })
}

/// 读 stdin → 跑一遍 → 写 stdout（bash / zsh 的 builtin 用它）。
pub fn run_stdin_to_stdout() -> Result<(), String> {
    use std::io::{Read, Write};
    let mut input = String::new();
    std::io::stdin()
        .read_to_string(&mut input)
        .map_err(|e| format!("读 stdin 失败：{e}"))?;
    let out = run_script(&input)?;
    std::io::stdout()
        .write_all(out.as_bytes())
        .map_err(|e| format!("写 stdout 失败：{e}"))
}

// ---------------------------------------------------------------------
// C ABI —— 给 C 侧的宿主桥用（lua 那份就是 C 写的）
// ---------------------------------------------------------------------

/// **跑一段 lish，把输出交出来。**
///
/// 输出的缓冲区由这里分配，**调用方必须用 `lish_free` 释放**。
///
/// # Safety
/// `text` 必须是 `len` 字节的有效内存；`out` / `out_len` 必须是有效指针。
#[no_mangle]
pub unsafe extern "C" fn lish_run(
    text: *const c_char,
    len: usize,
    out: *mut *mut c_char,
    out_len: *mut usize,
) -> c_int {
    if text.is_null() || out.is_null() || out_len.is_null() {
        return -1;
    }
    // SAFETY: 调用方保证 text 指向 len 字节。
    let bytes = unsafe { std::slice::from_raw_parts(text as *const u8, len) };
    let script = String::from_utf8_lossy(bytes).to_string();
    match run_script(&script) {
        Ok(o) => {
            let boxed = o.into_bytes().into_boxed_slice();
            *out_len = boxed.len();
            // SAFETY: 所有权交给了调用方（lish_free 负责还回来）。
            *out = Box::into_raw(boxed) as *mut c_char;
            0
        }
        Err(_) => {
            *out = std::ptr::null_mut();
            *out_len = 0;
            -1
        }
    }
}

/// 释放 `lish_run` 给出的缓冲区。
///
/// # Safety
/// `p` / `len` 必须来自同一次 `lish_run` 调用。
#[no_mangle]
pub unsafe extern "C" fn lish_free(p: *mut c_char, len: usize) {
    if p.is_null() {
        return;
    }
    // SAFETY: 缓冲区是 lish_run 用 Box<[u8]> 分配的。
    drop(unsafe { Box::from_raw(std::slice::from_raw_parts_mut(p as *mut u8, len)) });
}

// ---------------------------------------------------------------------
// 运行时解析宿主提供的符号（不留在 .so 的未定义符号表里 ——
// Linux 上未定义符号是致命的，会把所有宿主一起打死）
// ---------------------------------------------------------------------

#[cfg(unix)]
mod hostsym {
    use std::ffi::c_void;
    extern "C" {
        fn dlsym(handle: *mut c_void, symbol: *const std::ffi::c_char) -> *mut c_void;
    }
    /// 宿主进程里已加载的符号（RTLD_DEFAULT）。
    pub fn lookup(name: &str) -> Option<*mut c_void> {
        let c = std::ffi::CString::new(name).ok()?;
        // SAFETY: RTLD_DEFAULT 是进程的全局作用域；只查不写。
        let p = unsafe { dlsym(std::ptr::null_mut(), c.as_ptr()) };
        if p.is_null() { None } else { Some(p) }
    }
}

#[cfg(windows)]
mod hostsym {
    use std::ffi::c_void;
    extern "system" {
        fn GetModuleHandleA(name: *const u8) -> *mut c_void;
        fn GetProcAddress(module: *mut c_void, name: *const u8) -> *mut c_void;
    }
    /// 宿主进程里已加载的符号（主模块的导出表）。
    pub fn lookup(name: &str) -> Option<*mut c_void> {
        let mut bytes = name.as_bytes().to_vec();
        bytes.push(0);
        // SAFETY: 传的是以 NUL 结尾的 C 字符串；GetModuleHandleA(NULL) 是主模块。
        let module = unsafe { GetModuleHandleA(std::ptr::null()) };
        if module.is_null() {
            return None;
        }
        let p = unsafe { GetProcAddress(module, bytes.as_ptr()) };
        if p.is_null() { None } else { Some(p) }
    }
}

/// 运行时解析一个函数指针。
macro_rules! host_fn {
    ($ty:ty, $name:expr) => {{
        $crate::hostsym::lookup($name).map(|p| {
            // SAFETY: 由宿主提供，签名按各宿主的公开 ABI。
            unsafe { std::mem::transmute::<*mut c_void, $ty>(p) }
        })
    }};
}

// ---------------------------------------------------------------------
// sqlite：注册函数 lish(text) → 输出
// ---------------------------------------------------------------------

/// `sqlite3_api_routines` —— 只声明用到的那几个，剩下的用填充占位。
///
/// **下标是 `offsetof` 量出来的**（不是数行数 —— 嵌套的函数指针类型会把计数带偏，
/// 实测数出来 91/110/116，权威值是 85/103/109）：
/// create_function = 45 · result_text = 85 · value_bytes = 103 · value_text = 109，
/// 总共 **270** 个指针（sizeof = 2160）。
///
/// **别用 dlsym 去找 sqlite 的符号** —— 扩展是被 sqlite 用 dlopen 加载的，
/// sqlite 自己的符号不在进程的全局作用域里（实测：dlsym 找不到，
/// 于是参数读成空串）。**要用就用宿主给的 api_routines。**
#[repr(C)]
pub struct SqliteApiRoutines {
    pub _pad0: [*mut c_void; 45],
    pub create_function: Option<
        unsafe extern "C" fn(
            *mut c_void,
            *const c_char,
            c_int,
            c_int,
            *mut c_void,
            Option<unsafe extern "C" fn(*mut c_void, c_int, *mut *mut c_void)>,
            Option<unsafe extern "C" fn(*mut c_void)>,
        ) -> c_int,
    >,
    pub _pad1: [*mut c_void; 85 - 45 - 1],
    pub result_text: Option<unsafe extern "C" fn(*mut c_void, *const c_char, c_int, *mut c_void)>,
    pub _pad2: [*mut c_void; 101 - 85 - 1],
    pub user_data: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub _pad2b: [*mut c_void; 103 - 101 - 1],
    pub value_bytes: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub _pad3: [*mut c_void; 109 - 103 - 1],
    pub value_text: Option<unsafe extern "C" fn(*mut c_void) -> *const u8>,
    pub _pad4: [*mut c_void; 270 - 109 - 1],
}

/// sqlite 的标量函数：`lish(text)` → 跑一遍，把输出还回去。
unsafe extern "C" fn sqlite_lish_fn(
    ctx: *mut c_void,
    _argc: c_int,
    argv: *mut *mut c_void,
) {
    // **api_routines 从 user_data(ctx) 取** —— sqlite 传给 xFunc 的只有
    // (ctx, argc, argv) 三个参数；注册时放进 pAppData 的那份要用
    // sqlite3_user_data 才拿得到。（早先误把 pAppData 当第四个参数传进来 ⇒ SIGBUS。）
    // **api_routines 从静态里拿** —— sqlite 传给 xFunc 的只有 (ctx, argc, argv)，
    // 而 ctx 是 sqlite3_context、不是那张表；pAppData 要 sqlite3_user_data 才读得到，
    // 可那本身又是一张表里的函数 —— 鸡生蛋。**扩展在一个进程里只装一次**，
    // 所以 init 时存一份就行。
    let api_ptr = SQLITE_API.load(std::sync::atomic::Ordering::Relaxed);
    if api_ptr.is_null() {
        return; // 拿不到 api —— 什么都不做
    }
    let api = unsafe { &*api_ptr };
    let text = unsafe {
        match (api.value_text, api.value_bytes) {
            (Some(text_fn), Some(bytes_fn)) => {
                let p = text_fn(*argv);
                let n = bytes_fn(*argv);
                if p.is_null() || n <= 0 {
                    String::new()
                } else {
                    let bytes = std::slice::from_raw_parts(p, n as usize);
                    String::from_utf8_lossy(bytes).to_string()
                }
            }
            _ => String::new(),
        }
    };

    let out = run_script(&text).unwrap_or_else(|e| format!("lish: {e}"));

    unsafe {
        let api = &*api;
        if let Some(f) = api.result_text {
            let bytes = out.as_bytes();
            // **destructor 传 SQLITE_TRANSIENT**（= (destructor)-1，意思是「复制一份」）。
            // 传 NULL 的话 sqlite 不复制，只记下指针 —— 我们这个 Rust 字符串
            // 一返回就没了，sqlite 之后读的是野内存（实测：输出是乱码）。
            f(
                ctx,
                bytes.as_ptr() as *const c_char,
                bytes.len() as c_int,
                (-1isize) as *mut c_void,
            );
        }
    }
}

/// api_routines 的那一份 —— init 时存，函数里取。
static SQLITE_API: std::sync::atomic::AtomicPtr<SqliteApiRoutines> =
    std::sync::atomic::AtomicPtr::new(std::ptr::null_mut());

/// **sqlite 的扩展入口** —— `.load ./lish.so` 走这里。
///
/// # Safety
/// 由 sqlite 调用；`p_api` 必须是有效的 api_routines 指针。
#[no_mangle]
pub unsafe extern "C" fn sqlite3_extension_init(
    db: *mut c_void,
    _pz_err: *mut *mut c_char,
    p_api: *mut SqliteApiRoutines,
) -> c_int {
    let api = unsafe { &*p_api };
    SQLITE_API.store(p_api, std::sync::atomic::Ordering::Relaxed);
    if let Some(create) = api.create_function {
        let name = CString::new("lish").unwrap();
        // SAFETY: db 是 sqlite 给的库句柄；name 是 CString；
        // 函数的第四个参数（xFunc 的 pAppData）我们回传 api_routines。
        unsafe {
            create(
                db,
                name.as_ptr(),
                1,
                1, // SQLITE_UTF8
                p_api as *mut c_void,
                Some(sqlite_lish_fn),
                None,
            );
        }
    }
    0
}

// ---------------------------------------------------------------------
// lua / zsh 的入口在 **C 桥** 里（shim/lish_lua.c、shim/lish_zsh.c）——
// 它们的宿主符号（lua_* / zsh 的 featuresarray）**dlsym 不到**
// （lua 是静态链进可执行文件的；zsh 的只在静态符号表里），
// 而 Rust 做不出弱符号、未定义符号在 Linux 上会把别的宿主一起打死。
// 详见那两个 C 文件顶上的说明。
// ---------------------------------------------------------------------

// ---------------------------------------------------------------------
// bash：lish_struct（builtin 本体）+ lish_builtin_load
// ---------------------------------------------------------------------

#[repr(C)]
struct WordDesc {
    word: *mut c_char,
    flags: c_int,
}

#[repr(C)]
struct WordList {
    next: *mut WordList,
    word: *mut WordDesc,
}

/// bash 的 `struct builtin` —— 六个字段，三个版本一字不差。
#[repr(C)]
struct BuiltinB {
    name: *mut c_char,
    function: *mut c_void,
    flags: c_int,
    long_doc: *mut *const c_char,
    short_doc: *const c_char,
    handle: *mut c_char,
}

unsafe extern "C" fn bash_lish_builtin(_words: *mut WordList) -> c_int {
    match run_stdin_to_stdout() {
        Ok(()) => 0,
        Err(e) => {
            eprintln!("lish: {e}");
            1
        }
    }
}

/// **bash 的入口** —— `enable -f ./lish.so lish` 找的就是这个符号。
#[no_mangle]
pub static mut lish_struct: BuiltinB = BuiltinB {
    name: b"lish\0".as_ptr() as *mut c_char,
    function: bash_lish_builtin as *mut c_void,
    flags: 0x01,
    long_doc: std::ptr::null_mut(),
    short_doc: b"run lish\0".as_ptr() as *const c_char,
    handle: std::ptr::null_mut(),
};

/// bash 4.4+ 的可选加载钩子（返回 0 = 加载失败）。
///
/// # Safety
/// 由 bash 调用。
#[no_mangle]
pub unsafe extern "C" fn lish_builtin_load(_name: *mut c_char) -> c_int {
    1
}
