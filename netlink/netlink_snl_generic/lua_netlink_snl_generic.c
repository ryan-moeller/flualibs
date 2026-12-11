/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/socket.h>
#include <netlink/netlink.h>
#include <netlink/netlink_generic.h>
#include <netlink/netlink_snl.h>
#include <netlink/netlink_snl_generic.h>
#include <stdint.h>

#include <lua.h>
#include <lauxlib.h>

#include "netlink/netlink_snl/lua_snl.h"
#include "luaerror.h"

int luaopen_netlink_netlink_snl_generic(lua_State *);

static int
l_snl_create_genl_msg_request(lua_State *L)
{
	struct snl_writer *nw;
	struct nlmsghdr *hdr;
	uint16_t family;
	uint8_t cmd;

	nw = lua_snl_checkwriter(L, 1);
	family = luaL_checkinteger(L, 2);
	cmd = luaL_checkinteger(L, 3);
	luaL_argcheck(L, nw->hdr == NULL, 1, "message already started");
	if ((hdr = snl_create_genl_msg_request(nw, family, cmd)) == NULL) {
		lua_pushboolean(L, false);
		return (1);
	}
	/* C callers set the flags through the returned header. */
	if (!lua_isnoneornil(L, 4))
		hdr->nlmsg_flags = luaL_checkinteger(L, 4);
	lua_pushboolean(L, true);
	return (1);
}

static int
l_snl_get_genl_family(lua_State *L)
{
	struct snl_state *ss;
	const char *name;
	uint16_t id;

	ss = lua_snl_checkstate(L, 1);
	name = luaL_checkstring(L, 2);
	if ((id = snl_get_genl_family(ss, name)) == 0) {
		luaL_pushfail(L);
		return (1);
	}
	lua_pushinteger(L, id);
	return (1);
}

#if __FreeBSD_version >= 1500030
static int
l_snl_get_genl_mcast_group(lua_State *L)
{
	struct snl_state *ss;
	const char *family, *group;
	uint16_t id, family_id;

	ss = lua_snl_checkstate(L, 1);
	family = luaL_checkstring(L, 2);
	group = luaL_checkstring(L, 3);
	family_id = 0;
	if ((id = snl_get_genl_mcast_group(ss, family, group,
	    &family_id)) == 0) {
		luaL_pushfail(L);
		return (1);
	}
	lua_pushinteger(L, id);
	lua_pushinteger(L, family_id);
	return (2);
}
#endif

static const struct luaL_Reg l_snl_generic_funcs[] = {
	{"snl_create_genl_msg_request", l_snl_create_genl_msg_request},
	{"snl_get_genl_family", l_snl_get_genl_family},
#if __FreeBSD_version >= 1500030
	{"snl_get_genl_mcast_group", l_snl_get_genl_mcast_group},
#endif
	{NULL, NULL}
};

int
luaopen_netlink_netlink_snl_generic(lua_State *L)
{
	/* Registers the metatables the writers use. */
	lua_getglobal(L, "require");
	lua_pushliteral(L, "netlink.netlink_snl");
	lua_call(L, 1, 0);

	luaL_newlib(L, l_snl_generic_funcs);
	return (1);
}
