/* xpkgsort_node.c —— Node.js (NAPI) 入口（进同一个 xpkgsort.so）
 *
 * 设计约束（与 shim/xpkgsort_main.c 的 python 段同构）：
 *
 *   1. **不能直接调用 napi_* 函数**。napi_* 是宿主（node/bun/deno）提供的符号，
 *      在 .so 里直接调用 → 引入未定义符号 napi_create_function 等。
 *      Linux 上未定义符号一律致命（bash/zsh/sqlite 都会被这同一个 .so 打死），
 *      macOS 上未定义「数据」符号也致命。
 *      → 解决办法：只 include node_api.h 拿**类型**，函数一律用
 *        dlsym(RTLD_DEFAULT) 运行时解析。宿主不是 node 时这些指针为 NULL，
 *        dlopen 依然成功。
 *
 *   2. **入口符号固定是 napi_register_module_v1**，与文件名无关。
 *      → 与 duckdb 的 <filebase>_init_c_api 不冲突，两者可共存于同一个 .so。
 *      → 但 node 的 require() 只认 .node 扩展名；process.dlopen(module, path)
 *        可以指定任意路径（本 shim 用后者）。
 *
 *   3. 不 include Python.h / 不引用任何异族数据符号 → 整个 .so 保持
 *      「未定义符号只剩 libc + dl* + zsh 的两个弱符号」。
 *
 * 编译：
 *   zig cc -shared -fPIC -I core -I <node_include>/include/node \
 *       -DNAPI_VERSION=8 -o xpkgsort.so shim/xpkgsort_node.c ...
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 只要类型与常量（napi_env / napi_value / napi_status / NAPI_MODULE_INIT 宏），
   不要函数体 —— 函数全走 dlsym。 */
#include <node_api.h>
#include "xpkg_dl.h"

/* core 载入（与 main.c 同样的 vtable 协议） */
#define XPKG_CORE_ABI 1

typedef struct xpkg_vtable {
    uint32_t abi_version;
    uint32_t struct_size;
    int  (*sort_lines)(const char *buf, size_t len, char **out, size_t *out_len);
    void (*free_buf)(char *p, size_t n);
} xpkg_vtable;
typedef int (*core_init_fn)(uint32_t, xpkg_vtable *);

static int  (*g_sort)(const char*,size_t,char**,size_t*);
static void (*g_free)(char*,size_t);
static int g_loaded;

static int load_core(void){
    if(g_loaded) return 0;
    const char *p = getenv("XPKG_CORE_SORT");
    if(!p){ fprintf(stderr,"shim(node): XPKG_CORE_SORT 未设置\n"); return -1; }
    xpkg_handle_t h = XPKG_DLOPEN(p);
    if(!h){ fprintf(stderr,"shim(node): 载入 core 失败 (%s): %s\n", p, XPKG_DLERROR()); return -2; }
    core_init_fn init = (core_init_fn)XPKG_DLSYM(h, "xpkg_core_init");
    if(!init){ fprintf(stderr,"shim(node): dlsym xpkg_core_init 失败\n"); return -3; }
    xpkg_vtable t; memset(&t,0,sizeof t);
    if(init(XPKG_CORE_ABI,&t)!=0){ fprintf(stderr,"shim(node): abi 不匹配\n"); return -4; }
    g_sort=t.sort_lines; g_free=t.free_buf; g_loaded=1;
    return 0;
}

/* ============ NAPI 函数指针（运行时解析）============ */
typedef napi_status (*fn_create_object)(napi_env, napi_value*);
typedef napi_status (*fn_create_string_utf8)(napi_env, const char*, size_t, napi_value*);
typedef napi_status (*fn_create_function)(napi_env, const char*, size_t, napi_callback, void*, napi_value*);
typedef napi_status (*fn_get_value_string_utf8)(napi_env, napi_value, char*, size_t, size_t*);
typedef napi_status (*fn_get_cb_info)(napi_env, napi_callback_info, size_t*, napi_value*, napi_value*, void**);
typedef napi_status (*fn_set_named_property)(napi_env, napi_value, const char*, napi_value);
typedef napi_status (*fn_throw_error)(napi_env, const char*, const char*);
typedef napi_status (*fn_typeof)(napi_env, napi_value, napi_valuetype*);
typedef napi_status (*fn_get_undefined)(napi_env, napi_value*);

static fn_create_object         p_create_object;
static fn_create_string_utf8    p_create_string_utf8;
static fn_create_function       p_create_function;
static fn_get_value_string_utf8 p_get_value_string_utf8;
static fn_get_cb_info           p_get_cb_info;
static fn_set_named_property    p_set_named_property;
static fn_throw_error           p_throw_error;
static fn_typeof                p_typeof;
static fn_get_undefined         p_get_undefined;

static int napi_resolve(void){
    if(p_create_function) return 0;
    /* 主程序 = node/bun/deno 自己；它们的 napi_* 是全局导出的 */
    xpkg_handle_t h = XPKG_DLDEFAULT();
    if(!h){ fprintf(stderr,"shim(node): 取主程序句柄失败\n"); return -1; }
    p_create_object         = (void*)XPKG_DLSYM(h, "napi_create_object");
    p_create_string_utf8    = (void*)XPKG_DLSYM(h, "napi_create_string_utf8");
    p_create_function       = (void*)XPKG_DLSYM(h, "napi_create_function");
    p_get_value_string_utf8 = (void*)XPKG_DLSYM(h, "napi_get_value_string_utf8");
    p_get_cb_info           = (void*)XPKG_DLSYM(h, "napi_get_cb_info");
    p_set_named_property    = (void*)XPKG_DLSYM(h, "napi_set_named_property");
    p_throw_error           = (void*)XPKG_DLSYM(h, "napi_throw_error");
    p_typeof                = (void*)XPKG_DLSYM(h, "napi_typeof");
    p_get_undefined         = (void*)XPKG_DLSYM(h, "napi_get_undefined");
    if(!p_create_object || !p_create_string_utf8 || !p_create_function ||
       !p_get_value_string_utf8 || !p_get_cb_info || !p_set_named_property){
        fprintf(stderr,"shim(node): 当前宿主不是 node/bun/deno（NAPI 符号缺失）\n");
        return -2;
    }
    return 0;
}

/* ============ 导出的 JS 函数：sort(str) -> str ============ */
static napi_value node_sort(napi_env env, napi_callback_info info){
    size_t argc = 1;
    napi_value argv[1];
    if(p_get_cb_info(env, info, &argc, argv, NULL, NULL)!=napi_ok || argc<1){
        p_throw_error(env, NULL, "xpkgsort.sort: 需要一个字符串参数");
        return NULL;
    }
    napi_valuetype t;
    if(p_typeof(env, argv[0], &t)!=napi_ok || t!=napi_string){
        p_throw_error(env, NULL, "xpkgsort.sort: 参数必须是字符串");
        return NULL;
    }

    /* 先问长度，再取内容 */
    size_t len = 0;
    if(p_get_value_string_utf8(env, argv[0], NULL, 0, &len)!=napi_ok) return NULL;
    char *in = (char*)malloc(len+1);
    if(!in) return NULL;
    size_t got = 0;
    if(p_get_value_string_utf8(env, argv[0], in, len+1, &got)!=napi_ok){ free(in); return NULL; }

    if(load_core()!=0){ free(in); return NULL; }

    char *out=NULL; size_t outlen=0;
    if(g_sort(in, got, &out, &outlen)!=0){
        free(in);
        p_throw_error(env, NULL, "xpkgsort.sort: 排序失败");
        return NULL;
    }
    free(in);

    napi_value r = NULL;
    napi_status st = p_create_string_utf8(env, out ? out : "", outlen, &r);
    if(out) g_free(out,outlen);
    if(st!=napi_ok) return NULL;
    return r;
}

/* ============ 模块初始化 ============ */
NAPI_MODULE_INIT(){
    (void)env;
    if(napi_resolve()!=0) return NULL;

    napi_value fn = NULL;
    if(p_create_function(env, "sort", NAPI_AUTO_LENGTH, node_sort, NULL, &fn)!=napi_ok)
        return NULL;
    if(p_set_named_property(env, exports, "sort", fn)!=napi_ok) return NULL;

    /* 顺便暴露一个 version 字段，方便宿主侧自检 */
    if(p_create_string_utf8(env, "1", 1, &fn)==napi_ok)
        p_set_named_property(env, exports, "version", fn);

    return exports;
}
