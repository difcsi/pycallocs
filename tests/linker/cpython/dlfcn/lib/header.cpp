#include "linkpy_dlfcn.h"

typedef linkpy_object make(void);
struct pair { int _0; linkpy_object _1; };

int main()
{
    void *module = dlopen("json.py", RTLD_LAZY);
    make *object = linkpy_cast(dlsym(module, "JSONDecoder"), make);
    linkpy_object made = object != nullptr ? object() : nullptr;
    void *decode = dlsym(made, "decode");
    linkpy_release(object);
    linkpy_release(made);
    return decode != nullptr && dlclose(module) == 0 && dlerror() == nullptr;
}
