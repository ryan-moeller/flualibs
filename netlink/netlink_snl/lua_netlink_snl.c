/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/socket.h>
#include <netlink/netlink.h>
#include <netlink/netlink_snl.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "netlink/netlink_snl/lua_snl.h"
#include "luaerror.h"
#include "utils.h"

int luaopen_netlink_netlink_snl(lua_State *);

/* Bytes of the state's receive buffer from hdr to the end of the data. */
static size_t
rxavail(const struct snl_state *ss, const struct nlmsghdr *hdr)
{
	return (ss->datalen - ((const char *)hdr - ss->buf));
}

static void
pusherrmsg(lua_State *L, const struct snl_errmsg_data *e)
{
	lua_newtable(L);
	LUA_SNL_INT(e, error);
	LUA_SNL_INT(e, error_offs);
	LUA_SNL_STRING(e, error_str);
	LUA_SNL_NLA(e, cookie);
}

static int
l_snl_init(lua_State *L)
{
	struct snl_state *ss;
	int family;

	family = luaL_checkinteger(L, 1);

	ss = lua_newuserdatauv(L, sizeof(*ss), 3);
	luaL_setmetatable(L, SNL_STATE_METATABLE);
	setcookie(L, -1, NULL);
	setgen(L, -1, 0);
	if (!snl_init(ss, family))
		return (fail(L, errno));
	setcookie(L, -1, ss);
	return (1);
}

static int
l_snl_free(lua_State *L)
{
	struct snl_state *ss;

	ss = checkcookienull(L, 1, SNL_STATE_METATABLE);
	if (ss != NULL) {
		setcookie(L, 1, NULL);
		snl_free(ss);
	}
	return (0);
}

static int
l_snl_fileno(lua_State *L)
{
	struct snl_state *ss;

	ss = lua_snl_checkstate(L, 1);
	lua_pushinteger(L, ss->fd);
	return (1);
}

static int
l_snl_get_seq(lua_State *L)
{
	struct snl_state *ss;

	ss = lua_snl_checkstate(L, 1);
	lua_pushinteger(L, snl_get_seq(ss));
	return (1);
}

static int
l_snl_clear_lb(lua_State *L)
{
	struct snl_state *ss;

	ss = lua_snl_checkstate(L, 1);
	snl_clear_lb(ss);
	bumpgen(L, 1);
	return (0);
}

static int
l_snl_send(lua_State *L)
{
	struct snl_state *ss;
	const char *data;
	size_t len;

	ss = lua_snl_checkstate(L, 1);
	data = luaL_checklstring(L, 2, &len);
	luaL_argcheck(L, len <= INT_MAX, 2, "too long");
	if (!snl_send(ss, __DECONST(void *, data), len))
		return (fail(L, errno));
	return (success(L));
}

static int
l_snl_send_message(lua_State *L)
{
	struct snl_state *ss;
	struct nlmsghdr *hdr;

	ss = lua_snl_checkstate(L, 1);
	hdr = lua_snl_checkmsg(L, 2);
	if (!snl_send_message(ss, hdr))
		return (fail(L, errno));
	return (success(L));
}

static int
l_snl_read_message(lua_State *L)
{
	struct snl_state *ss;
	struct nlmsghdr *hdr;

	ss = lua_snl_checkstate(L, 1);
	if ((hdr = snl_read_message(ss)) == NULL)
		return (fail(L, errno));
	lua_snl_pushmsg(L, hdr, rxavail(ss, hdr));
	return (1);
}

static int
l_snl_read_reply(lua_State *L)
{
	struct snl_state *ss;
	struct nlmsghdr *hdr;
	uint32_t seq;

	ss = lua_snl_checkstate(L, 1);
	seq = luaL_checkinteger(L, 2);
	if ((hdr = snl_read_reply(ss, seq)) == NULL)
		return (fail(L, errno));
	lua_snl_pushmsg(L, hdr, rxavail(ss, hdr));
	return (1);
}

static int
l_snl_read_reply_code(lua_State *L)
{
	struct snl_errmsg_data e = {};
	struct snl_state *ss;
	uint32_t seq;
	bool ok;

	ss = lua_snl_checkstate(L, 1);
	seq = luaL_checkinteger(L, 2);
	ok = snl_read_reply_code(ss, seq, &e);
	lua_pushboolean(L, ok);
	pusherrmsg(L, &e);
	return (2);
}

static int
l_snl_read_reply_multi(lua_State *L)
{
	struct snl_errmsg_data e = {};
	struct snl_state *ss;
	struct nlmsghdr *hdr;
	uint32_t seq;

	ss = lua_snl_checkstate(L, 1);
	seq = luaL_checkinteger(L, 2);
	if ((hdr = snl_read_reply_multi(ss, seq, &e)) != NULL) {
		lua_snl_pushmsg(L, hdr, rxavail(ss, hdr));
		return (1);
	}
	lua_pushnil(L);
	pusherrmsg(L, &e);
	return (2);
}

static int
l_snl_parse_errmsg(lua_State *L)
{
	struct snl_errmsg_data e = {};
	struct snl_state *ss;
	struct nlmsghdr *hdr;

	ss = lua_snl_checkstate(L, 1);
	hdr = lua_snl_checkmsg(L, 2);
	luaL_argcheck(L, hdr->nlmsg_type == NLMSG_ERROR, 2,
	    "not an NLMSG_ERROR message");
	if (!snl_parse_errmsg(ss, hdr, &e)) {
		luaL_pushfail(L);
		return (1);
	}
	pusherrmsg(L, &e);
	return (1);
}

static int
l_snl_parse_nlmsg(lua_State *L)
{
	struct snl_state *ss;
	struct lua_snl_parser *p;
	struct nlmsghdr *hdr;
	void *target;

	ss = lua_snl_checkstate(L, 1);
	hdr = lua_snl_checkmsg(L, 2);
	p = luaL_checkudata(L, 3, SNL_PARSER_METATABLE);

	/*
	 * The result points into the message and the linear buffer, both of
	 * which stay valid until it is converted.
	 */
	target = lua_newuserdatauv(L, p->out_size, 0);
	memset(target, 0, p->out_size);
	if (!snl_parse_nlmsg(ss, hdr, p->ps, target)) {
		luaL_pushfail(L);
		return (1);
	}
	p->push(L, target);
	return (1);
}

static int
l_snl_init_writer(lua_State *L)
{
	struct snl_state *ss;
	struct snl_writer *nw;

	ss = lua_snl_checkstate(L, 1);
	nw = lua_newuserdatauv(L, sizeof(*nw), 3);
	luaL_setmetatable(L, SNL_WRITER_METATABLE);
	setref(L, -1, 1);
	setgen(L, -1, getgen(L, 1));
	snl_init_writer(ss, nw);
	if (nw->error)
		return (fail(L, ENOMEM));
	setcookie(L, -1, nw);
	return (1);
}

/* Writer */

static int
l_w_create_msg_request(lua_State *L)
{
	struct snl_writer *nw;
	struct nlmsghdr *hdr;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	luaL_argcheck(L, nw->hdr == NULL, 1, "message already started");
	if ((hdr = snl_create_msg_request(nw, type)) == NULL) {
		lua_pushboolean(L, false);
		return (1);
	}
	/* C callers set the flags through the returned header. */
	if (!lua_isnoneornil(L, 3))
		hdr->nlmsg_flags = luaL_checkinteger(L, 3);
	lua_pushboolean(L, true);
	return (1);
}

static int
l_w_reserve_msg_data(lua_State *L)
{
	struct snl_writer *nw;
	const char *data;
	size_t len;
	void *p;

	nw = lua_snl_checkwriter(L, 1);
	data = luaL_checklstring(L, 2, &len);
	if ((p = snl_reserve_msg_data_raw(nw, len)) == NULL) {
		lua_pushboolean(L, false);
		return (1);
	}
	memcpy(p, data, len);
	lua_pushboolean(L, true);
	return (1);
}

static int
l_w_add_msg_attr(lua_State *L)
{
	struct snl_writer *nw;
	const char *data;
	size_t len;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	data = luaL_checklstring(L, 3, &len);
	luaL_argcheck(L, len <= UINT16_MAX - NLA_HDRLEN, 3, "too long");
	lua_pushboolean(L, snl_add_msg_attr(nw, type, len, data));
	return (1);
}

#define ATTR_INT(name, ctype)						\
static int								\
l_w_add_msg_attr_##name(lua_State *L)					\
{									\
	struct snl_writer *nw;						\
	int type;							\
	ctype value;							\
									\
	nw = lua_snl_checkwriter(L, 1);					\
	type = luaL_checkinteger(L, 2);					\
	value = (ctype)luaL_checkinteger(L, 3);				\
	lua_pushboolean(L, snl_add_msg_attr_##name(nw, type, value));	\
	return (1);							\
}
ATTR_INT(u8, uint8_t)
ATTR_INT(u16, uint16_t)
ATTR_INT(u32, uint32_t)
ATTR_INT(u64, uint64_t)
ATTR_INT(s8, int8_t)
ATTR_INT(s16, int16_t)
ATTR_INT(s32, int32_t)
ATTR_INT(s64, int64_t)
#undef ATTR_INT

#if __FreeBSD_version >= 1500015
static int
l_w_add_msg_attr_bool(lua_State *L)
{
	struct snl_writer *nw;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	luaL_checktype(L, 3, LUA_TBOOLEAN);
	lua_pushboolean(L,
	    snl_add_msg_attr_bool(nw, type, lua_toboolean(L, 3)));
	return (1);
}
#endif

static int
l_w_add_msg_attr_flag(lua_State *L)
{
	struct snl_writer *nw;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	lua_pushboolean(L, snl_add_msg_attr_flag(nw, type));
	return (1);
}

static int
l_w_add_msg_attr_string(lua_State *L)
{
	struct snl_writer *nw;
	const char *s;
	size_t len;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	s = luaL_checklstring(L, 3, &len);
	luaL_argcheck(L, len < UINT16_MAX - NLA_HDRLEN, 3, "too long");
	lua_pushboolean(L, snl_add_msg_attr_string(nw, type, s));
	return (1);
}

static int
l_w_add_msg_attr_nested(lua_State *L)
{
	struct snl_writer *nw;
	int type, off;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	if ((off = snl_add_msg_attr_nested(nw, type)) == 0) {
		luaL_pushfail(L);
		return (1);
	}
	lua_pushinteger(L, off);
	return (1);
}

static int
l_w_end_attr_nested(lua_State *L)
{
	struct snl_writer *nw;
	int off;

	nw = lua_snl_checkwriter(L, 1);
	off = luaL_checkinteger(L, 2);
	luaL_argcheck(L, off > 0 && (size_t)off + NLA_HDRLEN <= nw->offset,
	    2, "invalid offset");
	snl_end_attr_nested(nw, off);
	return (0);
}

static int
l_w_get_msg_offset(lua_State *L)
{
	struct snl_writer *nw;

	nw = lua_snl_checkwriter(L, 1);
	lua_pushinteger(L, snl_get_msg_offset(nw));
	return (1);
}

static int
l_w_finalize_msg(lua_State *L)
{
	struct snl_writer *nw;
	struct nlmsghdr *hdr;

	nw = lua_snl_checkwriter(L, 1);
	if ((hdr = snl_finalize_msg(nw)) == NULL) {
		luaL_pushfail(L);
		return (1);
	}
	lua_snl_pushmsg(L, hdr, nw->base + nw->offset - (char *)hdr);
	return (1);
}

static int
l_w_abort_msg(lua_State *L)
{
	struct snl_writer *nw;

	nw = lua_snl_checkwriter(L, 1);
	snl_abort_msg(nw);
	return (0);
}

static int
l_w_send_msgs(lua_State *L)
{
	struct snl_writer *nw;

	nw = lua_snl_checkwriter(L, 1);
	luaL_argcheck(L, nw->hdr == NULL, 1, "message not finalized");
	if (!snl_send_msgs(nw))
		return (fail(L, errno));
	return (success(L));
}

/* Message */

static int
l_msg_data(lua_State *L)
{
	struct nlmsghdr *hdr;

	hdr = lua_snl_checkmsg(L, 1);
	lua_pushlstring(L, (const char *)(hdr + 1),
	    hdr->nlmsg_len - sizeof(*hdr));
	return (1);
}

static const struct luaL_Reg l_msg_methods[] = {
	{"data", l_msg_data},
	{NULL, NULL}
};

static int
l_msg_index(lua_State *L)
{
	struct nlmsghdr *hdr;
	const char *key;

	hdr = lua_snl_checkmsg(L, 1);
	key = luaL_checkstring(L, 2);
	if (strcmp(key, "nlmsg_len") == 0)
		lua_pushinteger(L, hdr->nlmsg_len);
	else if (strcmp(key, "nlmsg_type") == 0)
		lua_pushinteger(L, hdr->nlmsg_type);
	else if (strcmp(key, "nlmsg_flags") == 0)
		lua_pushinteger(L, hdr->nlmsg_flags);
	else if (strcmp(key, "nlmsg_seq") == 0)
		lua_pushinteger(L, hdr->nlmsg_seq);
	else if (strcmp(key, "nlmsg_pid") == 0)
		lua_pushinteger(L, hdr->nlmsg_pid);
	else
		lua_getfield(L, lua_upvalueindex(1), key);
	return (1);
}

static const struct luaL_Reg l_snl_funcs[] = {
	{"snl_init", l_snl_init},
	{NULL, NULL}
};

static const struct luaL_Reg l_state_meta[] = {
	{"__gc", l_snl_free},
	{"__close", l_snl_free},
	{"free", l_snl_free},
	{"fileno", l_snl_fileno},
	{"get_seq", l_snl_get_seq},
	{"clear_lb", l_snl_clear_lb},
	{"send", l_snl_send},
	{"send_message", l_snl_send_message},
	{"read_message", l_snl_read_message},
	{"read_reply", l_snl_read_reply},
	{"read_reply_code", l_snl_read_reply_code},
	{"read_reply_multi", l_snl_read_reply_multi},
	{"parse_errmsg", l_snl_parse_errmsg},
	{"parse_nlmsg", l_snl_parse_nlmsg},
	{"init_writer", l_snl_init_writer},
	{NULL, NULL}
};

static const struct luaL_Reg l_writer_meta[] = {
	{"create_msg_request", l_w_create_msg_request},
	{"reserve_msg_data", l_w_reserve_msg_data},
	{"add_msg_attr", l_w_add_msg_attr},
#if __FreeBSD_version >= 1500015
	{"add_msg_attr_bool", l_w_add_msg_attr_bool},
#endif
	{"add_msg_attr_u8", l_w_add_msg_attr_u8},
	{"add_msg_attr_u16", l_w_add_msg_attr_u16},
	{"add_msg_attr_u32", l_w_add_msg_attr_u32},
	{"add_msg_attr_u64", l_w_add_msg_attr_u64},
	{"add_msg_attr_s8", l_w_add_msg_attr_s8},
	{"add_msg_attr_s16", l_w_add_msg_attr_s16},
	{"add_msg_attr_s32", l_w_add_msg_attr_s32},
	{"add_msg_attr_s64", l_w_add_msg_attr_s64},
	{"add_msg_attr_flag", l_w_add_msg_attr_flag},
	{"add_msg_attr_string", l_w_add_msg_attr_string},
	{"add_msg_attr_nested", l_w_add_msg_attr_nested},
	{"end_attr_nested", l_w_end_attr_nested},
	{"get_msg_offset", l_w_get_msg_offset},
	{"finalize_msg", l_w_finalize_msg},
	{"abort_msg", l_w_abort_msg},
	{"send_msgs", l_w_send_msgs},
	{NULL, NULL}
};

int
luaopen_netlink_netlink_snl(lua_State *L)
{
	luaL_newmetatable(L, SNL_STATE_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_state_meta, 0);
	lua_pop(L, 1);

	luaL_newmetatable(L, SNL_WRITER_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_writer_meta, 0);
	lua_pop(L, 1);

	luaL_newmetatable(L, SNL_MSG_METATABLE);
	luaL_newlib(L, l_msg_methods);
	lua_pushcclosure(L, l_msg_index, 1);
	lua_setfield(L, -2, "__index");
	lua_pop(L, 1);

	luaL_newmetatable(L, SNL_PARSER_METATABLE);
	lua_pop(L, 1);

	luaL_newlib(L, l_snl_funcs);
	return (1);
}
