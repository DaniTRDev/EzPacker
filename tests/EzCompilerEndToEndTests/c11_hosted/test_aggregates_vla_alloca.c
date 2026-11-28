#include <stddef.h>
#include <stdio.h>

/* 1. Nested designated initializers (global & local, sparse, overwrites, >64B, zero-filled holes) */
struct Inner {
    char c;
    int x;
    short s[3];
};

struct Outer {
    int tag;
    struct Inner in;
    int arr[8];
    char tail[17];
    long long q;
};

struct Outer g_outer = {
    .tag = 10,
    .in = { .s = { [2] = 77, [0] = 55 }, .c = 'A', .x = 42, .s[0] = 99 },
    .arr = { [0] = 1, [5] = 25, [7] = 49 },
    .tail = { [0] = 3, [16] = 19 },
    .q = 250,
    .tag = 88
};

static int test_local_desig_matches_global(void) {
    struct Outer l_outer = {
        .tag = 10,
        .in = { .s = { [2] = 77, [0] = 55 }, .c = 'A', .x = 42, .s[0] = 99 },
        .arr = { [0] = 1, [5] = 25, [7] = 49 },
        .tail = { [0] = 3, [16] = 19 },
        .q = 250,
        .tag = 88
    };
    const unsigned char *gp = (const unsigned char *)&g_outer;
    const unsigned char *lp = (const unsigned char *)&l_outer;
    for (size_t i = 0; i < sizeof(struct Outer); ++i) {
        if (gp[i] != lp[i]) return 0;
    }
    if (l_outer.tag != 88 || l_outer.in.c != 'A' || l_outer.in.x != 42) return 0;
    if (l_outer.in.s[0] != 99 || l_outer.in.s[1] != 0 || l_outer.in.s[2] != 77) return 0;
    if (l_outer.arr[0] != 1 || l_outer.arr[4] != 0 || l_outer.arr[5] != 25 || l_outer.arr[7] != 49) return 0;
    if (l_outer.tail[0] != 3 || l_outer.tail[8] != 0 || l_outer.tail[16] != 19) return 0;
    return 1;
}

/* 2. Self-referential, mutually recursive, union, non-pow2, <=64B & >64B struct-by-value copy */
struct B;
struct A { struct B *b; int val; };
struct B { struct A *a; char pad[3]; int code; };
struct Node { struct Node *next; int val; };
union U { int i; char c[5]; };
struct Big { int a[20]; char c; };

static int test_structs_and_copies(void) {
    struct A a = { 0, 11 };
    struct B b = { &a, { 1, 2, 3 }, 22 };
    a.b = &b;

    struct Node n2 = { 0, 200 };
    struct Node n1 = { &n2, 100 };

    union U u = { .c = { 1, 2, 3, 4, 5 } };
    struct B b2 = b; /* <=64B struct-by-value copy */

    struct Big big1 = { .a = { [0] = 10, [19] = 90 }, .c = 7 };
    struct Big big2 = big1; /* >64B struct-by-value copy */
    big1.a[0] = 999;

    int small_sum = a.b->code + n1.next->val + b2.pad[2] + u.c[4]; /* 22+200+3+5 = 230 */
    int big_sum = big2.a[0] + big2.a[19] + big2.c;                  /* 10+90+7 = 107 */
    return (small_sum == 230 && big_sum == 107) ? 1 : 0;
}

/* 3. VLA & __builtin_alloca() with live-across-DALLOC register pressure, callee-saved regs, and multi-return */
__attribute__((noinline))
static int helper_add(int a, int b) { return a + b + 1; }

__attribute__((noinline))
static int test_dalloc_live_pressure(int n, int m) {
    int v1 = n * 3 + 1;
    int v2 = m * 5 + 2;
    int v3 = n + m + 7;
    int v4 = n - m + 11;
    int v5 = (n ^ m) + 13;
    int v6 = (n * m) + 17;
    int v7 = (n << 2) + 19;
    int v8 = (m << 3) + 23;
    int v9 = v1 + v2;
    int v10 = v3 + v4;
    int v11 = v5 + v6;
    int v12 = v7 + v8;

    int sz = (n & 7) + 5;
    volatile char *p = (volatile char *)__builtin_alloca(sz);
    for (int i = 0; i < sz; ++i) {
        p[i] = (char)(i + 1);
    }

    int sum = v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11 + v12 + sz;
    for (int i = 0; i < sz; ++i) {
        sum += p[i];
    }
    return sum;
}

__attribute__((noinline))
static int test_vla_callee_multi_ret(int n, int mode) {
    int a = helper_add(n, 1);
    int b = helper_add(a, 2);
    int c = helper_add(b, 3);
    int d = helper_add(c, 4);
    int e = helper_add(d, 5);
    int f = helper_add(e, 6);

    char odd_vla[n];
    for (int i = 0; i < n; ++i) {
        odd_vla[i] = (char)(i + 10);
    }
    printf("vla n=%d mode=%d\n", n, mode);

    if (mode == 0) {
        return a + odd_vla[0];
    }
    if (mode == 1) {
        int *p0 = (int *)__builtin_alloca(0);
        (void)p0;
        return a + b + c + odd_vla[n - 1];
    }
    int acc = 0;
    for (int k = 0; k < 3; ++k) {
        char *blk = (char *)__builtin_alloca(5 + k);
        blk[0] = (char)(k + 1);
        acc += blk[0];
    }
    return a + b + c + d + e + f + acc + odd_vla[n / 2];
}

int main(void) {
    if (!test_local_desig_matches_global()) return 1;
    if (!test_structs_and_copies()) return 2;
    if (test_dalloc_live_pressure(5, 7) != 597) return 3;
    if (test_vla_callee_multi_ret(5, 0) != 17) return 4;
    if (test_vla_callee_multi_ret(5, 1) != 45) return 5;
    if (test_vla_callee_multi_ret(5, 2) != 125) return 6;
    return 0;
}
