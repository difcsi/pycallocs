/* An array other than char[N] inside a by-value struct: LinkPy cannot
 * marshal it, so the load is refused, naming the function and the type. */
struct f2 {
    float v[2];
};

extern float sum_f2(struct f2 s);
