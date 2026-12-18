/* lish 的 zsh 桥 —— 一个只给 zsh 用的 .so。
 *
 * **为什么 zsh 要单独一个 .so**（而别的那几个宿主共用 Rust 那份）：
 *
 *   zsh 的 `featuresarray()` / `handlefeatures()` 只在**静态符号表**里
 *   （`nm -D` 是空的）⇒ **dlsym 找不到**。
 *   而扩展的常规做法是**弱符号**：链接期由加载器去解析 ——
 *   这正是我们那份 C shim 里 zsh 段的做法（`__attribute__((weak))`）。
 *
 *   Rust 做不出弱符号，未定义符号在 Linux 上又会把别的宿主一起打死
 *   ⇒ zsh 这段只能留在 C 里。
 *
 * 载荷：**builtin `lish`** —— 读 stdin → 跑一遍 → 写 stdout。
 *
 * 编译：
 *   cc -shared -fPIC -o lish-zsh.so shim/lish_zsh.c
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dl_port.h"
#include <unistd.h>

/* —— zsh 的那几个类型（与 zsh 的 headers 一致的布局）—— */

typedef struct module *Module;
typedef struct options *Options;

typedef struct hashnode {
    void *next;
    char *nam;
    int flags;
} HashNode;

typedef int (*HandlerFunc)(char *, char **, Options, int);

typedef struct zbuiltin {
    HashNode node;
    HandlerFunc handlerfunc;
    int minargs, maxargs, funcid;
    char *optstr, *defopts;
} ZBuiltin;

typedef struct zfeatures {
    ZBuiltin *bn_list; int bn_size;
    void *cd_list; int cd_size;
    void *mf_list; int mf_size;
    void *pd_list; int pd_size;
    int n_abstract;
} ZFeatures;

/* —— lish 本体（Rust 的 cdylib）—— */

typedef int (*lish_run_fn)(const char *, size_t, char **, size_t *);
typedef void (*lish_free_fn)(char *, size_t);

static lish_run_fn g_run;
static lish_free_fn g_free;
static void *g_lib;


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
        if (!h) fprintf(stderr, "lish_zsh: dlopen(%s): %s\n", env, XP_DLERROR());
        return h;
    }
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
        fprintf(stderr, "lish_zsh: lish 里没有 lish_run / lish_free\n");
        return -1;
    }
    return 0;
}

/* —— zsh 的入口 —— */

/* 弱符号：宿主不提供时解析为 NULL，不影响 dlopen 成功 */
extern char **featuresarray(Module m, struct zfeatures *f) __attribute__((weak));
extern int handlefeatures(Module m, struct zfeatures *f, int **enables) __attribute__((weak));

static int lish_zbin(char *nam, char **args, Options ops, int func) {
    (void)nam; (void)args; (void)ops; (void)func;
    if (load_lish() != 0) {
        fprintf(stderr, "lish: 载入失败\n");
        return 1;
    }
    {
        size_t cap = 65536, len = 0;
        char *buf = malloc(cap);
        if (!buf) return 1;
        for (;;) {
            if (len == cap) {
                cap *= 2;
                char *t = realloc(buf, cap);
                if (!t) { free(buf); return 1; }
                buf = t;
            }
            size_t r = fread(buf + len, 1, cap - len, stdin);
            if (r == 0) break;
            len += r;
        }
        char *out = NULL;
        size_t outlen = 0;
        int rc = g_run(buf, len, &out, &outlen);
        free(buf);
        if (rc != 0) {
            fprintf(stderr, "lish: 跑出错\n");
            if (out) g_free(out, outlen);
            return 1;
        }
        if (out) {
            fwrite(out, 1, outlen, stdout);
            g_free(out, outlen);
        }
    }
    return 0;
}

static ZBuiltin lish_bt = {
    {NULL, (char *)"lish", 0},
    lish_zbin, 0, -1, 0, (char *)"", NULL
};

static struct zfeatures lish_feat = {
    &lish_bt, 1, NULL, 0, NULL, 0, NULL, 0, 0
};

int setup_(Module m) { (void)m; return 0; }

int features_(Module m, char ***features) {
    if (!featuresarray) return 1;          /* 当前宿主不是 zsh */
    *features = featuresarray(m, &lish_feat);
    return 0;
}

int enables_(Module m, int **enables) {
    if (!handlefeatures) return 1;
    return handlefeatures(m, &lish_feat, enables);
}

int boot_(Module m) { (void)m; return 0; }

int cleanup_(Module m) {
    if (!handlefeatures) return 0;
    return handlefeatures(m, &lish_feat, NULL);
}

int finish_(Module m) { (void)m; return 0; }
