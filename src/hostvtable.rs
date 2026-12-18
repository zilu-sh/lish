//! 宿主侧 vtable 的 brush 实现。
//!
//! 这一层是**我们自己的契约**，不吃 brush 上游的 API：
//! 能力（core .so）要回写宿主的变量、读环境、拿标准输出，就调这张表。
//! 以后 brush-core 从 0.6 跳到 0.7/1.0，改动只落在本文件 ——
//! 这正是 zulu 对 lua 用 `lua_bridge.inc` 的那套办法（一份薄桥，名字固定）。
//!
//! ctx 指向 `HostCtx`。调用约定：
//! **能力只能在宿主调用期间回调，不能把 ctx 存起来** —— 和 C 的
//! 「借来的指针」一个道理。
//!
//! 标准 I/O 取的是 `ExecutionContext` 的那份，**不是** `Shell` 的那份 ——
//! 前者带着当前命令的重定向（`x_rt sort > file` 要落进 file），
//! 后者是 shell 默认的 fd 1。两者的差别是实测出来的。

use brush_core::{ExecutionContext, Shell, ShellVariable};
use std::ffi::{c_char, c_int, c_void, CStr};
use std::io::{Read, Write};

pub const XPKG_HOST_ABI: u32 = 1;
/// 64 位目标上这张表的大小（32 位是 36）。宿主填自己的 sizeof。
pub const XPKG_HOST_VTABLE_ABI_SIZE: u32 = 72;

type GetVarFn = unsafe extern "C" fn(*mut c_void, *const c_char, *mut c_char, usize) -> c_int;
type SetVarFn = unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char) -> c_int;
type ReadStdinFn = unsafe extern "C" fn(*mut c_void, *mut c_char, usize, *mut usize) -> c_int;
type WriteFn = unsafe extern "C" fn(*mut c_void, *const c_char, usize) -> c_int;

/// 能力回调时能碰到的东西。
pub struct HostCtx {
    pub shell: *mut Shell,
    pub stdout: Box<dyn Write>,
    pub stderr: Box<dyn Write>,
    pub stdin: Box<dyn Read>,
}

impl HostCtx {
    /// 从当前命令的执行上下文里取。
    pub fn new(context: &mut ExecutionContext<'_, brush_core::extensions::DefaultShellExtensions>) -> Self {
        // 先把 shell 的地址取出来（裸指针不留借用），再取带重定向的 I/O
        let shell: *mut Shell = &mut *context.shell;
        HostCtx {
            shell,
            stdout: Box::new(context.stdout()),
            stderr: Box::new(context.stderr()),
            stdin: Box::new(context.stdin()),
        }
    }
}

/// 和 core/sortcore.h 里的 `xpkg_host_vtable` 一一对应。
#[repr(C)]
pub struct XpkgHostVtable {
    pub abi_version: u32,
    pub struct_size: u32,
    pub ctx: *mut c_void,
    pub get_var: Option<GetVarFn>,
    pub set_var: Option<SetVarFn>,
    pub get_env: Option<GetVarFn>,
    pub set_env: Option<SetVarFn>,
    pub read_stdin: Option<ReadStdinFn>,
    pub write_stdout: Option<WriteFn>,
    pub write_stderr: Option<WriteFn>,
}

impl XpkgHostVtable {
    /// 造一张指向 `ctx` 的表。
    ///
    /// # Safety
    /// `ctx` 必须在能力回调期间一直活着；调用方（builtin）保证这一点。
    pub unsafe fn for_ctx(ctx: &mut HostCtx) -> Self {
        debug_assert_eq!(
            std::mem::size_of::<Self>(),
            XPKG_HOST_VTABLE_ABI_SIZE as usize,
            "宿主侧 vtable 的布局变了 —— C 头文件里的常量也要跟着改"
        );
        XpkgHostVtable {
            abi_version: XPKG_HOST_ABI,
            struct_size: std::mem::size_of::<Self>() as u32,
            ctx: ctx as *mut HostCtx as *mut c_void,
            get_var: Some(brush_get_var),
            set_var: Some(brush_set_var),
            get_env: Some(brush_get_env),
            set_env: Some(brush_set_env),
            read_stdin: Some(brush_read_stdin),
            write_stdout: Some(brush_write_stdout),
            write_stderr: Some(brush_write_stderr),
        }
    }
}

unsafe fn ctx_of<'a>(ctx: *mut c_void) -> &'a mut HostCtx {
    // SAFETY: 调用方保证 ctx 指向一个活着的 HostCtx（见 for_ctx 的说明）。
    unsafe { &mut *(ctx as *mut HostCtx) }
}

unsafe fn read_cstr(p: *const c_char) -> Option<String> {
    if p.is_null() {
        return None;
    }
    // SAFETY: 调用方保证是有效的 C 字符串。
    unsafe { CStr::from_ptr(p) }.to_str().ok().map(|s| s.to_owned())
}

/// 值拷进 buf（带 '\0'）；放不下返回 -1，不写 buf。
unsafe fn copy_out(s: &str, buf: *mut c_char, buflen: usize) -> c_int {
    if buflen == 0 {
        return -1;
    }
    let bytes = s.as_bytes();
    if bytes.len() + 1 > buflen {
        return -1;
    }
    // SAFETY: 调用方保证 buf 至少有 buflen 字节可写。
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, bytes.len());
        *buf.add(bytes.len()) = 0;
    }
    0
}

unsafe extern "C" fn brush_get_var(
    ctx: *mut c_void,
    name: *const c_char,
    buf: *mut c_char,
    buflen: usize,
) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    // SAFETY: ctx.shell 指向当前 shell（见 HostCtx::new）
    let shell = unsafe { &mut *ctx.shell };
    let Some(name) = (unsafe { read_cstr(name) }) else {
        return -1;
    };
    let Some((_, var)) = shell.env().get(&name) else {
        return -2; // 没有这个变量
    };
    let resolved = var.resolve_value(shell);
    let value = resolved.to_cow_str(shell);
    // SAFETY: 见 copy_out
    unsafe { copy_out(&value, buf, buflen) }
}

unsafe extern "C" fn brush_set_var(
    ctx: *mut c_void,
    name: *const c_char,
    value: *const c_char,
) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    // SAFETY: ctx.shell 指向当前 shell（见 HostCtx::new）
    let shell = unsafe { &mut *ctx.shell };
    let (Some(name), Some(value)) = (unsafe { read_cstr(name) }, unsafe { read_cstr(value) }) else {
        return -1;
    };
    match shell
        .env_mut()
        .set_global(name, ShellVariable::new(value.as_str()))
    {
        Ok(()) => 0,
        Err(_) => -2,
    }
}

unsafe extern "C" fn brush_get_env(
    ctx: *mut c_void,
    name: *const c_char,
    buf: *mut c_char,
    buflen: usize,
) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    // SAFETY: ctx.shell 指向当前 shell（见 HostCtx::new）
    let shell = unsafe { &mut *ctx.shell };
    let Some(name) = (unsafe { read_cstr(name) }) else {
        return -1;
    };
    // shell 里的「环境变量」= 已导出的那些；导出的没有再退回进程环境
    let exported = shell.env().iter_exported().find(|(n, _)| **n == name);
    if let Some((_, var)) = exported {
        let resolved = var.resolve_value(shell);
        let value = resolved.to_cow_str(shell);
        // SAFETY: 见 copy_out
        return unsafe { copy_out(&value, buf, buflen) };
    }
    match std::env::var(&name) {
        Ok(v) => {
            // SAFETY: 见 copy_out
            unsafe { copy_out(&v, buf, buflen) }
        }
        Err(_) => -2,
    }
}

unsafe extern "C" fn brush_set_env(
    ctx: *mut c_void,
    name: *const c_char,
    value: *const c_char,
) -> c_int {
    let _ = ctx;
    let (Some(name), Some(value)) = (unsafe { read_cstr(name) }, unsafe { read_cstr(value) }) else {
        return -1;
    };
    // 名字或值里有 '\0' 就没法设
    if name.contains('\0') || value.contains('\0') {
        return -2;
    }
    std::env::set_var(&name, &value);
    0
}

unsafe extern "C" fn brush_read_stdin(
    ctx: *mut c_void,
    buf: *mut c_char,
    buflen: usize,
    out_len: *mut usize,
) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    if out_len.is_null() || buflen == 0 {
        return -1;
    }
    let mut chunk = vec![0u8; buflen];
    let n = match ctx.stdin.read(&mut chunk) {
        Ok(n) => n,
        Err(_) => return -2,
    };
    // SAFETY: 调用方保证 buf 至少有 buflen 字节。
    unsafe {
        std::ptr::copy_nonoverlapping(chunk.as_ptr(), buf as *mut u8, n);
        *out_len = n;
    }
    0
}

unsafe extern "C" fn brush_write_stdout(ctx: *mut c_void, data: *const c_char, len: usize) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    let bytes = if data.is_null() {
        &[][..]
    } else {
        // SAFETY: 调用方保证 [data, data+len) 可读。
        unsafe { std::slice::from_raw_parts(data as *const u8, len) }
    };
    match ctx.stdout.write_all(bytes) {
        Ok(()) => len as c_int,
        Err(_) => -1,
    }
}

unsafe extern "C" fn brush_write_stderr(ctx: *mut c_void, data: *const c_char, len: usize) -> c_int {
    // SAFETY: 见 ctx_of
    let ctx = unsafe { ctx_of(ctx) };
    let bytes = if data.is_null() {
        &[][..]
    } else {
        // SAFETY: 调用方保证 [data, data+len) 可读。
        unsafe { std::slice::from_raw_parts(data as *const u8, len) }
    };
    match ctx.stderr.write_all(bytes) {
        Ok(()) => len as c_int,
        Err(_) => -1,
    }
}
