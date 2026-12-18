#include <stdlib.h>
#include <string.h>
#include "sortcore.h"

typedef struct { const char *p; size_t n; } line_t;

static int cmp(const void *a, const void *b){
    const line_t *x=a, *y=b;
    size_t m = x->n < y->n ? x->n : y->n;
    int c = memcmp(x->p, y->p, m);
    if (c) return c;
    return x->n < y->n ? -1 : (x->n > y->n ? 1 : 0);
}

static int core_sort_lines(const char *buf, size_t len, char **out, size_t *out_len){
    size_t nlines=0, i;
    for(i=0;i<len;i++) if(buf[i]=='\n') nlines++;
    if(len && buf[len-1]!='\n') nlines++;
    *out=NULL; *out_len=0;
    if(!nlines) return 0;
    line_t *ls = malloc(nlines*sizeof *ls);
    if(!ls) return -1;
    size_t k=0, s=0;
    for(i=0;i<len;i++) if(buf[i]=='\n'){ ls[k].p=buf+s; ls[k].n=i-s; k++; s=i+1; }
    if(s<len){ ls[k].p=buf+s; ls[k].n=len-s; k++; }
    qsort(ls,k,sizeof *ls,cmp);
    size_t total=0; for(i=0;i<k;i++) total+=ls[i].n+1;
    char *o = malloc(total); if(!o){ free(ls); return -1; }
    size_t w=0; for(i=0;i<k;i++){ memcpy(o+w,ls[i].p,ls[i].n); w+=ls[i].n; o[w++]='\n'; }
    free(ls);
    *out=o; *out_len=w; return 0;
}

static void core_free_buf(char *p, size_t n){ (void)n; free(p); }

/* 宿主侧的表：绑上之前，谁也别想回写宿主的变量 */
static xpkg_host_vtable *g_host;

int xpkg_core_bind_host(xpkg_host_vtable *host){ g_host = host; return 0; }

int xpkg_core_put_var(const char *name, const char *value){
    if(!g_host || !g_host->set_var) return -1;
    return g_host->set_var(g_host->ctx, name, value);
}

int xpkg_core_init(uint32_t abi_version, xpkg_vtable *out){
    if(!out) return -1;
    if(abi_version != XPKG_CORE_ABI) return -2;
    out->abi_version = XPKG_CORE_ABI;
    /* 写死的常量，不是 sizeof —— 指针宽度随目标变，宿主拿这个数当契约版本比 */
    out->struct_size = XPKG_VTABLE_ABI_SIZE;
    out->sort_lines = core_sort_lines;
    out->free_buf = core_free_buf;
    return 0;
}
