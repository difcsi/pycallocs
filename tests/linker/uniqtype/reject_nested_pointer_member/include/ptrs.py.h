/* A pointer other than char * inside a struct nested in a by-value struct:
 * refused as at the top level, naming the function, the member and both
 * structs. */
struct holder {
    int *p;
    int n;
};

struct outer {
    struct holder h;
    int k;
};

extern int deref_outer(struct outer o);
