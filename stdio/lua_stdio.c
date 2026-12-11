/*
 * Copyright (c) 2024-2025 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <errno.h>
#include <stdio.h>

#include <lua.h>
#include <lauxlib.h>

int luaopen_stdio(lua_State *);

static int
l_fileno(lua_State *L)
{
	luaL_Stream *stream;
	int fd;

	stream = luaL_checkudata(L, 1, LUA_FILEHANDLE);
	lua_assert(stream->f != NULL);
	fd = fileno(stream->f);
	lua_pushinteger(L, fd);
	return (1);
}

static int
l_fclose(lua_State *L)
{
	luaL_Stream *stream;
	int res;

	stream = luaL_checkudata(L, 1, LUA_FILEHANDLE);
	errno = 0;
	res = fclose(stream->f);
	return (luaL_fileresult(L, res == 0, NULL));
}

static int
l_fdopen(lua_State *L)
{
	luaL_Stream *stream;
	const char *mode;
	int fd;

	fd = luaL_checkinteger(L, 1);
	mode = luaL_optstring(L, 2, "r");
	stream = lua_newuserdatauv(L, sizeof(*stream), 0);
	stream->closef = NULL;	/* not open yet; safe to collect */
	luaL_setmetatable(L, LUA_FILEHANDLE);
	stream->f = fdopen(fd, mode);
	if (stream->f == NULL) {
		return (luaL_fileresult(L, 0, NULL));
	}
	stream->closef = l_fclose;
	return (1);
}

static const struct luaL_Reg l_stdio_funcs[] = {
	{"fdopen", l_fdopen},
	{"fileno", l_fileno},
	{NULL, NULL}
};

int
luaopen_stdio(lua_State *L)
{
	luaL_getmetatable(L, LUA_FILEHANDLE);
	lua_getfield(L, -1, "__index");
	lua_pushcfunction(L, l_fileno);
	lua_setfield(L, -2, "fileno");

	luaL_newlib(L, l_stdio_funcs);
	return (1);
}
