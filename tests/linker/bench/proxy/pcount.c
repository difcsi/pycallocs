/* In-process user-mode counters (instructions, cycles) via perf_event_open,
 * for the micro-benchmarks. C API for ctypes (pc_init/pc_read) and a Lua
 * module (require "pcount": pcount.read() -> instructions, cycles). */
#define _GNU_SOURCE
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <string.h>
#include <stdint.h>
static int fd_ins = -1, fd_cyc = -1;
static int open1(uint64_t config, int group)
{
    struct perf_event_attr a; memset(&a, 0, sizeof a);
    a.type = PERF_TYPE_HARDWARE; a.size = sizeof a; a.config = config;
    a.exclude_kernel = 1; a.exclude_hv = 1;
    return (int) syscall(SYS_perf_event_open, &a, 0, -1, group, 0);
}
int pc_init(void)
{
    if (fd_ins >= 0) return 0;
    fd_ins = open1(PERF_COUNT_HW_INSTRUCTIONS, -1);
    fd_cyc = open1(PERF_COUNT_HW_CPU_CYCLES, -1);
    return (fd_ins < 0 || fd_cyc < 0) ? -1 : 0;
}
void pc_read(uint64_t *ins, uint64_t *cyc)
{
    uint64_t v = 0;
    if (read(fd_ins, &v, sizeof v) != sizeof v) v = 0; *ins = v;
    if (read(fd_cyc, &v, sizeof v) != sizeof v) v = 0; *cyc = v;
}
#ifdef WITH_LUA
#include <lua.h>
#include <lauxlib.h>
static int l_read(lua_State *L)
{
    uint64_t i, c; pc_read(&i, &c);
    lua_pushinteger(L, (lua_Integer) i); lua_pushinteger(L, (lua_Integer) c);
    return 2;
}
int luaopen_pcount(lua_State *L)
{
    if (pc_init() < 0) return luaL_error(L, "perf_event_open failed");
    lua_newtable(L); lua_pushcfunction(L, l_read); lua_setfield(L, -2, "read");
    return 1;
}
#endif
