# PyCallocs - A Python Extension for seamless Interoperability with C

## Building

Assuming you have the necessary dependencies, you *should* be able to build PyCallocs with CMake:

```bash
git clone https://github.com/difcis/pycallocs.git
cd pycallocs
cmake -S . -B build
cmake --build build
```

A new build directory first builds the bundled CPython (`contrib/cpython`), which configuring pycallocs needs, and then pycallocs itself in `build/pycallocs`; `ctest --test-dir build` runs its tests. Pass `-DPYTHON=<interpreter>` to use another Python instead. A build directory configured before this works as it did.

Please raise an issue if you encounter any problems during the build process.

### Configurations

Whether Alaska is used, and which of its runtimes, is chosen when configuring.
Each choice is a configuration with a build directory of its own:

| Configuration | Configure with |
| --- | --- |
| Alaska, compaction only (the default) | `-DALASKA_OPT_TREE=alaska-anchorage` |
| Alaska with handle refcounts | `-DALASKA_OPT_TREE=alaska-refcount-anchorage` |
| Alaska with refcounts, stack scan and cycle collection ("Yukon") | `-DALASKA_OPT_TREE=alaska-refcount-gc-anchorage` |
| No Alaska | `-DUSE_ALASKA=OFF` |

```bash
cmake -S . -B build-yukon -DALASKA_OPT_TREE=alaska-refcount-gc-anchorage
ctest --test-dir build-yukon --output-on-failure
```

`ctest` first builds what the tests run against, then runs them. A build
directory holds everything that depends on its configuration: the `allocs`
extension (`<build>/python/`), the test fixtures and their liballocs metadata.
Several configurations can therefore be kept and tested side by side. To use a
build directory's extension by hand, put `<build>/python` and the repository
root (for `elflib.py`) on `PYTHONPATH`.

Two things are shared by all build directories, so build one configuration at a
time: the liballocs build in `contrib/liballocs`, and Alaska's build and install
trees in `contrib/alaska` (one per runtime, `opt/<ALASKA_OPT_TREE>`). With
`-DBUILD_LIBALLOCS=OFF` or `-DBUILD_ALASKA=OFF` a configuration uses what is
already built there instead of building it.
