/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <efivar.h>

#include <lua.h>
#include <lauxlib.h>

#include "utils.h"

#define VARIABLES_METATABLE "efivar_variables"

int luaopen_efivar(lua_State *);

struct variables {
	efi_guid_t guid;
	efi_guid_t *guidp;
	char *name;
	bool done;
};

/* A GUID argument is either a UUID string or a name known to libefivar. */
static efi_guid_t
checkguid(lua_State *L, int idx)
{
	efi_guid_t guid;
	const char *s;

	s = luaL_checkstring(L, idx);

	if (efi_name_to_guid(s, &guid) != 0) {
		luaL_argerror(L, idx, "invalid GUID");
	}
	return (guid);
}

static int
pushguid(lua_State *L, const efi_guid_t *guid)
{
	char *s = NULL;

	if (efi_guid_to_str(guid, &s) != 0) {
		return (fatal(L, "efi_guid_to_str", errno));
	}
	lua_pushstring(L, s);
	free(s);
	return (1);
}

static int
l_get_variable(lua_State *L)
{
	efi_guid_t guid;
	const char *name;
	uint8_t *data;
	size_t size;
	uint32_t attributes;

	guid = checkguid(L, 1);
	name = luaL_checkstring(L, 2);

	/* data points to a static buffer in libefivar, do not free */
	/* efi_get_variable*() return 1 on success and -errno on failure. */
	if (efi_get_variable(guid, name, &data, &size, &attributes) < 0) {
		return (fail(L, errno));
	}
	lua_pushlstring(L, (const char *)data, size);
	lua_pushinteger(L, attributes);
	return (2);
}

static int
l_get_variable_attributes(lua_State *L)
{
	efi_guid_t guid;
	const char *name;
	uint32_t attributes;

	guid = checkguid(L, 1);
	name = luaL_checkstring(L, 2);

	if (efi_get_variable_attributes(guid, name, &attributes) < 0) {
		return (fail(L, errno));
	}
	lua_pushinteger(L, attributes);
	return (1);
}

static int
l_get_variable_size(lua_State *L)
{
	efi_guid_t guid;
	const char *name;
	size_t size;

	guid = checkguid(L, 1);
	name = luaL_checkstring(L, 2);

	if (efi_get_variable_size(guid, name, &size) < 0) {
		return (fail(L, errno));
	}
	lua_pushinteger(L, size);
	return (1);
}

static int
writevariable(lua_State *L,
    int (*writefn)(efi_guid_t, const char *, uint8_t *, size_t, uint32_t))
{
	efi_guid_t guid;
	const char *name, *data;
	size_t size;
	uint32_t attributes;

	guid = checkguid(L, 1);
	name = luaL_checkstring(L, 2);
	data = luaL_checklstring(L, 3, &size);
	attributes = luaL_checkinteger(L, 4);

	if (writefn(guid, name, __DECONST(uint8_t *, data), size,
	    attributes) != 0) {
		return (fail(L, errno));
	}
	return (success(L));
}

static int
l_set_variable(lua_State *L)
{
	return (writevariable(L, efi_set_variable));
}

static int
l_append_variable(lua_State *L)
{
	return (writevariable(L, efi_append_variable));
}

static int
l_del_variable(lua_State *L)
{
	efi_guid_t guid;
	const char *name;

	guid = checkguid(L, 1);
	name = luaL_checkstring(L, 2);

	if (efi_del_variable(guid, name) != 0) {
		return (fail(L, errno));
	}
	return (success(L));
}

static int
l_variables_next(lua_State *L)
{
	struct variables *v;
	int rv;

	v = luaL_checkudata(L, 1, VARIABLES_METATABLE);

	if (v->done) {
		return (0);
	}
	rv = efi_get_next_variable_name(&v->guidp, &v->name);
	if (rv == -1) {
		return (fatal(L, "efi_get_next_variable_name", errno));
	}
	if (rv == 0) {
		/* libefivar has already freed the name */
		v->name = NULL;
		v->done = true;
		return (0);
	}
	/* The library's GUID storage is shared by all callers, keep a copy. */
	v->guid = *v->guidp;
	v->guidp = &v->guid;
	pushguid(L, &v->guid);
	lua_pushstring(L, v->name);
	return (2);
}

static int
l_variables_close(lua_State *L)
{
	struct variables *v;

	v = luaL_checkudata(L, 1, VARIABLES_METATABLE);

	free(v->name);
	v->name = NULL;
	v->done = true;
	return (0);
}

static int
l_variables(lua_State *L)
{
	struct variables *v;

	lua_pushcfunction(L, l_variables_next);
	v = lua_newuserdatauv(L, sizeof(*v), 0);
	memset(v, 0, sizeof(*v));
	luaL_setmetatable(L, VARIABLES_METATABLE);
	/* The userdata is both the state and the closing value. */
	lua_pushnil(L);
	lua_pushvalue(L, -2);
	return (4);
}

static int
l_name_to_guid(lua_State *L)
{
	efi_guid_t guid;
	const char *name;

	name = luaL_checkstring(L, 1);

	if (efi_name_to_guid(name, &guid) != 0) {
		luaL_pushfail(L);
		return (1);
	}
	return (pushguid(L, &guid));
}

static int
l_guid_to_name(lua_State *L)
{
	efi_guid_t guid;
	char *name = NULL;

	guid = checkguid(L, 1);

	/* Unknown GUIDs come back as their UUID string. */
	if (efi_guid_to_name(&guid, &name) != 0) {
		free(name);
		luaL_pushfail(L);
		return (1);
	}
	lua_pushstring(L, name);
	free(name);
	return (1);
}

static int
l_variables_supported(lua_State *L)
{
	lua_pushboolean(L, efi_variables_supported());
	return (1);
}

static const struct luaL_Reg l_efivar_funcs[] = {
	{"append_variable", l_append_variable},
	{"del_variable", l_del_variable},
	{"get_variable", l_get_variable},
	{"get_variable_attributes", l_get_variable_attributes},
	{"get_variable_size", l_get_variable_size},
	{"guid_to_name", l_guid_to_name},
	{"name_to_guid", l_name_to_guid},
	{"set_variable", l_set_variable},
	{"variables", l_variables},
	{"variables_supported", l_variables_supported},
	{NULL, NULL}
};

static const struct luaL_Reg l_variables_meta[] = {
	{"__close", l_variables_close},
	{"__gc", l_variables_close},
	{NULL, NULL}
};

int
luaopen_efivar(lua_State *L)
{
	efi_guid_t guid;

	luaL_newmetatable(L, VARIABLES_METATABLE);
	luaL_setfuncs(L, l_variables_meta, 0);
	lua_pop(L, 1);

	luaL_newlib(L, l_efivar_funcs);

#define DEFINE(ident) ({ \
	lua_pushinteger(L, EFI_##ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(VARIABLE_NON_VOLATILE);
	DEFINE(VARIABLE_BOOTSERVICE_ACCESS);
	DEFINE(VARIABLE_RUNTIME_ACCESS);
	DEFINE(VARIABLE_HARDWARE_ERROR_RECORD);
	DEFINE(VARIABLE_AUTHENTICATED_WRITE_ACCESS);
	DEFINE(VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS);
	DEFINE(VARIABLE_APPEND_WRITE);
#undef DEFINE
	guid = EFI_GLOBAL_GUID;
	pushguid(L, &guid);
	lua_setfield(L, -2, "GLOBAL_GUID");
	return (1);
}
