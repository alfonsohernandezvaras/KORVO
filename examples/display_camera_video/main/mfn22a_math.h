#pragma once
#include <stdint.h>
#include <stddef.h>
/* Generic integer arithmetic for bounded synthetic regression fixtures. */
typedef struct { int64_t dot, aa, bb; } mfn22a_result_t;
static inline mfn22a_result_t mfn22a_accumulate(const volatile int8_t *a, const volatile int8_t *b, size_t n) {
    mfn22a_result_t r = {0,0,0};
    for(size_t i=0;i<n;i++){int32_t u=a[i],v=b[i];r.dot+=u*v;r.aa+=u*u;r.bb+=v*v;}
    return r;
}
