#include <stdio.h>

typedef struct Point {
    int x;
    int y;
} Point;

int compute_sum(int a, int b)
{
    int local_scaled = a * 2 + b;
    Point pt;
    pt.x = a;
    pt.y = b;
    int result = local_scaled + pt.x + pt.y;
    return result;
}

int main(void)
{
    int total = compute_sum(10, 5);
    if (total != 40)
    {
        printf("FAIL: expected 40 got %d\n", total);
        return 1;
    }
    printf("debug_smoke ok: total=%d\n", total);
    return 0;
}
