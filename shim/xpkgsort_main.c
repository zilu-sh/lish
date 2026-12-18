/* xpkgsort.c —— 全体系：一个 .so 同时带 bash / zsh / python / sqlite 入口
 * （duckdb 段在 xpkgsort_duck.c，单独编译后链进同一个 .so）
 *
 * 编译：
 *   gcc -shared -fPIC -I core -I <pyinc> -I <sqliteinc> -o combined.so shim_multi.c
 *
 * 宿主入口符号清单：
 *   bash : <name>_struct        (struct builtin，WORD_LIST ABI)  —— 必须
 *          <name>_builtin_load  (int (*)(char*))               —— 可选
 *   zsh  : setup_/features_/enables_/boot_/cleanup_/finish_   —— 必须（裸名）
 *          <name>setup_ 等前缀版本                            —— 兼容另一种构建
 *   py   : PyInit_<name>        (abi3)
 *   sqlite: sqlite3_extension_init (api_routines 机制)
 *
 * 已知冲突：python 的 Py* 未定义符号会让 **所有** 用 dlopen(RTLD_NOW) 的宿主
 * 载入失败（包括 bash 的 enable -f、zsh 的 zmodload、python ctypes）。
 * 解决办法见 RESULTS-docker.md：分 so 或改用 dlsym 惰性解析。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sortcore.h"
#include "xpkg_dl.h"

/* Windows 默认不导出符号 —— 入口必须显式 dllexport 才能被 dlsym/GetProcAddress 找到 */
#if defined(_WIN32)
#  define XPKG_EXPORT __declspec(dllexport)
#else
#  define XPKG_EXPORT __attribute__((visibility("default")))
#endif

/* ============ core 载入 ============ */
static int  (*g_sort)(const char*,size_t,char**,size_t*);
static void (*g_free)(char*,size_t);
static int g_loaded;

static int load_core(void){
    if(g_loaded) return 0;
    const char *p = getenv("XPKG_CORE_SORT");
    if(!p){ fprintf(stderr,"shim: XPKG_CORE_SORT 未设置\n"); return -1; }
    xpkg_handle_t h = XPKG_DLOPEN(p);
    if(!h){ fprintf(stderr,"shim: 载入 core 失败 (%s): %s\n", p, XPKG_DLERROR()); return -2; }
    int (*init)(uint32_t, xpkg_vtable*) = (int(*)(uint32_t,xpkg_vtable*))XPKG_DLSYM(h,"xpkg_core_init");
    if(!init){ fprintf(stderr,"shim: dlsym xpkg_core_init 失败\n"); return -3; }
    xpkg_vtable t; memset(&t,0,sizeof t);
    if(init(XPKG_CORE_ABI,&t)!=0){ fprintf(stderr,"shim: abi 不匹配\n"); return -4; }
    g_sort=t.sort_lines; g_free=t.free_buf; g_loaded=1;
    return 0;
}

static int do_sort_stdio(void){
    if(load_core()!=0) return 1;
    size_t cap=65536, len=0; char *buf=malloc(cap);
    if(!buf) return 1;
    for(;;){
        if(len==cap){ cap*=2; char*t=realloc(buf,cap); if(!t){free(buf);return 1;} buf=t; }
        size_t r=fread(buf+len,1,cap-len,stdin); if(r==0) break; len+=r;
    }
    char *out=NULL; size_t outlen=0;
    if(g_sort(buf,len,&out,&outlen)!=0){ free(buf); return 1; }
    if(out && outlen) fwrite(out,1,outlen,stdout);
    if(out) g_free(out,outlen);
    free(buf);
    return 0;
}

/* ============ bash 入口（WORD_LIST ABI）============ */
#ifndef NO_BASH
typedef struct word_desc { char *word; int flags; } WORD_DESC;
typedef struct word_list { struct word_list *next; WORD_DESC *word; } WORD_LIST;
typedef int sh_builtin_func_t(WORD_LIST *);

static int xpkgsort_fn(WORD_LIST *words){ (void)words; return do_sort_stdio(); }
static sh_builtin_func_t *xpkgsort_fnp = xpkgsort_fn;

struct builtin_b {
    char *name;
    sh_builtin_func_t *function;
    int flags;
    char * const *long_doc;
    const char *short_doc;
    char *handle;
};
XPKG_EXPORT struct builtin_b xpkgsort_struct = {
    (char*)"xpkgsort", &xpkgsort_fn, 0x01, 0, (char*)"sort lines", 0
};
XPKG_EXPORT int xpkgsort_builtin_load(char *name){ (void)name; return 1; }
#endif

/* ============ zsh 入口 ============ */
#ifndef NO_ZSH
typedef struct module    *Module;
typedef struct options   *Options;
typedef struct hashnode { void *next; char *nam; int flags; } HashNode;
typedef int (*HandlerFunc)(char *, char **, Options, int);

struct zbuiltin {
    HashNode node;
    HandlerFunc handlerfunc;
    int minargs, maxargs, funcid;
    char *optstr, *defopts;
};
typedef struct zbuiltin ZBuiltin;

struct zfeatures {
    ZBuiltin *bn_list;   int bn_size;
    void     *cd_list;   int cd_size;
    void     *mf_list;   int mf_size;
    void     *pd_list;   int pd_size;
    int       n_abstract;
};

/* 弱符号：宿主不提供时解析为 NULL，不影响 dlopen 成功 */
extern char **featuresarray(Module m, struct zfeatures *f) __attribute__((weak));
extern int handlefeatures(Module m, struct zfeatures *f, int **enables) __attribute__((weak));

static int xpkgsort_zbin(char *nam, char **args, Options ops, int func){
    (void)nam; (void)args; (void)ops; (void)func;
    return do_sort_stdio();
}
static ZBuiltin xpkgsort_bt = {
    { NULL, (char*)"xpkgsort", 0 },
    xpkgsort_zbin, 0, -1, 0, (char*)"", NULL
};
static struct zfeatures xpkgsort_feat = { &xpkgsort_bt, 1, NULL,0, NULL,0, NULL,0, 0 };

int setup_(Module m){ (void)m; return 0; }
int features_(Module m, char ***features){
    if(!featuresarray) return 1;          /* 当前宿主不是 zsh */
    *features = featuresarray(m, &xpkgsort_feat); return 0;
}
int enables_(Module m, int **enables){
    if(!handlefeatures) return 1;
    return handlefeatures(m, &xpkgsort_feat, enables);
}
int boot_(Module m){ (void)m; return 0; }
int cleanup_(Module m){ if(!handlefeatures) return 0; return handlefeatures(m, &xpkgsort_feat, NULL); }
int finish_(Module m){ (void)m; return 0; }

int xpkgsortsetup_(Module m){ return setup_(m); }
int xpkgsortfeatures_(Module m, char ***f){ return features_(m, f); }
int xpkgsortenables_(Module m, int **e){ return enables_(m, e); }
int xpkgsortboot_(Module m){ return boot_(m); }
int xpkgsortcleanup_(Module m){ return cleanup_(m); }
int xpkgsortfinish_(Module m){ return finish_(m); }
#endif

/* ============ Python 入口（abi3）============ */
#ifndef NO_PY
/* 不包含 Python.h —— 避免引入未定义的 Py* 符号。
   改成自己声明 abi3 需要的最小结构，并用 dlsym(RTLD_DEFAULT) 惰性解析
   宿主 python 提供的符号。宿主不是 python 时这些符号为 NULL，
   但 dlopen 依然成功（这正是多宿主 .so 的关键）。 */

typedef struct _object PyObject;   /* 不透明即可 */
typedef long Py_ssize_t;

/* abi3 的 PyModuleDef / PyMethodDef 布局（Python 3.8+ 稳定） */
typedef struct PyMethodDef {
    const char *ml_name;
    PyObject *(*ml_meth)(PyObject *, PyObject *);
    int ml_flags;
    const char *ml_doc;
} PyMethodDef;

/* PyObject_HEAD = PyObject ob_base，PyObject = {Py_ssize_t ob_refcnt; void *ob_type;} */
typedef struct PyObjHead {
    Py_ssize_t ob_refcnt;
    void *ob_type;
} PyObjHead;

typedef struct PyModuleDef_Base {
    PyObjHead ob_base;
    void *(*m_init)(void);
    Py_ssize_t m_index;
    void *m_copy;
} PyModuleDef_Base;

typedef struct PyModuleDef {
    PyModuleDef_Base m_base;
    const char *m_name;
    const char *m_doc;
    Py_ssize_t m_size;
    PyMethodDef *m_methods;
    PyObject *m_slots;
    PyObject *m_traverse;
    PyObject *m_clear;
    PyObject *m_free;
} PyModuleDef;

#define PyModuleDef_HEAD_INIT { { 1, 0 }, 0, 0, 0 }

/* 惰性解析宿主 python 的符号 */
static PyObject *(*p_PyBytes_FromStringAndSize)(const char*, Py_ssize_t);
static int       (*p_PyArg_ParseTuple)(PyObject*, const char*, ...);
static PyObject *(*p_PyModule_Create2)(PyModuleDef*, int);

#if defined(_WIN32)
/* Windows 上 Python 的 C API **不在 python.exe 里** —— 它在 python3XX.dll 里。
 * （CPython 自己也是这么找的：ctypes.pythonapi 用的是 sys.dllhandle，不是 exe 句柄。）
 * 所以枚举进程里已加载的模块，找**第一个导出 PyModule_Create2 的** ——
 * 那个就是 python 的 DLL。不猜文件名、不猜目录。
 *
 * K32EnumProcessModules 在 kernel32 里（Win7+），不用链 psapi。 */
static HMODULE find_python_dll(void){
    typedef BOOL (WINAPI *EnumProc)(HANDLE, HMODULE*, DWORD, DWORD*);
    EnumProc enum_mods;
    HMODULE mods[512];
    DWORD need = 0, n, i;
    HMODULE found = NULL;

    enum_mods = (EnumProc)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules");
    if(!enum_mods) return NULL;
    if(!enum_mods(GetCurrentProcess(), mods, (DWORD)sizeof mods, &need)) return NULL;
    n = need / (DWORD)sizeof(HMODULE);
    if(n > (DWORD)(sizeof mods / sizeof mods[0])) n = (DWORD)(sizeof mods / sizeof mods[0]);
    for(i=0;i<n && !found;i++){
        if(GetProcAddress(mods[i], "PyModule_Create2")) found = mods[i];
    }
    return found;
}
#endif

static int py_resolve(void){
    if(p_PyModule_Create2) return 0;
#if defined(_WIN32)
    /* Windows：主程序是 python.exe，但它**不导出** Py* —— API 在 python3XX.dll 里。
       枚举已加载的模块找那个导出 PyModule_Create2 的，直接 GetProcAddress。 */
    HMODULE p = find_python_dll();
    if(!p){ fprintf(stderr,"shim: 找不到 python 的 DLL\n"); return -2; }
    p_PyBytes_FromStringAndSize = (void*)GetProcAddress(p, "PyBytes_FromStringAndSize");
    p_PyArg_ParseTuple           = (void*)GetProcAddress(p, "PyArg_ParseTuple");
    p_PyModule_Create2           = (void*)GetProcAddress(p, "PyModule_Create2");
#else
    /* POSIX：主程序自己导出这些符号（python 链了 -Wl,--export-dynamic） */
    xpkg_handle_t h = XPKG_DLDEFAULT();   /* 主程序 = python */
    if(!h) return -1;
    p_PyBytes_FromStringAndSize = (void*)XPKG_DLSYM(h,"PyBytes_FromStringAndSize");
    p_PyArg_ParseTuple           = (void*)XPKG_DLSYM(h,"PyArg_ParseTuple");
    p_PyModule_Create2           = (void*)XPKG_DLSYM(h,"PyModule_Create2");
#endif
    if(!p_PyBytes_FromStringAndSize || !p_PyArg_ParseTuple || !p_PyModule_Create2){
        fprintf(stderr,"shim: 当前宿主不是 python\n"); return -2;
    }
    return 0;
}

static PyObject* py_sort(PyObject *self, PyObject *args){
    (void)self;
    if(py_resolve()!=0) return NULL;
    if(load_core()!=0) return NULL;
    /* "y" = bytes-like object（不含嵌入 NUL），长度自己算，避免 "s#" 触发
       PY_SSIZE_T_CLEAN 的运行时断言（我们没有 include Python.h） */
    const char *in = ""; Py_ssize_t n = 0;
    if(!p_PyArg_ParseTuple(args, "y", &in)) return NULL;
    n = (Py_ssize_t)strlen(in);
    char *out=NULL; size_t outlen=0;
    if(g_sort(in,(size_t)n,&out,&outlen)!=0) return NULL;
    PyObject *r = p_PyBytes_FromStringAndSize(out,(Py_ssize_t)outlen);
    if(out) g_free(out,outlen);
    return r;
}
static PyMethodDef pymethods[] = { {"sort", py_sort, 0x0001, "sort lines"}, {NULL,NULL,0,NULL} };
static PyModuleDef pymod = { PyModuleDef_HEAD_INIT, "xpkgsort", NULL, -1, pymethods };
XPKG_EXPORT PyObject* PyInit_xpkgsort(void){
    if(py_resolve()!=0) return NULL;
    return p_PyModule_Create2(&pymod, 1013);   /* PYTHON_API_VERSION (3.12) */
}
#endif

/* ============ SQLite 入口 ============ */
#ifndef NO_SQLITE
#include "sqlite3ext.h"
SQLITE_EXTENSION_INIT1
static void xsort_func(sqlite3_context *ctx, int argc, sqlite3_value **argv){
    (void)argc;
    if(load_core()!=0){ sqlite3_result_error(ctx,"core 载入失败",-1); return; }
    const unsigned char *in = sqlite3_value_text(argv[0]);
    int n = sqlite3_value_bytes(argv[0]);
    char *out=NULL; size_t outlen=0;
    if(g_sort((const char*)in,(size_t)n,&out,&outlen)!=0){ sqlite3_result_error(ctx,"排序失败",-1); return; }
    sqlite3_result_text(ctx,out,(int)outlen,SQLITE_TRANSIENT);
    if(out) g_free(out,outlen);
}
XPKG_EXPORT int sqlite3_extension_init(sqlite3 *db, char **pzErrMsg, const sqlite3_api_routines *pApi){
    SQLITE_EXTENSION_INIT2(pApi);
    (void)pzErrMsg;
    sqlite3_create_function(db,"xsort",1,SQLITE_UTF8|SQLITE_DETERMINISTIC,0,xsort_func,0,0);
    return SQLITE_OK;
}
#endif
