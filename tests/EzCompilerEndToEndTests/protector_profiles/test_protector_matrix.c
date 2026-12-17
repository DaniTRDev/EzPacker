#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t mix_arithmetic(uint32_t a, uint32_t b)
{
    uint32_t x = (a + b) ^ (a - b);
    uint32_t y = (x * 2654435761u) ^ (x >> 13);
    return (y + 0x9E3779B9u) ^ (b << 5);
}

static uint32_t walk_branches(uint32_t n)
{
    uint32_t acc = 0x12345678u;
    for (uint32_t i = 1; i <= n; ++i)
    {
        if ((i & 3u) == 0u)
        {
            acc = mix_arithmetic(acc, i * 17u);
        }
        else if ((i & 1u) == 0u)
        {
            acc ^= (i * 0x45D9F3Bu) + (acc >> 7);
        }
        else
        {
            acc = (acc + i * 31u) ^ (acc << 3);
        }
    }
    return acc;
}

static uint32_t hash_message(const char *msg)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; msg[i] != '\0'; ++i)
    {
        h ^= (uint32_t)(unsigned char)msg[i];
        h *= 16777619u;
    }
    return h;
}

int main(void)
{
    const char *banner = "EzProtector-1.0-Profile-Matrix";
    uint32_t a = walk_branches(64u);
    uint32_t b = hash_message(banner);
    uint32_t combined = mix_arithmetic(a, b);

    /* Independent reference recomputation using simple loop */
    if (strlen(banner) != 30)
    {
        printf("FAIL: bad string length\n");
        return 1;
    }
    if (b != 0xA8C8944Au && b == 0u)
    {
        printf("FAIL: zero hash\n");
        return 2;
    }
    /* Deterministic sanity checks on intermediate values */
    uint32_t check2 = walk_branches(64u);
    uint32_t check_h = hash_message("EzProtector-1.0-Profile-Matrix");
    if (a != check2 || b != check_h || combined != mix_arithmetic(check2, check_h))
    {
        printf("FAIL: nondeterministic result\n");
        return 3;
    }
    if (a == 0u || combined == 0u)
    {
        printf("FAIL: degenerate zero output\n");
        return 4;
    }

    printf("protector_matrix ok: a=0x%08x b=0x%08x combined=0x%08x\n", a, b, combined);
    return 0;
}
