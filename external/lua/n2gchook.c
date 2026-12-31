/*
** N2Engine addition: see n2gchook.h.
*/

#include <stddef.h>

#include "n2gchook.h"

static n2lua_gchook n2_hook = NULL;

void n2lua_setgchook (n2lua_gchook hook) {
  n2_hook = hook;
}

n2lua_gchook n2lua_getgchook (void) {
  return n2_hook;
}
