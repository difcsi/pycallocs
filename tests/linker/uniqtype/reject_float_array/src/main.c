#include <stdio.h>
#include "floats.py.h"

// Never runs: the load is refused (check_refused.sh).
int main(void)
{
    struct f2 s = { { 1.5f, 2.5f } };
    printf("sum_f2 returned: %g\n", sum_f2(s));
    return 0;
}
