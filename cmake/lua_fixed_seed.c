/* Lua normally picks a random hash seed at start, which changes the order of pairs().
   A fixed seed keeps results identical between runs. */
#define luai_makeseed(L) 0x51312A7Eu
#include "lstate.c"
