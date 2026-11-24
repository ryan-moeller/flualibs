/*
 * Copyright (c) 2026 Ryan Moeller
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <sys/param.h>
#include <sys/user.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "array.h"
#include "utils.h"

#define KINFO_FILE_METATABLE "struct kinfo_file *"
#define KINFO_PROC_METATABLE "struct kinfo_proc *"
#define KINFO_PROCS_METATABLE "struct kinfo_proc[]"

/* An object that owns its storage; the cookie points into the userdata. */
static inline struct kinfo_file *
newkinfofile(lua_State *L)
{
	struct kinfo_file *kif;

	kif = lua_newuserdatauv(L, sizeof(*kif), 1);
	memset(kif, 0, sizeof(*kif));
	setcookie(L, -1, kif);
	luaL_setmetatable(L, KINFO_FILE_METATABLE);
	return (kif);
}

static inline void
pushkinfoprocs(lua_State *L, const struct kinfo_proc *procs, int count)
{
	struct kinfo_proc *array;

	array = newarray(L, count, sizeof(*procs), KINFO_PROCS_METATABLE);
	memcpy(array, procs, count * sizeof(*procs));
}

static inline void
pushtimeval(lua_State *L, struct timeval *tv)
{
	lua_createtable(L, 0, 2);
#define FIELD(name) ({ \
	lua_pushinteger(L, tv->tv_ ## name); \
	lua_setfield(L, -2, #name); \
})
	FIELD(sec);
	FIELD(usec);
#undef FIELD
}

static inline void
pushrusage(lua_State *L, struct rusage *ru)
{
	lua_newtable(L);
#define TVFIELD(name) ({ \
	pushtimeval(L, &ru->ru_ ## name); \
	lua_setfield(L, -2, #name); \
})
#define INTFIELD(name) ({ \
	lua_pushinteger(L, ru->ru_ ## name); \
	lua_setfield(L, -2, #name); \
})
	TVFIELD(utime);
	TVFIELD(stime);
	INTFIELD(maxrss);
	INTFIELD(ixrss);
	INTFIELD(idrss);
	INTFIELD(isrss);
	INTFIELD(minflt);
	INTFIELD(majflt);
	INTFIELD(nswap);
	INTFIELD(inblock);
	INTFIELD(oublock);
	INTFIELD(msgsnd);
	INTFIELD(msgrcv);
	INTFIELD(nsignals);
	INTFIELD(nvcsw);
	INTFIELD(nivcsw);
#undef TVFIELD
#undef INTFIELD
}
