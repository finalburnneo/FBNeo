#ifndef _LUAGD_H_
#define _LUAGD_H_

struct lua_State;

void LuaGD_Register(lua_State *L);
int  luaopen_gd_builtin(lua_State *L);

#endif
