/* Structs holding an array, passed by value: struct f2 is classified SSE
 * (xmm0) by the AMD64 ABI, struct c8 INTEGER. */

struct c8 { char c[8]; };
struct f2 { float v[2]; };

int sum_c8(struct c8 s)
{
    int sum = 0;
    for (int i = 0; i < 8; ++i) sum += s.c[i];
    return sum;
}

float sum_f2(struct f2 s)
{
    return s.v[0] + s.v[1];
}
