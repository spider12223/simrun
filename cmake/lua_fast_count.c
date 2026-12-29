/* Lua's main loop, unchanged, except that the instruction limit counts down right here.
   Lua normally calls a function for every single instruction just to subtract 1. The limit stays exact:
   the real function still runs whenever the count is used up. */
#define lvm_c
#define LUA_CORE
#include "lprefix.h"
#include "ldebug.h"
#include "lstate.h"
#define luaG_traceexec(L, pc) \
  ((L)->hookmask == LUA_MASKCOUNT && (L)->hookcount > 1 ? (--(L)->hookcount, 1) : (luaG_traceexec)(L, pc))
#undef lvm_c
#undef LUA_CORE
#include "lvm.c"
