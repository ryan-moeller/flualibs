/*
 * Copyright (c) 2025-2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/sysctl.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "luaerror.h"
#include "utils.h"

#define MIB_METATABLE "struct mib *"

struct mib {
	int oid[CTL_MAXNAME];
	size_t oidlen;
	size_t prefix;
	u_int kind;
	char *format;
	char *name;
	char *description;
};

int luaopen_sys_sysctl(lua_State *);

static int
l_sysctl(lua_State *L)
{
	struct mib *mib;
	const char *name;
	int error;

	name = luaL_optstring(L, 1, NULL);
	mib = lua_newuserdatauv(L, sizeof(*mib), 0);
	luaL_setmetatable(L, MIB_METATABLE);
	memset(mib, 0, sizeof(*mib));
	if (name == NULL) {
		mib->oid[0] = CTL_KERN;
		mib->oidlen = 1;
		mib->prefix = 0;
	} else {
		mib->oidlen = nitems(mib->oid);
		error = sysctlnametomib(name, mib->oid, &mib->oidlen);
		if (error != 0) {
			return (fail(L, errno));
		}
		mib->prefix = mib->oidlen * sizeof(int);
		mib->name = strdup(name);
		if (mib->name == NULL) {
			return (fatal(L, "strdup", errno));
		}
	}
	return (1);
}

static int
l_mib_gc(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	free(mib->name);
	free(mib->description);
	free(mib->format);
	memset(mib, 0, sizeof(*mib));
	return (0);
}

static int
l_mib_oid(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	lua_createtable(L, mib->oidlen, 0);
	for (u_int i = 0; i < mib->oidlen; i++) {
		lua_pushinteger(L, mib->oid[i]);
		lua_rawseti(L, -2, i + 1);
	}
	return (1);
}

static int
l_mib_format(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	if (mib->format == NULL) {
		char buf[BUFSIZ];
		int qoid[CTL_MAXNAME+2];
		size_t length;
		int error;

		qoid[0] = CTL_SYSCTL;
		qoid[1] = CTL_SYSCTL_OIDFMT;
		memcpy(qoid + 2, mib->oid, mib->oidlen * sizeof(int));
		length = sizeof(buf);
		memset(buf, 0, length);
		error = sysctl(qoid, mib->oidlen + 2, buf, &length, NULL, 0);
		if (error != 0) {
			return (fail(L, errno));
		}
		mib->kind = *(u_int *)buf;
		mib->format = strdup(buf + sizeof(u_int));
		if (mib->format == NULL) {
			return (fatal(L, "strdup", errno));
		}
	}
	lua_pushinteger(L, mib->kind);
	lua_pushstring(L, mib->format);
	return (2);
}

static int
l_mib_name(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	if (mib->name == NULL) {
		char buf[BUFSIZ];
		int qoid[CTL_MAXNAME+2];
		size_t length;
		int error;

		qoid[0] = CTL_SYSCTL;
		qoid[1] = CTL_SYSCTL_NAME;
		memcpy(qoid + 2, mib->oid, mib->oidlen * sizeof(int));
		length = sizeof(buf);
		memset(buf, 0, length);
		error = sysctl(qoid, mib->oidlen + 2, buf, &length, NULL, 0);
		if (error != 0) {
			return (fail(L, errno));
		}
		mib->name = strdup(buf);
		if (mib->name == NULL) {
			return (fatal(L, "strdup", errno));
		}
	}
	lua_pushstring(L, mib->name);
	return (1);
}

static int
l_mib_description(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	if (mib->description == NULL) {
		char buf[BUFSIZ];
		int qoid[CTL_MAXNAME+2];
		size_t length;
		int error;

		qoid[0] = CTL_SYSCTL;
		qoid[1] = CTL_SYSCTL_OIDDESCR;
		memcpy(qoid + 2, mib->oid, mib->oidlen * sizeof(int));
		length = sizeof(buf);
		memset(buf, 0, length);
		error = sysctl(qoid, mib->oidlen + 2, buf, &length, NULL, 0);
		if (error != 0) {
			if (errno == ENOENT) {
				lua_pushnil(L);
				return (1);
			}
			return (fail(L, errno));
		}
		mib->description = strdup(buf);
		if (mib->description == NULL) {
			return (fatal(L, "strdup", errno));
		}
	}
	lua_pushstring(L, mib->description);
	return (1);
}

static int
l_mib_value(lua_State *L)
{
	struct mib *mib;
	void *p;
	size_t size;
	int argc, ctltype, error, optidx;
	bool get, raw = false;

	argc = lua_gettop(L);
	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	/* A table is never a value, so it can only be the options. */
	get = argc == 1 || (argc == 2 && lua_istable(L, 2));
	optidx = get ? 2 : 3;
	if (!lua_isnoneornil(L, optidx)) {
		luaL_checktype(L, optidx, LUA_TTABLE);
		lua_getfield(L, optidx, "raw");
		raw = lua_toboolean(L, -1);
		lua_pop(L, 1);
	}
	if (mib->format == NULL) {
		(void)l_mib_format(L);
	}
	ctltype = mib->kind & CTLTYPE;
	if (get) {
		if (ctltype == CTLTYPE_NODE) {
			lua_pushnil(L);
			return (1);
		}
		p = NULL;
		size = 0;
		for (;;) {
			if (sysctl(mib->oid, mib->oidlen, p, &size, NULL, 0)
			    == -1) {
				if ((error = errno) != ENOMEM) {
					free(p);
					return (fail(L, error));
				}
			} else if (p != NULL) {
				break;
			}
			free(p);
			size *= 2; /* in case it grows */
			if ((p = malloc(size)) == NULL) {
				return (fatal(L, "malloc", ENOMEM));
			}
		}
		if (raw) {
			lua_pushlstring(L, p, size);
			free(p);
			return (1);
		}
		switch (ctltype) {
		case CTLTYPE_INT:
			lua_pushinteger(L, *(int *)p);
			break;
		case CTLTYPE_UINT:
			lua_pushinteger(L, *(u_int *)p);
			break;
		case CTLTYPE_LONG:
			lua_pushinteger(L, *(long *)p);
			break;
		case CTLTYPE_ULONG:
			lua_pushinteger(L, *(u_long *)p);
			break;
		case CTLTYPE_S8:
			lua_pushinteger(L, *(int8_t *)p);
			break;
		case CTLTYPE_U8:
			lua_pushinteger(L, *(uint8_t *)p);
			break;
		case CTLTYPE_S16:
			lua_pushinteger(L, *(int16_t *)p);
			break;
		case CTLTYPE_U16:
			lua_pushinteger(L, *(uint16_t *)p);
			break;
		case CTLTYPE_S32:
			lua_pushinteger(L, *(int32_t *)p);
			break;
		case CTLTYPE_U32:
			lua_pushinteger(L, *(uint32_t *)p);
			break;
		case CTLTYPE_S64:
			lua_pushinteger(L, *(int64_t *)p);
			break;
		case CTLTYPE_U64:
			lua_pushinteger(L, *(uint64_t *)p);
			break;
		case CTLTYPE_STRING:
			if (size > 0 && ((const char *)p)[size - 1] == '\0') {
				lua_pushlstring(L, p, size - 1);
			} else {
				lua_pushlstring(L, p, size);
			}
			break;
		case CTLTYPE_OPAQUE:
			lua_pushlstring(L, p, size);
			break;
		default:
			return (luaL_error(L, "unknown ctltype: %d", ctltype));
		}
		free(p);
		return (1);
	}
	if (ctltype == CTLTYPE_NODE) {
		return (0);
	}
	if (raw) {
		/* A number would be converted to its decimal digits. */
		luaL_checktype(L, 2, LUA_TSTRING);
	}
	/* Raw values are passed through like opaque ones. */
	switch (raw ? CTLTYPE_OPAQUE : ctltype) {
	case CTLTYPE_INT: {
		int value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_UINT: {
		u_int value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_LONG: {
		long value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_ULONG: {
		u_long value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_S8: {
		int8_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_U8: {
		uint8_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_S16: {
		int16_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_U16: {
		uint16_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_S32: {
		int32_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_U32: {
		uint32_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_S64: {
		int64_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_U64: {
		uint64_t value = luaL_checkinteger(L, 2);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, &value,
		    sizeof(value));
		break;
	}
	case CTLTYPE_STRING: {
		size_t length;
		const char *s = luaL_checklstring(L, 2, &length);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, s,
		    length + 1);
		break;
	}
	case CTLTYPE_OPAQUE: {
		size_t length;
		const char *b = luaL_checklstring(L, 2, &length);
		error = sysctl(mib->oid, mib->oidlen, NULL, NULL, b, length);
		break;
	}
	default:
		luaL_error(L, "unknown ctltype: %d", ctltype);
	}
	if (error != 0) {
		return (fail(L, errno));
	}
	return (0);
}

static int
l_mib_iter_next(lua_State *L)
{
	int qoid[CTL_MAXNAME+2];
	struct mib *prev, *next;
	size_t size;
	int error;

	prev = luaL_testudata(L, 2, MIB_METATABLE);
	if (prev == NULL) {
		lua_pushvalue(L, 1); /* the initial mib */
		return (1);
	}
	next = lua_newuserdatauv(L, sizeof(*next), 0);
	luaL_setmetatable(L, MIB_METATABLE);
	memset(next, 0, sizeof(*next));
	next->prefix = prev->prefix;
	qoid[0] = CTL_SYSCTL;
	qoid[1] = luaL_checkinteger(L, lua_upvalueindex(1));
	memcpy(qoid + 2, prev->oid, prev->oidlen * sizeof(int));
	size = sizeof(next->oid);
	error = sysctl(qoid, prev->oidlen + 2, next->oid, &size, NULL, 0);
	if (error != 0) {
		if (errno == ENOENT) {
			lua_pushnil(L);
			return (1);
		}
		return (fail(L, errno));
	}
	if (memcmp(prev->oid, next->oid, prev->prefix) != 0) {
		lua_pushnil(L);
		return (1);
	}
	next->oidlen = size / sizeof(int);
	return (1);
}

static int
l_mib_iter(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	lua_pushinteger(L, CTL_SYSCTL_NEXT);
	lua_pushcclosure(L, l_mib_iter_next, 1);
	if (mib->prefix == 0) {
		lua_pushvalue(L, 1);
		lua_pushnil(L);
	} else {
		lua_pushnil(L);
		lua_pushvalue(L, 1);
	}
	return (3);
}

static int
l_mib_iter_noskip(lua_State *L)
{
	struct mib *mib;

	mib = luaL_checkudata(L, 1, MIB_METATABLE);
	lua_pushinteger(L, CTL_SYSCTL_NEXTNOSKIP);
	lua_pushcclosure(L, l_mib_iter_next, 1);
	if (mib->prefix == 0) {
		lua_pushvalue(L, 1);
		lua_pushnil(L);
	} else {
		lua_pushnil(L);
		lua_pushvalue(L, 1);
	}
	return (3);
}

static const struct luaL_Reg l_sysctl_funcs[] = {
	{"sysctl", l_sysctl},
	{NULL, NULL}
};

static const struct luaL_Reg l_mib_meta[] = {
	{"__gc", l_mib_gc},
	{"oid", l_mib_oid},
	{"format", l_mib_format},
	{"name", l_mib_name},
	{"description", l_mib_description},
	{"value", l_mib_value},
	{"iter", l_mib_iter},
	{"iter_noskip", l_mib_iter_noskip},
	{NULL, NULL}
};

int
luaopen_sys_sysctl(lua_State *L)
{
	luaL_newmetatable(L, MIB_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_mib_meta, 0);

	luaL_newlib(L, l_sysctl_funcs);
#define DEFINE(ident) ({ \
	lua_pushinteger(L, ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(CTL_MAXNAME);
	DEFINE(CTLTYPE);
	DEFINE(CTLTYPE_NODE);
	DEFINE(CTLTYPE_INT);
	DEFINE(CTLTYPE_STRING);
	DEFINE(CTLTYPE_S64);
	DEFINE(CTLTYPE_OPAQUE);
	DEFINE(CTLTYPE_STRUCT);
	DEFINE(CTLTYPE_UINT);
	DEFINE(CTLTYPE_LONG);
	DEFINE(CTLTYPE_ULONG);
	DEFINE(CTLTYPE_U64);
	DEFINE(CTLTYPE_U8);
	DEFINE(CTLTYPE_U16);
	DEFINE(CTLTYPE_S8);
	DEFINE(CTLTYPE_S16);
	DEFINE(CTLTYPE_S32);
	DEFINE(CTLTYPE_U32);
	DEFINE(CTLFLAG_RD);
	DEFINE(CTLFLAG_WR);
	DEFINE(CTLFLAG_RW);
	DEFINE(CTLFLAG_DORMANT);
	DEFINE(CTLFLAG_ANYBODY);
	DEFINE(CTLFLAG_SECURE);
	DEFINE(CTLFLAG_PRISON);
	DEFINE(CTLFLAG_DYN);
	DEFINE(CTLFLAG_SKIP);
	DEFINE(CTLMASK_SECURE);
	DEFINE(CTLFLAG_TUN);
	DEFINE(CTLFLAG_RDTUN);
	DEFINE(CTLFLAG_RWTUN);
	DEFINE(CTLFLAG_MPSAFE);
	DEFINE(CTLFLAG_VNET);
	DEFINE(CTLFLAG_DYING);
	DEFINE(CTLFLAG_CAPRD);
	DEFINE(CTLFLAG_CAPWR);
	DEFINE(CTLFLAG_STATS);
	DEFINE(CTLFLAG_NOFETCH);
	DEFINE(CTLFLAG_CAPRW);
	DEFINE(CTLFLAG_NEEDGIANT);
	DEFINE(CTLSHIFT_SECURE);
	DEFINE(CTLFLAG_SECURE1);
	DEFINE(CTLFLAG_SECURE2);
	DEFINE(CTLFLAG_SECURE3);
	/* XXX: not defining identifiers here, we don't use them */
#undef DEFINE
	return (1);
}
