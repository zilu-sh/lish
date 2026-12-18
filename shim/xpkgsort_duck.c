
/* xpkgsort_duck.c —— duckdb 入口（进同一个 xpkgsort.so）
 * 用 duckdb 的稳定 C ABI（duckdb_ext_api_v1），与 sqlite3ext.h 同构：
 * 扩展不链 libduckdb，所有 duckdb_* 调用都走宿主交给我们的 api 结构体。
 */
#if defined(_WIN32)
#  define XPKG_EXPORT __declspec(dllexport)
#else
#  define XPKG_EXPORT __attribute__((visibility("default")))
#endif
#include "duckdb_extension.h"
#include "xpkg_dl.h"
DUCKDB_EXTENSION_GLOBAL

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define XPKG_CORE_ABI 1
#define XPKG_VTABLE_ABI_SIZE 24u

typedef struct xpkg_vtable {
    uint32_t abi_version;
    uint32_t struct_size;
    int  (*sort_lines)(const char *buf, size_t len, char **out, size_t *out_len);
    void (*free_buf)(char *p, size_t n);
} xpkg_vtable;
typedef int (*core_init_fn)(uint32_t, xpkg_vtable *);

static xpkg_vtable g_vt;
static int  (*g_sort)(const char*,size_t,char**,size_t*);
static void (*g_free)(char*,size_t);
static int g_loaded;

static int load_core(void){
    if(g_loaded) return 0;
    const char *p = getenv("XPKG_CORE_SORT");
    if(!p) return -1;
    xpkg_handle_t h = XPKG_DLOPEN(p);
    if(!h) return -2;
    core_init_fn init = (core_init_fn)XPKG_DLSYM(h,"xpkg_core_init");
    if(!init) return -3;
    xpkg_vtable t; memset(&t,0,sizeof t);
    if(init(XPKG_CORE_ABI,&t)!=0) return -4;
    if(t.struct_size != XPKG_VTABLE_ABI_SIZE) return -5;
    g_vt=t; g_sort=t.sort_lines; g_free=t.free_buf; g_loaded=1;
    return 0;
}

/* scalar: xsort(VARCHAR) -> VARCHAR
 * duckdb_string_t 是不拥有内存的结构：<=12 字节内联，>12 字节时 prefix 内联前 4 字节、
 * ptr 指向剩余部分（内存必须活得比 vector 久 —— 这里用 duckdb_malloc，duckdb 不回收，
 * 演示级取舍）。 */
static void XSortFunc(duckdb_function_info info, duckdb_data_chunk input, duckdb_vector output){
    (void)info;
    idx_t n = duckdb_data_chunk_get_size(input);
    if(n==0) return;
    if(load_core()!=0) return;

    duckdb_vector  in_vec  = duckdb_data_chunk_get_vector(input, 0);
    duckdb_string_t *ins   = (duckdb_string_t*)duckdb_vector_get_data(in_vec);
    uint64_t *in_valid     = duckdb_vector_get_validity(in_vec);

    for(idx_t row=0; row<n; row++){
        if(in_valid && !duckdb_validity_row_is_valid(in_valid,row)) continue;
        const char *in  = duckdb_string_t_data(&ins[row]);
        uint32_t    len = duckdb_string_t_length(ins[row]);
        char  *out=NULL; size_t outlen=0;
        if(g_sort(in,(size_t)len,&out,&outlen)!=0) continue;
        /* 让 duckdb 自己拷贝并持有内存（duckdb_string_t 是非拥有结构） */
        duckdb_vector_assign_string_element_len(output, row, out, (idx_t)outlen);
        if(out) g_free(out,outlen);
    }
}

/* 入口：duckdb 按 <filebase>_init_c_api 查找 —— filebase = .so 文件名去扩展名后小写
 * 我们的 .so 叫 xpkgsort.so → xpkgsort_init_c_api */
XPKG_EXPORT bool xpkgsort_init_c_api(
        duckdb_extension_info info, struct duckdb_extension_access *access){
    duckdb_ext_api_v1 *res = (duckdb_ext_api_v1 *)access->get_api(info, DUCKDB_EXTENSION_API_VERSION_STRING);
    if(!res) return false;
    duckdb_ext_api = *res;

    duckdb_database *db = access->get_database(info);
    duckdb_connection conn;
    if(duckdb_connect(*db,&conn)==DuckDBError){ access->set_error(info,"connect failed"); return false; }

    duckdb_scalar_function fn = duckdb_create_scalar_function();
    duckdb_scalar_function_set_name(fn,"xsort");
    duckdb_logical_type t = duckdb_create_logical_type(DUCKDB_TYPE_VARCHAR);
    duckdb_scalar_function_set_return_type(fn,t);
    duckdb_logical_type at = duckdb_create_logical_type(DUCKDB_TYPE_VARCHAR);
    duckdb_scalar_function_add_parameter(fn,at);
    duckdb_destroy_logical_type(&at);
    duckdb_destroy_logical_type(&t);
    duckdb_scalar_function_set_function(fn,XSortFunc);
    if(duckdb_register_scalar_function(conn,fn)!=DuckDBSuccess){
        access->set_error(info,"register xsort failed");
        duckdb_destroy_scalar_function(&fn); duckdb_disconnect(&conn); return false;
    }
    duckdb_destroy_scalar_function(&fn);
    duckdb_disconnect(&conn);
    return true;
}
