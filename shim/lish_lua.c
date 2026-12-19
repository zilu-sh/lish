/* lish 的 lua 桥 —— 一个小小的 .so，给 lua 宿主加载。
 *
 * **为什么 lua 要单独一个 .so**（而别的那几个宿主共用一份）：
 *
 *   lua 的 C API 符号（lua_newtable / lua_pushcclosure …）在宿主进程里
 *   **dlsym 不到** —— 发行版给的 lua 常常是静态链进可执行文件的，
 *   符号既不在导出表里、也不在全局作用域里。
 *   而扩展的常规做法就是**留着未定义符号**，由宿主（lua 自己）来解析。
 *
 *   ⇒ 所以 lua 这份**必须**是一个只给 lua 用的 .so：它带着 lua_* 的
 *   未定义符号，只会被 lua 加载 —— 这正是所有 lua 扩展的样子。
 *   （我们那份「一份 shim 通吃多宿主」的 .so 里**不能**有 lua 段：
 *   Linux 上未定义符号是致命的，会把 bash / zsh / sqlite 一起打死。）
 *
 *   五档 ABI（5.1 / 5.3 / 5.4 / 5.5 / Luau）要按各自的 lua.h 编五遍 ——
 *   和 zulu 的薄桥是同一件事。
 *
 * 载荷：**lish.run(text) → 输出**。
 *
 * 编译（对着某个 lua 版本）：
 *   cc -shared -fPIC -I <lua 头文件目录> -o lish-lua54.so shim/lish_lua.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dl_port.h"
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"

/* —— lish 本体（Rust 的 cdylib）—— */

typedef int (*lish_run_fn)(const char *, size_t, char **, size_t *);
typedef void (*lish_free_fn)(char *, size_t);

static lish_run_fn g_run;
static lish_free_fn g_free;
static void *g_lib;

/* lish 的 cdylib 在哪：环境变量优先，否则找 exe 旁边的 lish.so */

/* 当前进程的可执行文件路径 —— Windows 没有 readlink ⇒ 用 GetModuleFileNameA */
static void exe_path(char *out, size_t cap) {
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    if (n == 0) out[0] = 0;
    out[cap - 1] = 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0) { out[0] = 0; return; }
    out[n] = 0;
#endif
}

static void *find_lish(void) {
    const char *env = getenv("XPKG_LISH");
    char path[4096];
    void *h = NULL;

    if (env && *env) {
        h = XP_DLOPEN(env);
        if (!h) fprintf(stderr, "lish_lua: dlopen(%s): %s\n", env, XP_DLERROR());
        return h;
    }

    /* exe 旁边的 lish.so / lish.dylib */
    {
        char exe[4096];
        exe_path(exe, sizeof(exe));
        if (exe[0]) {
            char *slash = strrchr(exe, '/');
            if (slash) {
                *slash = 0;
                snprintf(path, sizeof(path), "%s/lish.so", exe);
                h = XP_DLOPEN(path);
                if (!h) {
                    snprintf(path, sizeof(path), "%s/lish.dylib", exe);
                    h = XP_DLOPEN(path);
                }
                if (!h) {
                    /* 上一级目录（布局：out/zsh/lish.so 与 out/lish.so） */
                    char *up = strrchr(exe, '/');
                    if (up && up != exe) {
                        *up = 0;
                        char *up2 = strrchr(exe, '/');
                        if (up2) {
                            *up2 = 0;
                            snprintf(path, sizeof(path), "%s/lish.so", exe);
                            h = XP_DLOPEN(path);
                            if (!h) {
                                snprintf(path, sizeof(path), "%s/lish.dylib", exe);
                                h = XP_DLOPEN(path);
                            }
                        }
                    }
                }
            }
        }
    }
    return h;
}

static int load_lish(void) {
    if (g_run) return 0;
    g_lib = find_lish();
    if (!g_lib) return -1;
    g_run = (lish_run_fn)XP_DLSYM(g_lib, "lish_run");
    g_free = (lish_free_fn)XP_DLSYM(g_lib, "lish_free");
    if (!g_run || !g_free) {
        fprintf(stderr, "lish_lua: lish 里没有 lish_run / lish_free\n");
        return -1;
    }
    return 0;
}

static int lish_run(lua_State *L) {
    size_t len = 0;
    const char *script = luaL_checklstring(L, 1, &len);
    char *out = NULL;
    size_t outlen = 0;

    if (load_lish() != 0) {
        lua_pushnil(L);
        lua_pushstring(L, "lish 载入失败");
        return 2;
    }
    if (g_run(script, len, &out, &outlen) != 0) {
        lua_pushnil(L);
        lua_pushstring(L, "lish 跑出错");
        return 2;
    }
    lua_pushlstring(L, out, outlen);
    if (out) g_free(out, outlen);
    return 1;
}

static const luaL_Reg lish_fns[] = {
    {"run", lish_run},
    {NULL, NULL},
};

int luaopen_lish(lua_State *L) {
    // **不用 luaL_newlib** —— 它带版本检查 ⇒ 一份 .so 就不能通吃五档
    // （实测：5.4 编的载进 5.3 会被拒："version mismatch: app. needs 504.0"）。
    // ⇒ 手工建表：只用稳定子集，不带任何版本检查。
    lua_newtable(L);
    lua_pushcclosure(L, lish_run, 0);
    lua_setfield(L, -2, "run");
    return 1;
}
