/* dl_port.h —— dlopen/dlsym 的可移植封装。
 *
 * POSIX 用 dlopen/dlsym；Windows 没有 dlfcn.h ⇒ 用 LoadLibrary/GetProcAddress。
 *
 * 用途：宿主桥（zsh / lua）要 dlopen lish 本体（Rust 的 cdylib）。
 */
#ifndef LISH_DL_PORT_H
#define LISH_DL_PORT_H

#if defined(_WIN32)
#  include <windows.h>
#  define XP_DLOPEN(p)  ((void *)LoadLibraryA(p))
#  define XP_DLSYM(h, s) ((void *)GetProcAddress((HMODULE)(h), (s)))
#  define XP_DLERROR()  "LoadLibrary/GetProcAddress 失败"
#else
#  include <dlfcn.h>
#  define XP_DLOPEN(p)  dlopen((p), RTLD_NOW | RTLD_LOCAL)
#  define XP_DLSYM(h, s) ((void *)dlsym((h), (s)))
#  define XP_DLERROR()  dlerror()
#endif

#endif
