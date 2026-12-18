//! 载 core（能力侧的那份 .so），按 vtable 驱动它。
//!
//! 和 C 侧的 shim 用的是同一套约定：
//!   - core 的路径从环境变量 `XPKG_CORE_SORT` 拿（和 C shim 同名）
//!   - `xpkg_core_init(abi, &vtable)` 交出能力侧的 vtable
//!   - 分配的缓冲区必须由 core 自己释放（`free_buf`）—— 不跨 CRT、跨堆

use libloading::{Library, Symbol};
use std::ffi::{c_char, c_void};
use std::path::PathBuf;

pub const XPKG_CORE_ABI: u32 = 1;
pub const XPKG_VTABLE_ABI_SIZE: u32 = 24;

/// 能力侧 vtable —— 和 core/sortcore.h 里的结构一一对应。
/// 函数指针用 Option 表示「可能为空」，和 C 的可空函数指针布局一致。
#[repr(C)]
#[derive(Clone, Copy)]
pub struct XpkgVtable {
    pub abi_version: u32,
    pub struct_size: u32,
    pub sort_lines: Option<
        unsafe extern "C" fn(buf: *const u8, len: usize, out: *mut *mut u8, out_len: *mut usize) -> i32,
    >,
    pub free_buf: Option<unsafe extern "C" fn(p: *mut u8, n: usize)>,
}

type CoreInitFn = unsafe extern "C" fn(abi: u32, out: *mut XpkgVtable) -> i32;
type CoreBindHostFn = unsafe extern "C" fn(host: *mut c_void) -> i32;
type CorePutVarFn = unsafe extern "C" fn(name: *const c_char, value: *const c_char) -> i32;

pub struct Core {
    // 库要活着 —— vtable 里的函数指针指向它的代码
    _lib: Library,
    pub vtable: XpkgVtable,
    bind_host: Option<CoreBindHostFn>,
    put_var: Option<CorePutVarFn>,
}

/// core 放在哪：先看环境变量，再看 exe 旁边。
pub fn core_path() -> PathBuf {
    if let Ok(p) = std::env::var("XPKG_CORE_SORT") {
        if !p.is_empty() {
            return PathBuf::from(p);
        }
    }
    match std::env::current_exe() {
        Ok(mut dir) => {
            dir.pop();
            let ext = if cfg!(target_os = "windows") { "dll" } else { "so" };
            dir.join(format!("sortcore.{ext}"))
        }
        Err(_) => PathBuf::from("sortcore.so"),
    }
}

impl Core {
    pub fn load(path: &std::path::Path) -> Result<Self, String> {
        // SAFETY: 我们只调自己 core 里那三个符号，签名与 core/sortcore.h 一致。
        unsafe {
            let lib = Library::new(path).map_err(|e| format!("dlopen({}): {e}", path.display()))?;

            let mut vtable: XpkgVtable = std::mem::zeroed();
            let init: Symbol<CoreInitFn> =
                lib.get(b"xpkg_core_init\0").map_err(|e| format!("找不到 xpkg_core_init: {e}"))?;
            let rc = init(XPKG_CORE_ABI, &mut vtable);
            if rc != 0 {
                return Err(format!("xpkg_core_init 返回 {rc}（ABI 不匹配？）"));
            }
            if vtable.abi_version != XPKG_CORE_ABI || vtable.struct_size != XPKG_VTABLE_ABI_SIZE {
                return Err(format!(
                    "vtable 对不上：abi={} size={}（要 {} / {}）",
                    vtable.abi_version, vtable.struct_size, XPKG_CORE_ABI, XPKG_VTABLE_ABI_SIZE
                ));
            }

            // 这两个是可选的：老 core 没有也照样能用。
            // 取出来就是函数指针 —— 别把 Symbol 存进结构体（它借着 lib，lib 就搬不动了）
            let bind_host: Option<CoreBindHostFn> =
                lib.get::<CoreBindHostFn>(b"xpkg_core_bind_host\0").ok().map(|s| *s);
            let put_var: Option<CorePutVarFn> =
                lib.get::<CorePutVarFn>(b"xpkg_core_put_var\0").ok().map(|s| *s);

            Ok(Core {
                _lib: lib,
                vtable,
                bind_host,
                put_var,
            })
        }
    }

    /// 把宿主侧的表交给核心（能力要回写宿主变量时靠它）。
    pub fn bind_host(&self, host: *mut c_void) -> Result<(), String> {
        match self.bind_host {
            Some(f) => {
                // SAFETY: host 指向调用方保证存活的那份表。
                let rc = unsafe { f(host) };
                if rc != 0 {
                    return Err(format!("xpkg_core_bind_host 返回 {rc}"));
                }
                Ok(())
            }
            None => Err("这个 core 没有 xpkg_core_bind_host（旧版本？）".into()),
        }
    }

    /// 让核心通过宿主侧的表写一个变量。
    pub fn put_var(&self, name: &str, value: &str) -> Result<(), String> {
        let f = self.put_var.ok_or("这个 core 没有 xpkg_core_put_var")?;
        let n = std::ffi::CString::new(name).map_err(|e| e.to_string())?;
        let v = std::ffi::CString::new(value).map_err(|e| e.to_string())?;
        // SAFETY: 两个 CString 在调用期间有效；core 只读不存。
        let rc = unsafe { f(n.as_ptr(), v.as_ptr()) };
        if rc != 0 {
            return Err(format!("xpkg_core_put_var 返回 {rc}"));
        }
        Ok(())
    }

    /// 排序：输入是字节，输出是 core 分配的缓冲区（用完必须交回给 core）。
    pub fn sort(&self, input: &[u8]) -> Result<Vec<u8>, String> {
        let sort = self
            .vtable
            .sort_lines
            .ok_or("vtable 里没有 sort_lines")?;
        let mut out: *mut u8 = std::ptr::null_mut();
        let mut out_len: usize = 0;
        // SAFETY: sort_lines 只读 input，写 out/out_len；缓冲区由 core 分配。
        let rc = unsafe { sort(input.as_ptr(), input.len(), &mut out, &mut out_len) };
        if rc != 0 {
            return Err(format!("sort_lines 返回 {rc}"));
        }
        if out.is_null() {
            return Ok(Vec::new());
        }
        let bytes = unsafe { std::slice::from_raw_parts(out, out_len) }.to_vec();
        // 交回给 core 释放 —— 不在宿主这边 free
        if let Some(free) = self.vtable.free_buf {
            unsafe { free(out, out_len) };
        }
        Ok(bytes)
    }
}
