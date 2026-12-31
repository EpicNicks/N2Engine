/*
** N2Engine addition (not part of Lua 5.4.8): a function that is told when the garbage collector works, so the engine's
** profiler can time it (docs/profiler.html). luaC_step and luaC_fullgc in lgc.c call it with 1 before and with 0 after.
** It must not call Lua. NULL (the default): nothing is called.
**
** Not thread safe: set it before a second thread uses Lua. It is called on the thread whose state collects.
*/
#ifndef n2gchook_h
#define n2gchook_h

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*n2lua_gchook) (int begins);

void n2lua_setgchook (n2lua_gchook hook);

n2lua_gchook n2lua_getgchook (void);

#ifdef __cplusplus
}
#endif

#endif
