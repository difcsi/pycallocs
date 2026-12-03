#pragma once
#include <string>
#include <vector>

// Content-addressed cache of compiled linkstubs. The auditor JIT-compiles the
// linkstub on every process that loads an init library; a server that forks
// an app process per instance would pay the compiler on each one. The cache
// keys the compiled liblinkstub.so by a hash of everything it was generated
// from, so a second process with the same inputs loads the cached file and
// never runs the compiler.
//
// Location: $LINKPY_CACHE_DIR (empty disables caching), else
// $XDG_CACHE_HOME/linkpy, else $HOME/.cache/linkpy.

// The process environment as it was when the auditor was loaded. The auditor
// lives in its own link-map namespace with its own libc, whose environ keeps
// pointing at the original environment block; a host that reuses that block
// after start-up (servers do, for their process title) would leave getenv
// reading garbage. Nothing here calls setenv: that would rewrite the shared
// block itself, which other runtimes (liballocs) validate.
void linkpy_capture_environment(char **envp);
const char *linkpy_getenv(const char *name);
// The captured environment as a NULL-terminated "K=V" array for a child
// process, without the names listed (e.g. LD_AUDIT for the JIT compiler).
std::vector<std::string> linkpy_child_environment(const std::vector<std::string> &without);

// The cache directory, or "" when caching is disabled/unavailable.
std::string linkstub_cache_dir();

// The whole file as a string, or "" when it cannot be read.
std::string linkstub_cache_read_file(const std::string &path);

// SHA-256 over the material items (each terminated by a NUL), as lower-case
// hex. An item starting with '@' names a file whose contents are hashed.
std::string linkstub_cache_key(const std::vector<std::string> &material);

// The GNU build-id of the loaded object that contains `addr`, as lower-case
// hex, or "" when the object carries none. The linker derives it from the
// object's contents, so it identifies a build as well as hashing the file
// would, without reading the file: the auditor keys the cache on its own
// build this way (its binary runs to megabytes with debug info).
std::string linkstub_cache_build_id(const void *addr);

// The same, for the object whose ELF header is mapped at `elf_base` (its
// dladdr dli_fbase), for callers that know it without asking the loader.
std::string linkstub_cache_build_id_at(const void *elf_base);

// The cached liblinkstub.so for `key`, or "" when there is none.
std::string linkstub_cache_lookup(const std::string &key);

// Hold the key's lock while compiling, so processes starting together on a
// cold cache wait for one compile instead of each running the compiler.
// Returns a descriptor to pass to linkstub_cache_unlock, or -1 (no lock).
int linkstub_cache_lock(const std::string &key);
void linkstub_cache_unlock(int fd);

// Store `built_so` (and `source_cpp`, for inspection) under `key`. Returns
// the cached liblinkstub.so path, or "" when the store failed.
std::string linkstub_cache_store(const std::string &key, const std::string &built_so,
                                 const std::string &source_cpp);

// The link-time check's cache (cpython/pycheck.cpp, lua/luacheck.cpp) lives in
// the same directory: one file <key>.check per program that passed its check,
// recording what the check loaded and searched, so a start that stats them
// unchanged runs no check. $LINKPY_CHECK_CACHE=0 bypasses it.
// The record stored under `key`, or "" when there is none or it is not
// trusted (as for a linkstub).
std::string check_cache_lookup(const std::string &key);
// Store `record` under `key`; a failure only means the next start checks again.
void check_cache_store(const std::string &key, const std::string &record);
