#include <stdio.h>
#include "ptrs.py.h"

// Never runs: the load is refused (check_refused.sh).
int main(void)
{
    int x = 7;
    struct holder h = { &x, 1 };
    printf("deref returned: %d\n", deref(h));
    return 0;
}
