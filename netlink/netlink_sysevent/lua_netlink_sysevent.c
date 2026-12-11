/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/socket.h>
#include <netlink/netlink.h>
#include <netlink/netlink_sysevent.h>

#include <lua.h>
#include <lauxlib.h>

int luaopen_netlink_netlink_sysevent(lua_State *);

int
luaopen_netlink_netlink_sysevent(lua_State *L)
{
	lua_newtable(L);
#define DEFINE(ident) ({ \
	lua_pushinteger(L, ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(NLSE_ATTR_UNSPEC);
	DEFINE(NLSE_ATTR_SYSTEM);
	DEFINE(NLSE_ATTR_SUBSYSTEM);
	DEFINE(NLSE_ATTR_TYPE);
	DEFINE(NLSE_ATTR_DATA);
	DEFINE(NLSE_CMD_UNSPEC);
	DEFINE(NLSE_CMD_NEWEVENT);
	DEFINE(NLSE_ATTR_MAX);
	DEFINE(NLSE_CMD_MAX);
#undef DEFINE
	return (1);
}
