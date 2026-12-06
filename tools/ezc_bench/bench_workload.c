#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef BENCH_PROFILE
#include <time.h>
#endif

#ifndef BENCH_SCALE
#define BENCH_SCALE 1
#endif

#define SORT_N (16384)
#define MAT_N 128
#define SIEVE_N 200000

static uint64_t bench_int_mix(uint32_t rounds)
{
    uint64_t h = 0xcbf29ce484222325ULL;
    for (uint32_t i = 0; i < rounds; ++i)
    {
        h ^= (uint64_t)(i * 2654435761U);
        h *= 0x100000001b3ULL;
        h ^= (h >> 29);
    }
    return h;
}

static void shell_sort(int32_t *arr, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2)
    {
        for (int i = gap; i < n; ++i)
        {
            int32_t temp = arr[i];
            int j = i;
            while (j >= gap && arr[j - gap] > temp)
            {
                arr[j] = arr[j - gap];
                j -= gap;
            }
            arr[j] = temp;
        }
    }
}

static uint64_t bench_sort(void)
{
    static int32_t arr[SORT_N];
    uint32_t rng = 0x12345678U;
    for (int i = 0; i < SORT_N; ++i)
    {
        rng = rng * 1664525U + 1013904223U;
        arr[i] = (int32_t)(rng ^ (rng >> 16));
    }
    shell_sort(arr, SORT_N);

    uint64_t acc = 0;
    for (int i = 1; i < SORT_N; ++i)
    {
        if (arr[i - 1] > arr[i])
            return 0; /* sort invariant failure */
        acc = (acc * 1315423911ULL) ^ (uint64_t)(uint32_t)arr[i];
    }
    return acc;
}

static uint64_t bench_matmul(void)
{
    static double a[MAT_N][MAT_N];
    static double b[MAT_N][MAT_N];
    static double c[MAT_N][MAT_N];

    for (int i = 0; i < MAT_N; ++i)
    {
        for (int j = 0; j < MAT_N; ++j)
        {
            a[i][j] = (double)((i * 7 + j * 13) % 97) * 0.125;
            b[i][j] = (double)((i * 11 + j * 5) % 89) * 0.25;
            c[i][j] = 0.0;
        }
    }

    for (int i = 0; i < MAT_N; ++i)
    {
        for (int k = 0; k < MAT_N; ++k)
        {
            double aik = a[i][k];
            for (int j = 0; j < MAT_N; ++j)
            {
                c[i][j] += aik * b[k][j];
            }
        }
    }

    double sum = 0.0;
    for (int i = 0; i < MAT_N; ++i)
        sum += c[i][i];

    return (uint64_t)(int64_t)(sum * 100.0);
}

static uint64_t bench_sieve(void)
{
    static uint8_t is_comp[SIEVE_N + 1];
    for (int i = 0; i <= SIEVE_N; ++i)
        is_comp[i] = 0;

    for (int p = 2; p * p <= SIEVE_N; ++p)
    {
        if (!is_comp[p])
        {
            for (int m = p * p; m <= SIEVE_N; m += p)
                is_comp[m] = 1;
        }
    }

    uint64_t count = 0;
    uint64_t prime_sum = 0;
    for (int i = 2; i <= SIEVE_N; ++i)
    {
        if (!is_comp[i])
        {
            count++;
            prime_sum += (uint64_t)i;
        }
    }
    return (count << 32) ^ prime_sum;
}

int main(void)
{
#ifdef BENCH_PROFILE
    clock_t t0 = clock();
#endif
    uint64_t h1 = bench_int_mix(2000000U * (uint32_t)BENCH_SCALE);
#ifdef BENCH_PROFILE
    clock_t t1 = clock();
#endif
    uint64_t h2 = 0;
    uint64_t h4 = 0;
    for (int s = 0; s < BENCH_SCALE; ++s)
    {
        h2 ^= bench_sort();
    }
#ifdef BENCH_PROFILE
    clock_t t2 = clock();
#endif
    uint64_t h3 = bench_matmul();
#ifdef BENCH_PROFILE
    clock_t t3 = clock();
#endif
    for (int s = 0; s < BENCH_SCALE; ++s)
    {
        h4 ^= bench_sieve();
    }
#ifdef BENCH_PROFILE
    clock_t t4 = clock();
    printf("[PROFILE] int_mix=%.2fms sort=%.2fms matmul=%.2fms sieve=%.2fms\n",
           1000.0 * (double)(t1 - t0) / CLOCKS_PER_SEC,
           1000.0 * (double)(t2 - t1) / CLOCKS_PER_SEC,
           1000.0 * (double)(t3 - t2) / CLOCKS_PER_SEC,
           1000.0 * (double)(t4 - t3) / CLOCKS_PER_SEC);
#endif

    if (h2 == 0)
    {
        fprintf(stderr, "[FAIL] sort invariant violated\n");
        return 1;
    }

    uint64_t checksum = h1 ^ (h2 * 0x9e3779b97f4a7c15ULL) ^ (h3 << 7) ^ h4;
    printf("[PASS] checksum=0x%016llx\n", (unsigned long long)checksum);
    return 0;
}
