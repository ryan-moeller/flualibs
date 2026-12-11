/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <sys/param.h>
#include <sys/socket.h>
#include <netlink/netlink.h>
#include <netlink/netlink_snl.h>
#include <stdbool.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "luaerror.h"
#include "utils.h"

#define SNL_STATE_METATABLE "netlink.snl_state"
#define SNL_WRITER_METATABLE "netlink.snl_writer"
#define SNL_MSG_METATABLE "netlink.nlmsghdr"
#define SNL_PARSER_METATABLE "netlink.snl_hdr_parser"

/* A copy of one message, so it outlives the next read. */
struct lua_snl_msg {
	size_t len;
	struct nlmsghdr hdr[];
};

/* Converts the parser's output structure to a Lua value. */
typedef void lua_snl_push_f(lua_State *, const void *);

/*
 * SNL_DECLARE_PARSER() leaves out_size zero, so the binding records the
 * size of the output structure itself.
 */
struct lua_snl_parser {
	const struct snl_hdr_parser *ps;
	size_t out_size;
	lua_snl_push_f *push;
};

/*
 * The state is a cookie with a generation: snl_clear_lb() releases the linear
 * buffer the writers allocate from, so each clear expires the older writers.
 */
static inline struct snl_state *
lua_snl_checkstate(lua_State *L, int idx)
{
	return (checkcookie(L, idx, SNL_STATE_METATABLE));
}

/* The writer's ref is its state. */
static inline struct snl_writer *
lua_snl_checkwriter(lua_State *L, int idx)
{
	struct snl_writer *nw;
	void *ss;

	idx = lua_absindex(L, idx);
	nw = checkcookie(L, idx, SNL_WRITER_METATABLE);
	getref(L, idx);
	ss = checkcookienull(L, -1, SNL_STATE_METATABLE);
	lua_pop(L, 1);
	luaL_argcheck(L, ss != NULL, idx, "snl_state is freed");
	checkgen(L, idx);
	return (nw);
}

static inline struct nlmsghdr *
lua_snl_checkmsg(lua_State *L, int idx)
{
	struct lua_snl_msg *m;

	m = luaL_checkudata(L, idx, SNL_MSG_METATABLE);
	return (m->hdr);
}

/* Pushes a copy of hdr, or nil if hdr is NULL. */
static inline void
lua_snl_pushmsg(lua_State *L, const struct nlmsghdr *hdr, size_t avail)
{
	struct lua_snl_msg *m;

	if (hdr == NULL) {
		lua_pushnil(L);
		return;
	}
	if (avail < sizeof(*hdr) || hdr->nlmsg_len < sizeof(*hdr) ||
	    hdr->nlmsg_len > avail)
		luaL_error(L, "truncated netlink message");
	m = lua_newuserdatauv(L, sizeof(*m) + hdr->nlmsg_len, 0);
	m->len = hdr->nlmsg_len;
	memcpy(m->hdr, hdr, hdr->nlmsg_len);
	luaL_setmetatable(L, SNL_MSG_METATABLE);
}

/* Registers a parser object; the snl_state module must be loaded first. */
static inline void
lua_snl_pushparser(lua_State *L, const struct snl_hdr_parser *ps,
    size_t out_size, lua_snl_push_f *push)
{
	struct lua_snl_parser *p;

	p = lua_newuserdatauv(L, sizeof(*p), 0);
	p->ps = ps;
	p->out_size = out_size;
	p->push = push;
	luaL_setmetatable(L, SNL_PARSER_METATABLE);
}

/* Converters for the pointer fields found in parsed structures. */
static inline void
lua_snl_pushstring(lua_State *L, const char *s)
{
	if (s == NULL)
		lua_pushnil(L);
	else
		lua_pushstring(L, s);
}

static inline void
lua_snl_pushnla(lua_State *L, const struct nlattr *nla)
{
	if (nla == NULL)
		lua_pushnil(L);
	else
		lua_pushlstring(L, NLA_DATA_CONST(nla), NLA_DATA_LEN(nla));
}

#define LUA_SNL_INT(s, f) ({			\
	lua_pushinteger(L, (s)->f);		\
	lua_setfield(L, -2, #f);		\
})
#define LUA_SNL_BOOL(s, f) ({			\
	lua_pushboolean(L, (s)->f);		\
	lua_setfield(L, -2, #f);		\
})
#define LUA_SNL_STRING(s, f) ({			\
	lua_snl_pushstring(L, (s)->f);		\
	lua_setfield(L, -2, #f);		\
})
#define LUA_SNL_NLA(s, f) ({			\
	lua_snl_pushnla(L, (s)->f);		\
	lua_setfield(L, -2, #f);		\
})
