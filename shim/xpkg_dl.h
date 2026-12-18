/* xpkg_dl.h —— 动态加载的可移植封装
 *
 * POSIX 用 dlopen/dlsym，Windows 用 LoadLibrary/GetProcAddress。
 * 两者对"符号是否已定义"的处理也不同：POSIX 可用弱符号，MSVC 没有
 * __attribute__((weak)) —— 所以 Windows 上不编 zsh 段（见 build.sh 的 NOZSH）。
 *
 * 所有跨宿主符号一律走这里解析，**不留在 .so 的未定义符号表里** ——
 * Linux 上未定义符号是致命的（bash / zsh / sqlite 会被 python 的
 * PyErr_SetString 一起打死）。
 */
#ifndef XPKG_DL_H
#define XPKG_DL_H

#if defined(_WIN32)
#  include <windows.h>
   typedef void *xpkg_handle_t;
#  define XPKG_DLOPEN(p)   ((xpkg_handle_t)LoadLibraryA(p))
#  define XPKG_DLSYM(h, s) GetProcAddress((HMODULE)(h), (s))
#  define XPKG_DLDEFAULT() ((xpkg_handle_t)GetModuleHandleA(NULL))
#  define XPKG_DLERROR()   "LoadLibrary/GetProcAddress 失败"
#else
#  include <dlfcn.h>
   typedef void *xpkg_handle_t;
#  define XPKG_DLOPEN(p)   dlopen((p), RTLD_LOCAL|RTLD_NOW)
#  define XPKG_DLSYM(h, s) dlsym((h), (s))
#  define XPKG_DLDEFAULT() dlopen(NULL, RTLD_NOW|RTLD_GLOBAL)
#  define XPKG_DLERROR()   dlerror()
#endif

#endif
