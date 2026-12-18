/* A pointer other than char * inside a by-value struct: the JIT marshallers
 * cannot convert it either, so the load is refused, naming the function and
 * the member. */
struct holder {
    int *p;
    int n;
};

extern int deref(struct holder h);
