#ifndef XPKG_SORTCORE_H
#define XPKG_SORTCORE_H
#include <stddef.h>
#include <stdint.h>

#define XPKG_CORE_ABI 1

/* vtable 的结构大小是**写死的常量**，不是 sizeof。
 * 指针宽度随目标变（wasm32 是 4 字节），sizeof 算出来会不一样 ——
 * 而宿主是拿这个数当「契约版本」比的。 */
#define XPKG_VTABLE_ABI_SIZE 24u

/* ---- 能力侧 vtable：核心提供什么 ---- */
typedef struct xpkg_vtable {
    uint32_t abi_version;
    uint32_t struct_size;
    int  (*sort_lines)(const char *buf, size_t len, char **out, size_t *out_len);
    void (*free_buf)(char *p, size_t n);
} xpkg_vtable;

/* ---- 宿主侧 vtable：能力要回写宿主时靠什么 ----
 * 能力拿到的是「当前作用域的变量/环境」和「标准 I/O」。
 * 宿主侧各实现一份（bash/zsh/python/sqlite/duckdb/node/brush），
 * 能力侧只管调 —— 能力不需要知道宿主是谁。
 *
 * 约定：
 *   get_var / get_env：值拷进 buf（带 '\0'）；放不下返回 -1，不写 buf。
 *   set_var / set_env：成功 0，失败负数。
 *   read_stdin：读到的字节数写进 *out_len；没有更多数据返回 0。
 *   write_stdout / write_stderr：写出的字节数；失败负数。
 */
typedef struct xpkg_host_vtable {
    uint32_t abi_version;
    uint32_t struct_size;
    void  *ctx;                      /* 宿主自己的上下文，实现方自己认得 */
    int (*get_var)(void *ctx, const char *name, char *buf, size_t buflen);
    int (*set_var)(void *ctx, const char *name, const char *value);
    int (*get_env)(void *ctx, const char *name, char *buf, size_t buflen);
    int (*set_env)(void *ctx, const char *name, const char *value);
    int (*read_stdin)(void *ctx, char *buf, size_t buflen, size_t *out_len);
    int (*write_stdout)(void *ctx, const char *data, size_t len);
    int (*write_stderr)(void *ctx, const char *data, size_t len);
} xpkg_host_vtable;

int xpkg_core_init(uint32_t abi_version, xpkg_vtable *out);

/* 把宿主侧的表交给核心（可选 —— 不用回写宿主的能力可以不绑）。
 * 绑上之后 xpkg_core_put_var 才有用。 */
int xpkg_core_bind_host(xpkg_host_vtable *host);

/* 通过宿主侧的表把值写进当前作用域的变量 —— 「能力 → 宿主」这条路通不通，就看它。 */
int xpkg_core_put_var(const char *name, const char *value);
#endif
