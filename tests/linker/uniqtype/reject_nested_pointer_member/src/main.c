#include <stdio.h>
#include "ptrs.py.h"

// Never runs: the load is refused (check_refused.sh).
int main(void)
{
    int x = 7;
    struct outer o = { { &x, 1 }, 2 };
    printf("deref_outer returned: %d\n", deref_outer(o));
    return 0;
}
