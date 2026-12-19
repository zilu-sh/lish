/* xpkgsort 的 **lua 桥** —— 一个只给 lua 用的 .so。
 *
 * **为什么单独一个 .so**（而别的那几个宿主共用一份 shim）：
 *
 *   lua 的 C API 符号（lua_*）在宿主进程里 **dlsym 不到** —— 发行版给的 lua
 *   常常是静态链进可执行文件的，符号既不在导出表里、也不在全局作用域里。
 *   而扩展的常规做法就是**留着未定义符号**，由宿主（lua 自己）来解析。
 *
 *   ⇒ 这份 .so 里带着 lua_* 的未定义符号，**只会被 lua 加载** ——
 *   这正是所有 lua 扩展的样子。（我们那份「一份 shim 通吃多宿主」的 .so 里
 *   **不能**有 lua 段：Linux 上未定义符号是致命的，会把 bash / zsh / sqlite
 *   一起打死。）
 *
 * **五档 ABI**（5.1 / 5.3 / 5.4 / 5.5 / Luau）？本桥只用**稳定子集**
 *   （lua_newtable / lua_pushcclosure / lua_setfield / lua_tolstring / lua_pushstring），
 *   这几个在五档上签名一致 ⇒ **一份 .so 通吃五档**，不必按 lua.h 编五遍。
 *
 * 载荷：`xsort(text)` → 排序后的文本（走能力侧 vtable，与别的宿主同一份 core）。
 *
 * 编译（对着某个 lua 版本的头文件）：
 *   cc -shared -fPIC -I <lua 头文件目录> -o xpkgsort-lua.so shim/xpkgsort_lua.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

#include "lua.h"
#include "lauxlib.h"

#include "sortcore.h"

/* —— 能力侧：core 的 vtable（与别的宿主同一份 core）—— */

static int (*g_sort)(const char *, size_t, char **, size_t *);
static void (*g_free)(char *, size_t);
static void *g_lib;

/* core 在哪：环境变量优先，否则找 exe 旁边的 sortcore.so */
static void *find_core(void) {
    const char *env = getenv("XPKG_CORE_SORT");
    char path[4096];
    void *h = NULL;

    if (env && *env) {
        h = dlopen(env, RTLD_NOW | RTLD_LOCAL);
        if (!h) fprintf(stderr, "xpkgsort_lua: dlopen(%s): %s\n", env, dlerror());
        return h;
    }
    {
        char exe[4096];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n > 0) {
            exe[n] = 0;
            char *slash = strrchr(exe, '/');
            if (slash) {
                *slash = 0;
                snprintf(path, sizeof(path), "%s/sortcore.so", exe);
                h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
                if (!h) {
                    snprintf(path, sizeof(path), "%s/sortcore.dylib", exe);
                    h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
                }
            }
        }
    }
    return h;
}

static int load_core(void) {
    if (g_sort) return 0;
    g_lib = find_core();
    if (!g_lib) return -1;

    int (*init)(uint32_t, xpkg_vtable *) =
        (int (*)(uint32_t, xpkg_vtable *))dlsym(g_lib, "xpkg_core_init");
    if (!init) {
        fprintf(stderr, "xpkgsort_lua: core 里没有 xpkg_core_init\n");
        return -1;
    }
    xpkg_vtable vt;
    memset(&vt, 0, sizeof vt);
    if (init(XPKG_CORE_ABI, &vt) != 0) {
        fprintf(stderr, "xpkgsort_lua: core 的 ABI 对不上\n");
        return -1;
    }
    g_sort = vt.sort_lines;
    g_free = vt.free_buf;
    if (!g_sort || !g_free) {
        fprintf(stderr, "xpkgsort_lua: core 的 vtable 不全\n");
        return -1;
    }
    return 0;
}

/* —— lua 的入口 —— */

/** xsort(text) → 排序后的文本 */
static int xsort_lua(lua_State *L) {
    size_t len = 0;
    const char *text = luaL_checklstring(L, 1, &len);

    if (load_core() != 0) {
        lua_pushnil(L);
        lua_pushstring(L, "core 载入失败");
        return 2;
    }
    char *out = NULL;
    size_t outlen = 0;
    if (g_sort(text, len, &out, &outlen) != 0) {
        lua_pushnil(L);
        lua_pushstring(L, "排序失败");
        return 2;
    }
    lua_pushlstring(L, out, outlen);
    if (out) g_free(out, outlen);
    return 1;
}

static const luaL_Reg xpkgsort_fns[] = {
    {"xsort", xsort_lua},
    {NULL, NULL},
};

/**
 * lua 的模块入口 —— `require("xpkgsort")` 走这里。
 *
 * # Safety
 * 由 lua 调用；`L` 必须是有效的 lua_State。
 */
int luaopen_xpkgsort(lua_State *L) {
    // **不用 luaL_newlib** —— 它会做**版本检查**（luaL_checkversion_），
    // 于是「一份 .so 通吃五档」就不成立（实测：5.4 编的 .so 载进 5.3 会被拒：
    // "version mismatch: app. needs 504.0, Lua core provides 503.0"）。
    // ⇒ 手工建表：**只用稳定子集**，不带任何版本检查。
    lua_newtable(L);
    lua_pushcclosure(L, xsort_lua, 0);
    lua_setfield(L, -2, "xsort");
    return 1;
}
