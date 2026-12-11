/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/socket.h>
#include <netlink/netlink.h>
#include <stddef.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

int luaopen_netlink_netlink(lua_State *);

static int
l_sockaddr_nl(lua_State *L)
{
	struct sockaddr_nl snl;
	struct sockaddr *addr;
	const char *data;
	size_t len;

	addr = (struct sockaddr *)&snl;

	luaL_checktype(L, 1, LUA_TTABLE);
	lua_getfield(L, 1, "family");
	luaL_argcheck(L, lua_tointeger(L, -1) == AF_NETLINK, 1,
	    "invalid sockaddr family");
	luaL_argcheck(L, lua_getfield(L, 1, "data") == LUA_TSTRING, 1,
	    "invalid sockaddr data");
	data = lua_tolstring(L, -1, &len);
	luaL_argcheck(L,
	    offsetof(struct sockaddr, sa_data) + len == sizeof(snl), 1,
	    "invalid sockaddr_nl");

	memcpy(addr->sa_data, data, len);
	lua_newtable(L);
	lua_pushinteger(L, snl.nl_pid);
	lua_setfield(L, -2, "pid");
	lua_pushinteger(L, snl.nl_groups);
	lua_setfield(L, -2, "groups");
	return (1);
}

static const struct luaL_Reg l_netlink_funcs[] = {
	{"sockaddr_nl", l_sockaddr_nl},
	{NULL, NULL}
};

int
luaopen_netlink_netlink(lua_State *L)
{
	luaL_newlib(L, l_netlink_funcs);
#define DEFINE(ident) ({ \
	lua_pushinteger(L, ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(NLMSGERR_ATTR_UNUSED);
	DEFINE(NLMSGERR_ATTR_MSG);
	DEFINE(NLMSGERR_ATTR_OFFS);
	DEFINE(NLMSGERR_ATTR_COOKIE);
	DEFINE(NLMSGERR_ATTR_POLICY);
	DEFINE(NLMSGERR_ATTR_MAX);
	DEFINE(NLMSGINFO_ATTR_UNUSED);
	DEFINE(NLMSGINFO_ATTR_PROCESS_ID);
	DEFINE(NLMSGINFO_ATTR_PORT_ID);
	DEFINE(NLMSGINFO_ATTR_SEQ_ID);
	DEFINE(SOL_NETLINK);
	DEFINE(NETLINK_ADD_MEMBERSHIP);
	DEFINE(NETLINK_DROP_MEMBERSHIP);
	DEFINE(NETLINK_PKTINFO);
	DEFINE(NETLINK_BROADCAST_ERROR);
	DEFINE(NETLINK_NO_ENOBUFS);
	DEFINE(NETLINK_RX_RING);
	DEFINE(NETLINK_TX_RING);
	DEFINE(NETLINK_LISTEN_ALL_NSID);
	DEFINE(NETLINK_LIST_MEMBERSHIPS);
	DEFINE(NETLINK_CAP_ACK);
	DEFINE(NETLINK_EXT_ACK);
	DEFINE(NETLINK_GET_STRICT_CHK);
	DEFINE(NETLINK_MSG_INFO);
	DEFINE(NLM_F_REQUEST);
	DEFINE(NLM_F_MULTI);
	DEFINE(NLM_F_ACK);
	DEFINE(NLM_F_ECHO);
	DEFINE(NLM_F_DUMP_INTR);
	DEFINE(NLM_F_DUMP_FILTERED);
	DEFINE(NLM_F_ROOT);
	DEFINE(NLM_F_MATCH);
	DEFINE(NLM_F_ATOMIC);
	DEFINE(NLM_F_DUMP);
	DEFINE(NLM_F_REPLACE);
	DEFINE(NLM_F_EXCL);
	DEFINE(NLM_F_CREATE);
	DEFINE(NLM_F_APPEND);
	DEFINE(NLM_F_NONREC);
	DEFINE(NLM_F_CAPPED);
	DEFINE(NLM_F_ACK_TLVS);
	DEFINE(NLMSG_NOOP);
	DEFINE(NLMSG_ERROR);
	DEFINE(NLMSG_DONE);
	DEFINE(NLMSG_OVERRUN);
	DEFINE(NLMSG_MIN_TYPE);
	DEFINE(NETLINK_ROUTE);
	DEFINE(NETLINK_UNUSED);
	DEFINE(NETLINK_USERSOCK);
	DEFINE(NETLINK_FIREWALL);
	DEFINE(NETLINK_SOCK_DIAG);
	DEFINE(NETLINK_NFLOG);
	DEFINE(NETLINK_XFRM);
	DEFINE(NETLINK_SELINUX);
	DEFINE(NETLINK_ISCSI);
	DEFINE(NETLINK_AUDIT);
	DEFINE(NETLINK_FIB_LOOKUP);
	DEFINE(NETLINK_CONNECTOR);
	DEFINE(NETLINK_NETFILTER);
	DEFINE(NETLINK_IP6_FW);
	DEFINE(NETLINK_DNRTMSG);
	DEFINE(NETLINK_KOBJECT_UEVENT);
	DEFINE(NETLINK_GENERIC);
	DEFINE(NL_ITEM_ALIGN_SIZE);
	DEFINE(NLMSG_ALIGNTO);
	DEFINE(NLMSG_HDRLEN);
	DEFINE(NLA_F_NESTED);
	DEFINE(NLA_F_NET_BYTEORDER);
	DEFINE(NLA_TYPE_MASK);
	DEFINE(NLA_ALIGNTO);
	DEFINE(NLA_HDRLEN);
#undef DEFINE
	return (1);
}
