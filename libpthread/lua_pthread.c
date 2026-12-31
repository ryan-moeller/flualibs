/*
 * Copyright (c) 2025-2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/cpuset.h>
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <pthread_np.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "sys/cpuset/lua_cpuset.h"
#include "refcount.h"
#include "luaerror.h"
#include "utils.h"

int luaopen_pthread(lua_State *);

#define PTHREAD_METATABLE "pthread_t"
#define PTHREAD_ONCE_METATABLE "pthread_once_t"
#define PTHREAD_MUTEX_METATABLE "pthread_mutex_t"
#define PTHREAD_COND_METATABLE "pthread_cond_t"
#define PTHREAD_RWLOCK_METATABLE "pthread_rwlock_t"
#define PTHREAD_KEY_METATABLE "pthread_key_t"
#define PTHREAD_BARRIER_METATABLE "pthread_barrier_t"
#define PTHREAD_RENDEZVOUS_METATABLE "pthread.rendezvous"

struct dumpbuf {
	luaL_Buffer b;
	bool initialized;
};

static int
buffer_writer(lua_State *L, const void *p, size_t sz, void *ud)
{
	struct dumpbuf *buf = ud;

	/* lua_dump() needs the function on top of the stack when it starts. */
	if (!buf->initialized) {
		luaL_buffinit(L, &buf->b);
		buf->initialized = true;
	}
	luaL_addlstring(&buf->b, p, sz);
	return (0);
}

static inline bool
isglobals(lua_State *L)
{
	bool globals;

	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
	globals = lua_rawequal(L, -2, -1);
	lua_pop(L, 1);
	return (globals);
}

/* Keep func's library loaded after the state that loaded it is closed. */
static inline void
keeploaded(lua_CFunction func)
{
	Dl_info info;
	void *lib;

	/* There is no library to find for a function in the program itself. */
	if (dladdr(func, &info) != 0 && (lib = dlopen(info.dli_fname,
	    RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE)) != NULL) {
		dlclose(lib);
	}
}

static inline bool
copycfunction(lua_State *L, lua_State *l, int idx)
{
	lua_CFunction func;

	/*
	 * C code can keep pointers to this state's data in upvalues, and the
	 * sender has no way to know.
	 */
	if (lua_getupvalue(L, idx, 1) != NULL) {
		return (false);
	}
	func = lua_tocfunction(L, idx);
	keeploaded(func);
	lua_pushcfunction(l, func);
	return (true);
}

static inline bool copyfunction(lua_State *, lua_State *, int, int, int);

static inline bool
copyvalue(lua_State *L, lua_State *l, int idx, int copiesidx, int depth)
{
	switch (lua_type(L, idx)) {
	case LUA_TNIL:
		lua_pushnil(l);
		break;
	case LUA_TBOOLEAN:
		lua_pushboolean(l, lua_toboolean(L, idx));
		break;
	case LUA_TLIGHTUSERDATA:
		lua_pushlightuserdata(l, lua_touserdata(L, idx));
		break;
	case LUA_TNUMBER:
		if (lua_isinteger(L, idx)) {
			lua_pushinteger(l, lua_tointeger(L, idx));
		} else {
			lua_pushnumber(l, lua_tonumber(L, idx));
		}
		break;
	case LUA_TSTRING: {
		const char *s;
		size_t len;

		s = lua_tolstring(L, idx, &len);
		lua_pushlstring(l, s, len);
		break;
	}
	case LUA_TFUNCTION:
		if (lua_iscfunction(L, idx)) {
			return (copycfunction(L, l, idx));
		}
		return (copyfunction(L, l, idx, copiesidx, depth));
	default:
		return (false);
	}
	return (true);
}

static int
copyn(lua_State *L, lua_State *l, int idx, int n)
{
	int Ltop __unused = lua_gettop(L);
	int ltop = lua_gettop(l);
	int copiesidx = ltop + 1;

	if (!lua_checkstack(L, LUA_MINSTACK) ||
	    !lua_checkstack(l, n + LUA_MINSTACK)) {
		return (idx);
	}

	/* Remember each copy by the address of its original. */
	lua_newtable(l);
	for (int end = idx + n; idx < end; idx++) {
		if (!copyvalue(L, l, idx, copiesidx, 0)) {
			return (idx);
		}
	}
	lua_remove(l, copiesidx);
	assert(lua_gettop(L) == Ltop);
	assert(lua_gettop(l) == ltop + n);
	return (0);
}

/* Share an upvalue between copied functions if the originals share it. */
static inline bool
joinupvalue(lua_State *l, int lidx, int uv, int copiesidx, const void *id)
{
	if (lua_rawgetp(l, copiesidx, id) != LUA_TNIL) {
		/* Another function already has a copy, so share that one. */
		lua_rawgeti(l, -1, 1);
		lua_rawgeti(l, -2, 2);
		lua_upvaluejoin(l, lidx, uv, -2, lua_tointeger(l, -1));
		lua_pop(l, 3);
		return (true);
	}
	lua_pop(l, 1);

	/* Remember the first copy, so that later functions can join it. */
	lua_createtable(l, 2, 0);
	lua_pushvalue(l, lidx);
	lua_rawseti(l, -2, 1);
	lua_pushinteger(l, uv);
	lua_rawseti(l, -2, 2);
	lua_rawsetp(l, copiesidx, id);
	return (false);
}

/* Copying recurses, so stop where Lua would for nested C calls. */
#define MAXCOPYDEPTH 200

static inline bool
copyfunction(lua_State *L, lua_State *l, int idx, int copiesidx, int depth)
{
	struct dumpbuf buf;
	const void *func;
	const char *p, *name;
	size_t len;
	int lidx;

	func = lua_topointer(L, idx);
	if (lua_rawgetp(l, copiesidx, func) != LUA_TNIL) {
		return (true);
	}
	lua_pop(l, 1);

	if (depth > MAXCOPYDEPTH || !lua_checkstack(L, LUA_MINSTACK) ||
	    !lua_checkstack(l, LUA_MINSTACK)) {
		return (false);
	}

	buf.initialized = false;
	lua_pushvalue(L, idx);
	if (lua_dump(L, buffer_writer, &buf, 0) != 0) {
		return (false);
	}
	luaL_pushresult(&buf.b);

	p = lua_tolstring(L, -1, &len);
	if (luaL_loadbuffer(l, p, len, NULL) != LUA_OK) {
		return (false);
	}
	lua_pop(L, 2);

	lidx = lua_gettop(l);
	lua_pushvalue(l, lidx);
	lua_rawsetp(l, copiesidx, func);

	for (int uv = 1; lua_getupvalue(L, idx, uv) != NULL; uv++) {
		const void *id = lua_upvalueid(L, idx, uv);

		if (joinupvalue(l, lidx, uv, copiesidx, id)) {
			lua_pop(L, 1);
			continue;
		}
		if (isglobals(L)) {
			/* The copy uses its state's globals. */
			lua_rawgeti(l, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
		} else if (!copyvalue(L, l, lua_gettop(L), copiesidx,
		    depth + 1)) {
			return (false);
		}
		lua_pop(L, 1);
		name = lua_setupvalue(l, lidx, uv);
		assert(name != NULL);
	}
	assert(lua_gettop(l) == lidx);
	return (true);
}

/*
 * A thread's results stay in its Lua state until join copies them out and
 * closes it.  A detached thread is never joined, so it closes the state itself
 * when it ends, or detach does if the thread has already ended.
 */
enum {
	DETACHED = 0x1,
	ENDED = 0x2,
};

struct rcthread {
	pthread_t thread;
	lua_State *state;
	atomic_refcount refs;
	atomic_uint flags;
};

/* L may be a coroutine, which can be collected before the thread ends. */
static inline lua_State *
mainthread(lua_State *L)
{
	lua_State *l;

	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD);
	l = lua_tothread(L, -1);
	lua_pop(L, 1);
	return (l);
}

static inline void
closestate(struct rcthread *threadp)
{
	int cancelstate;

	/* Already closed if an old handle's thread ID was reused. */
	if (threadp->state != NULL) {
		/* A __gc metamethod may reach a cancellation point. */
		(void)pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,
		    &cancelstate);
		lua_close(threadp->state);
		(void)pthread_setcancelstate(cancelstate, NULL);
		threadp->state = NULL;
	}
}

static inline void
releasethread(struct rcthread *threadp)
{
	if (refcount_release(&threadp->refs)) {
		free(threadp);
	}
}

static void
endthread(void *arg)
{
	struct rcthread *threadp = arg;

	if ((atomic_fetch_or(&threadp->flags, ENDED) & DETACHED) != 0) {
		closestate(threadp);
	}
	releasethread(threadp);
}

static inline int
checkattr(lua_State *L, int idx, pthread_attr_t *attr)
{
	assert(lua_type(L, idx) == LUA_TTABLE);
	switch (lua_getfield(L, idx, "stack")) {
	case LUA_TTABLE: {
		void *stackaddr;
		size_t stacksize;

		if (lua_getfield(L, -1, "addr") != LUA_TLIGHTUSERDATA) {
			return (-1);
		}
		stackaddr = lua_touserdata(L, -1);
		lua_pop(L, 1);
		if (lua_getfield(L, -1, "size") != LUA_TNUMBER) {
			return (-1);
		}
		stacksize = lua_tointeger(L, -1);
		lua_pop(L, 1);
		if (pthread_attr_setstack(attr, stackaddr, stacksize) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	/* pthread_attr_setstackaddr is obsolete */
	switch (lua_getfield(L, idx, "stacksize")) {
	case LUA_TNUMBER: {
		size_t stacksize = lua_tointeger(L, -1);

		if (pthread_attr_setstacksize(attr, stacksize) != 0) {
			return (-1);
		}
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "guardsize")) {
	case LUA_TNUMBER: {
		size_t guardsize = lua_tointeger(L, -1);

		if (pthread_attr_setguardsize(attr, guardsize) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "detachstate")) {
	case LUA_TNUMBER: {
		int detachstate = lua_tointeger(L, -1);

		if (pthread_attr_setdetachstate(attr, detachstate) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "inheritsched")) {
	case LUA_TNUMBER: {
		int inheritsched = lua_tointeger(L, -1);

		if (pthread_attr_setinheritsched(attr, inheritsched) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "schedparam")) {
	case LUA_TTABLE: {
		struct sched_param param = {};

		if (lua_getfield(L, -1, "sched_priority") != LUA_TNUMBER) {
			return (-1);
		}
		param.sched_priority = lua_tointeger(L, -1);
		lua_pop(L, 1);
		if (pthread_attr_setschedparam(attr, &param) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "schedpolicy")) {
	case LUA_TNUMBER: {
		int policy = lua_tointeger(L, -1);

		if (pthread_attr_setschedpolicy(attr, policy) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "scope")) {
	case LUA_TNUMBER: {
		int contentionscope = lua_tointeger(L, -1);

		if (pthread_attr_setscope(attr, contentionscope) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "createsuspend_np")) {
	case LUA_TBOOLEAN:
		if (lua_toboolean(L, -1) &&
		    pthread_attr_setcreatesuspend_np(attr) != 0) {
			return (-1);
		}
		break;
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "affinity_np")) {
	case LUA_TUSERDATA: {
		cpuset_t *cpuset;

		if (luaL_getmetatable(L, CPUSET_METATABLE) != LUA_TTABLE ||
		    lua_getmetatable(L, -2) == 0 ||
		    lua_rawequal(L, -1, -2) == 0) {
			return (-1);
		}
		lua_pop(L, 2);

		cpuset = lua_touserdata(L, -1);
		if (pthread_attr_setaffinity_np(attr, sizeof(*cpuset), cpuset)
		    != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	return (0);
}

static void
getcleanupstack(lua_State *L)
{
	lua_rawgetp(L, LUA_REGISTRYINDEX, getcleanupstack);
}

static inline void
initcleanupstack(lua_State *L)
{
	lua_newtable(L);
	lua_rawsetp(L, LUA_REGISTRYINDEX, getcleanupstack);
}

static int
callcleanup(lua_State *L)
{
	int len;

	len = tunpack(L, 1);
	lua_call(L, len - 1, 0);
	return (0);
}

/*
 * Run the pthread.cleanup handlers, last pushed first, as pthread_exit(3) and
 * cancellation do.  The stack below them is left alone (it may hold results).
 */
static inline void
runcleanups(lua_State *L)
{
	int idx, n;

	if (!lua_checkstack(L, 3)) {
		return;
	}
	getcleanupstack(L);
	idx = lua_gettop(L);
	n = luaL_len(L, idx);
	for (int i = n; i >= 1; i--) {
		/* Unpacking can fail, so do it in the protected call. */
		lua_pushcfunction(L, callcleanup);
		lua_rawgeti(L, idx, i);
		lua_pcall(L, 1, 0, 0);
		lua_settop(L, idx);
	}
	lua_settop(L, idx - 1);
}

static void
thread_cleanup(void *arg)
{
	lua_State *L = arg;

	runcleanups(L);
}

static void *
thread_wrapper(void *arg)
{
	struct rcthread *threadp = arg;
	lua_State *L = threadp->state;
	int nargs = lua_gettop(L) - 1;

	/* For pthread.self(). */
	lua_pushlightuserdata(L, threadp);
	lua_rawsetp(L, LUA_REGISTRYINDEX, thread_wrapper);

	initcleanupstack(L);
	pthread_cleanup_push(endthread, threadp);
	pthread_cleanup_push(thread_cleanup, L);
	/* The results may fill the stack, so the status goes in first. */
	lua_pushboolean(L, true);
	lua_insert(L, 1);
	if (lua_pcall(L, nargs, LUA_MULTRET, 0) != LUA_OK) {
		lua_pushboolean(L, false);
		lua_replace(L, 1);
	}
	pthread_cleanup_pop(0);
	pthread_cleanup_pop(1);
	return (L);
}

static inline void
attr_destroy(lua_State *L, pthread_attr_t *attr)
{
	int error;

	if ((error = pthread_attr_destroy(attr)) != 0) {
		fatal(L, "pthread_attr_destroy", error);
	}
}

static int
l_pthread_create(lua_State *L)
{
	pthread_attr_t attr;
	struct rcthread *threadp;
	lua_State *l;
	int error, n, fnidx, detachstate;

	if ((error = pthread_attr_init(&attr)) != 0) {
		return (fatal(L, "pthread_attr_init", error));
	}

	n = lua_gettop(L);
	if (lua_type(L, 1) == LUA_TTABLE) {
		if (checkattr(L, 1, &attr) != 0) {
			attr_destroy(L, &attr);
			return (luaL_argerror(L, 1, "invalid attr table"));
		}
		--n;
		fnidx = 2;
	} else {
		fnidx = 1;
	}
	if (!lua_isfunction(L, fnidx)) {
		attr_destroy(L, &attr);
		return (luaL_typeerror(L, fnidx, "function"));
	}

	if ((l = luaL_newstate()) == NULL) {
		attr_destroy(L, &attr);
		return (fatal(L, "luaL_newstate", ENOMEM));
	}
	luaL_openlibs(l);
	if ((error = copyn(L, l, fnidx, n)) != 0) {
		lua_close(l);
		attr_destroy(L, &attr);
		return (luaL_argerror(L, error, "non-serializable value"));
	}

	if ((threadp = malloc(sizeof(*threadp))) == NULL) {
		lua_close(l);
		attr_destroy(L, &attr);
		return (fatal(L, "malloc", ENOMEM));
	}
	threadp->state = l;
	(void)pthread_attr_getdetachstate(&attr, &detachstate);
	atomic_init(&threadp->flags,
	    detachstate == PTHREAD_CREATE_DETACHED ? DETACHED : 0);
	/* One for the handle and one for the thread. */
	refcount_init(&threadp->refs, 2);
	error = pthread_create(&threadp->thread, &attr, thread_wrapper,
	    threadp);
	if (error != 0) {
		lua_close(l);
		free(threadp);
		attr_destroy(L, &attr);
		return (fail(L, error));
	}
	attr_destroy(L, &attr);
	return (new(L, threadp, PTHREAD_METATABLE));
}

/*
 * Return the results of an ended thread, which are the stack of the state it
 * ended with.  reap says whether to close the state.
 */
static inline int
threadresults(lua_State *L, struct rcthread *threadp, void *result, bool reap)
{
	lua_State *l = result;
	int nresults, error;

	if (result == PTHREAD_CANCELED) {
		lua_pushboolean(L, false);
		lua_pushstring(L, "canceled");
		nresults = 2;
		error = 0;
	} else {
		nresults = lua_gettop(l);
		error = copyn(l, L, 1, nresults);
	}
	if (reap) {
		closestate(threadp);
	}
	if (error != 0) {
		return (luaL_error(L,
		    "thread returned a non-serializable value"));
	}
	return (nresults);
}

static int
l_pthread_retain(lua_State *L)
{
	struct rcthread *threadp;

	threadp = checklightuserdata(L, 1);

	refcount_retain(&threadp->refs);
	return(new(L, threadp, PTHREAD_METATABLE));
}

static int
l_pthread_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_METATABLE);

	return (1);
}

static int
l_pthread_gc(lua_State *L)
{
	struct rcthread *threadp;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	releasethread(threadp);
	return (0);
}

static int
l_pthread_cancel(lua_State *L)
{
	struct rcthread *threadp;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_cancel(threadp->thread)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_detach(lua_State *L)
{
	struct rcthread *threadp;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_detach(threadp->thread)) != 0) {
		return (fail(L, error));
	}
	if ((atomic_fetch_or(&threadp->flags, DETACHED) & ENDED) != 0) {
		closestate(threadp);
	}
	return (success(L));
}

static int
l_pthread_equal(lua_State *L)
{
	struct rcthread *t1p, *t2p;

	t1p = checkcookie(L, 1, PTHREAD_METATABLE);
	t2p = checkcookie(L, 2, PTHREAD_METATABLE);

	lua_pushboolean(L, pthread_equal(t1p->thread, t2p->thread));
	return (1);
}

static __dead2 int
l_pthread_exit(lua_State *L)
{
	lua_pushboolean(L, true);
	lua_insert(L, 1);
	if (pthread_main_np() == 1) {
		/* Other threads do this in thread_cleanup(). */
		runcleanups(L);
	}
	pthread_exit(L);
}

static int
l_pthread_join(lua_State *L)
{
	struct rcthread *threadp;
	void *result;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_join(threadp->thread, &result)) != 0) {
		return (fail(L, error));
	}
	return (threadresults(L, threadp, result, true));
}

static int
l_pthread_attr_get_np(lua_State *L)
{
	pthread_attr_t attr;
	struct sched_param param;
	struct rcthread *threadp;
	cpuset_t *cpuset;
	void *addr;
	size_t size;
	int error, val;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_attr_init(&attr)) != 0) {
		return (fatal(L, "pthread_attr_init", error));
	}
	if ((error = pthread_attr_get_np(threadp->thread, &attr)) != 0) {
		attr_destroy(L, &attr);
		return (fail(L, error));
	}

	lua_newtable(L);

	if ((error = pthread_attr_getstack(&attr, &addr, &size)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getstack", error));
	}
	lua_createtable(L, 0, 2);
	lua_pushlightuserdata(L, addr);
	lua_setfield(L, -2, "addr");
	lua_pushinteger(L, size);
	lua_setfield(L, -2, "size");
	lua_setfield(L, -2, "stack");

	if ((error = pthread_attr_getguardsize(&attr, &size)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getguardsize", error));
	}
	lua_pushinteger(L, size);
	lua_setfield(L, -2, "guardsize");

	if ((error = pthread_attr_getdetachstate(&attr, &val)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getdetachstate", error));
	}
	lua_pushinteger(L, val);
	lua_setfield(L, -2, "detachstate");

	if ((error = pthread_attr_getinheritsched(&attr, &val)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getinheritsched", error));
	}
	lua_pushinteger(L, val);
	lua_setfield(L, -2, "inheritsched");

	if ((error = pthread_attr_getschedparam(&attr, &param)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getschedparam", error));
	}
	lua_createtable(L, 0, 1);
	lua_pushinteger(L, param.sched_priority);
	lua_setfield(L, -2, "sched_priority");
	lua_setfield(L, -2, "schedparam");

	if ((error = pthread_attr_getschedpolicy(&attr, &val)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getschedpolicy", error));
	}
	lua_pushinteger(L, val);
	lua_setfield(L, -2, "schedpolicy");

	if ((error = pthread_attr_getscope(&attr, &val)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getscope", error));
	}
	lua_pushinteger(L, val);
	lua_setfield(L, -2, "scope");

	cpuset = newanoncpuset(L);
	if ((error = pthread_attr_getaffinity_np(&attr, sizeof(*cpuset),
	    cpuset)) != 0) {
		attr_destroy(L, &attr);
		return (fatal(L, "pthread_attr_getaffinity_np", error));
	}
	lua_setfield(L, -2, "affinity_np");

	/* no pthread_attr_getcreatesuspend_np(3) */

	attr_destroy(L, &attr);
	return (1);
}

static int
l_pthread_getaffinity_np(lua_State *L)
{
	struct rcthread *threadp;
	cpuset_t *cpuset;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	cpuset = newanoncpuset(L);
	if ((error = pthread_getaffinity_np(threadp->thread, sizeof(*cpuset),
	    cpuset)) != 0) {
		return (fail(L, error));
	}
	return (1);
}

static int
l_pthread_setaffinity_np(lua_State *L)
{
	struct rcthread *threadp;
	cpuset_t *cpuset;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);
	cpuset = luaL_checkudata(L, 2, CPUSET_METATABLE);

	if ((error = pthread_setaffinity_np(threadp->thread, sizeof(*cpuset),
	    cpuset)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_resume_np(lua_State *L)
{
	struct rcthread *threadp;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_resume_np(threadp->thread)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_peekjoin_np(lua_State *L)
{
	struct rcthread *threadp;
	void *result;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_peekjoin_np(threadp->thread, &result)) != 0) {
		return (fail(L, error));
	}
	return (threadresults(L, threadp, result, false));
}

static int
l_pthread_suspend_np(lua_State *L)
{
	struct rcthread *threadp;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_suspend_np(threadp->thread)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_timedjoin_np(lua_State *L)
{
	struct timespec abstime;
	struct rcthread *threadp;
	void *result;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);
	abstime.tv_sec = luaL_checkinteger(L, 2);
	abstime.tv_nsec = luaL_optinteger(L, 3, 0);

	if ((error = pthread_timedjoin_np(threadp->thread, &result, &abstime))
	    != 0) {
		return (fail(L, error));
	}
	return (threadresults(L, threadp, result, true));
}

static int
l_pthread_kill(lua_State *L)
{
	struct rcthread *threadp;
	int sig, error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);
	sig = luaL_checkinteger(L, 2);

	if ((error = pthread_kill(threadp->thread, sig)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static pthread_key_t thread_state_key;

__attribute__((constructor))
static void
init_thread_state_key(void)
{
	pthread_key_create(&thread_state_key, NULL);
}

__attribute__((destructor))
static void
fini_thread_state_key(void)
{
	pthread_key_delete(thread_state_key);
}

static void
once_wrapper(void)
{
	lua_State *L = pthread_getspecific(thread_state_key);
	int status;

	/* once, func[, args...] becomes once, status[, results...] */
	status = lua_pcall(L, lua_gettop(L) - 2, LUA_MULTRET, 0);
	/* lua_error() must not unwind through pthread_once(). */
	if (lua_checkstack(L, 1)) {
		lua_pushboolean(L, status == LUA_OK);
		lua_insert(L, 2);
	}
	/* Tell the caller that this ran.  Nested calls set the key, so last. */
	(void)pthread_setspecific(thread_state_key, NULL);
}

struct rconce {
	pthread_once_t control;
	atomic_refcount refs;
};

static int
l_pthread_once_new(lua_State *L)
{
	struct rconce *oncep;
	int error;

	if ((oncep = malloc(sizeof(*oncep))) == NULL) {
		return (fatal(L, "malloc", ENOMEM));
	}
	oncep->control = (pthread_once_t)PTHREAD_ONCE_INIT;
	refcount_init(&oncep->refs, 1);
	return (new(L, oncep, PTHREAD_ONCE_METATABLE));
}

static int
l_pthread_once_retain(lua_State *L)
{
	struct rconce *oncep;

	oncep = checklightuserdata(L, 1);

	refcount_retain(&oncep->refs);
	return (new(L, oncep, PTHREAD_ONCE_METATABLE));
}

static int
l_pthread_once_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_ONCE_METATABLE);

	return (1);
}

static int
l_pthread_once_gc(lua_State *L)
{
	struct rconce *oncep;

	oncep = checkcookie(L, 1, PTHREAD_ONCE_METATABLE);

	if (refcount_release(&oncep->refs)) {
		free(oncep);
	}
	return (0);
}

static int
l_pthread_once_call(lua_State *L)
{
	struct rconce *oncep;
	int error;

	oncep = checkcookie(L, 1, PTHREAD_ONCE_METATABLE);
	luaL_checkany(L, 2);

	if ((error = pthread_setspecific(thread_state_key, L)) != 0) {
		return (fatal(L, "pthread_setspecific", error));
	}
	if ((error = pthread_once(&oncep->control, once_wrapper)) != 0) {
		return (fail(L, error));
	}
	if (pthread_getspecific(thread_state_key) != NULL) {
		return (0);
	}
	return (lua_gettop(L) - 1);
}

static int
l_pthread_self(lua_State *L)
{
	struct rcthread *threadp;

	lua_rawgetp(L, LUA_REGISTRYINDEX, thread_wrapper);
	if ((threadp = lua_touserdata(L, -1)) != NULL) {
		refcount_retain(&threadp->refs);
		return (new(L, threadp, PTHREAD_METATABLE));
	}

	/*
	 * This thread was not made by pthread.create().  endthread() does not
	 * run for it, so it does not matter whether it is detached.
	 */
	if ((threadp = malloc(sizeof(*threadp))) == NULL) {
		return (fatal(L, "malloc", ENOMEM));
	}
	threadp->thread = pthread_self();
	threadp->state = mainthread(L);
	atomic_init(&threadp->flags, 0);
	refcount_init(&threadp->refs, 1);
	return (new(L, threadp, PTHREAD_METATABLE));
}

static int
l_pthread_setcancelstate(lua_State *L)
{
	int state, oldstate, error;

	state = luaL_checkinteger(L, 1);

	if ((error = pthread_setcancelstate(state, &oldstate)) != 0) {
		return (fail(L, error));
	}
	lua_pushinteger(L, oldstate);
	return (1);
}

static int
l_pthread_setcanceltype(lua_State *L)
{
	int type, oldtype, error;

	type = luaL_checkinteger(L, 1);

	if ((error = pthread_setcanceltype(type, &oldtype)) != 0) {
		return (fail(L, error));
	}
	lua_pushinteger(L, oldtype);
	return (1);
}

static int
l_pthread_testcancel(lua_State *L)
{
	pthread_testcancel();
	return (0);
}

static int
l_pthread_yield(lua_State *L __unused)
{
	pthread_yield();
	return (0);
}

static int
l_pthread_getthreadid_np(lua_State *L)
{
	lua_pushinteger(L, pthread_getthreadid_np());
	return (1);
}

static int
l_pthread_main_np(lua_State *L)
{
	int ismain = pthread_main_np();

	if (ismain == -1) {
		luaL_pushfail(L);
		lua_pushstring(L, "not ready");
		return (2);
	}
	lua_pushboolean(L, ismain);
	return (1);
}

static int
l_pthread_multi_np(lua_State *L)
{
	int error = pthread_multi_np();

	assert(error == 0);
	return (success(L));
}

static int
l_pthread_resume_all_np(lua_State *L __unused)
{
	pthread_resume_all_np();
	return (0);
}

#if __FreeBSD_version > 1500043
static int
l_pthread_signals_block_np(lua_State *L __unused)
{
	pthread_signals_block_np();
	return (0);
}

static int
l_pthread_signals_unblock_np(lua_State *L __unused)
{
	pthread_signals_unblock_np();
	return (0);
}
#endif

static int
l_pthread_single_np(lua_State *L)
{
	int error = pthread_single_np();

	assert(error == 0);
	return (success(L));
}

static int
l_pthread_suspend_all_np(lua_State *L __unused)
{
	pthread_suspend_all_np();
	return (0);
}

struct rcmutex {
	pthread_mutex_t mutex;
	atomic_refcount refs;
};

static inline int
checkmutexattr(lua_State *L, int idx, pthread_mutexattr_t *attr)
{
	assert(lua_type(L, idx) == LUA_TTABLE);
	switch (lua_getfield(L, idx, "prioceiling")) {
	case LUA_TNUMBER: {
		int ceiling = lua_tointeger(L, -1);

		if (pthread_mutexattr_setprioceiling(attr, ceiling) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "protocol")) {
	case LUA_TNUMBER: {
		int protocol = lua_tointeger(L, -1);

		if (pthread_mutexattr_setprotocol(attr, protocol) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "type")) {
	case LUA_TNUMBER: {
		int type = lua_tointeger(L, -1);

		if (pthread_mutexattr_settype(attr, type) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	return (0);
}

static inline void
mutexattr_destroy(lua_State *L, pthread_mutexattr_t *attr)
{
	int error;

	if ((error = pthread_mutexattr_destroy(attr)) != 0) {
		fatal(L, "pthread_mutexattr_destroy", error);
	}
}

static int
l_pthread_mutex_new(lua_State *L)
{
	pthread_mutexattr_t attr;
	struct rcmutex *mutexp;
	int error, error1;

	if ((error = pthread_mutexattr_init(&attr)) != 0) {
		return (fatal(L, "pthread_mutexattr_init", error));
	}

	switch (lua_type(L, 1)) {
	case LUA_TTABLE:
		if (checkmutexattr(L, 1, &attr) != 0) {
			mutexattr_destroy(L, &attr);
			return (luaL_argerror(L, 1, "invalid attr table"));
		}
		break;
	case LUA_TNIL:
	case LUA_TNONE:
		break;
	default:
		mutexattr_destroy(L, &attr);
		return (luaL_argerror(L, 1, "invalid argument"));
	}

	if ((mutexp = malloc(sizeof(*mutexp))) == NULL) {
		mutexattr_destroy(L, &attr);
		return (fatal(L, "malloc", ENOMEM));
	}
	error = pthread_mutex_init(&mutexp->mutex, &attr);
	if ((error1 = pthread_mutexattr_destroy(&attr)) != 0) {
		free(mutexp);
		return (fatal(L, "pthread_mutexattr_destroy", error1));
	}
	if (error != 0) {
		free(mutexp);
		return (fail(L, error));
	}
	refcount_init(&mutexp->refs, 1);
	return (new(L, mutexp, PTHREAD_MUTEX_METATABLE));
}

static int
l_pthread_mutex_retain(lua_State *L)
{
	struct rcmutex *mutexp;

	mutexp = checklightuserdata(L, 1);

	refcount_retain(&mutexp->refs);
	return (new(L, mutexp, PTHREAD_MUTEX_METATABLE));
}

static int
l_pthread_mutex_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_MUTEX_METATABLE);

	return (1);
}

static int
l_pthread_mutex_gc(lua_State *L)
{
	struct rcmutex *mutexp;
	int error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if (refcount_release(&mutexp->refs)) {
		error = pthread_mutex_destroy(&mutexp->mutex);
		free(mutexp);
		if (error != 0) {
			return (fatal(L, "pthread_mutex_destroy", error));
		}
	}
	return (0);
}

static int
l_pthread_mutex_lock(lua_State *L)
{
	struct rcmutex *mutexp;
	int error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_mutex_lock(&mutexp->mutex)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_timedlock(lua_State *L)
{
	struct timespec abstime;
	struct rcmutex *mutexp;
	int error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);
	abstime.tv_sec = luaL_checkinteger(L, 2);
	abstime.tv_nsec = luaL_optinteger(L, 3, 0);

	if ((error = pthread_mutex_timedlock(&mutexp->mutex, &abstime)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_trylock(lua_State *L)
{
	struct rcmutex *mutexp;
	int error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_mutex_trylock(&mutexp->mutex)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_unlock(lua_State *L)
{
	struct rcmutex *mutexp;
	int error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_mutex_unlock(&mutexp->mutex)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_getspinloops_np(lua_State *L)
{
	struct rcmutex *mutexp;
	int error, count;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_mutex_getspinloops_np(&mutexp->mutex, &count))
	    != 0) {
		return (fail(L, error));
	}
	lua_pushinteger(L, count);
	return (1);
}

static int
l_pthread_mutex_setspinloops_np(lua_State *L)
{
	struct rcmutex *mutexp;
	int count, error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);
	count = luaL_checkinteger(L, 2);

	if ((error = pthread_mutex_setspinloops_np(&mutexp->mutex, count))
	    != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_getyieldloops_np(lua_State *L)
{
	struct rcmutex *mutexp;
	int error, count;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_mutex_getyieldloops_np(&mutexp->mutex, &count))
	    != 0) {
		return (fail(L, error));
	}
	lua_pushinteger(L, count);
	return (1);
}

static int
l_pthread_mutex_setyieldloops_np(lua_State *L)
{
	struct rcmutex *mutexp;
	int count, error;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);
	count = luaL_checkinteger(L, 2);

	if ((error = pthread_mutex_setyieldloops_np(&mutexp->mutex, count))
	    != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_mutex_isowned_np(lua_State *L)
{
	struct rcmutex *mutexp;
	int isowned;

	mutexp = checkcookie(L, 1, PTHREAD_MUTEX_METATABLE);

	if ((isowned = pthread_mutex_isowned_np(&mutexp->mutex)) == -1) {
		luaL_pushfail(L);
		lua_pushstring(L, "unknown error");
		return (2);
	}
	lua_pushboolean(L, isowned);
	return (1);
}

struct rccond {
	pthread_cond_t cond;
	atomic_refcount refs;
};

static inline int
checkcondattr(lua_State *L, int idx, pthread_condattr_t *attr)
{
	assert(lua_type(L, idx) == LUA_TTABLE);
	switch (lua_getfield(L, idx, "clock")) {
	case LUA_TNUMBER: {
		clockid_t clock_id = lua_tointeger(L, -1);

		if (pthread_condattr_setclock(attr, clock_id) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	switch (lua_getfield(L, idx, "pshared")) {
	case LUA_TNUMBER: {
		int pshared = lua_tointeger(L, -1);

		if (pthread_condattr_setpshared(attr, pshared) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	return (0);
}

static inline void
condattr_destroy(lua_State *L, pthread_condattr_t *attr)
{
	int error;

	if ((error = pthread_condattr_destroy(attr)) != 0) {
		fatal(L, "pthread_condattr_destroy", error);
	}
}

static int
l_pthread_cond_new(lua_State *L)
{
	pthread_condattr_t attr;
	struct rccond *condp;
	int error, error1;

	if ((error = pthread_condattr_init(&attr)) != 0) {
		return (fatal(L, "pthread_condattr_init", error));
	}

	switch (lua_type(L, 1)) {
	case LUA_TTABLE:
		if (checkcondattr(L, 1, &attr) != 0) {
			condattr_destroy(L, &attr);
			return (luaL_argerror(L, 1, "invalid attr table"));
		}
		break;
	case LUA_TNIL:
	case LUA_TNONE:
		break;
	default:
		condattr_destroy(L, &attr);
		return (luaL_argerror(L, 1, "invalid argument"));
	}

	if ((condp = malloc(sizeof(*condp))) == NULL) {
		condattr_destroy(L, &attr);
		return (fatal(L, "malloc", ENOMEM));
	}
	error = pthread_cond_init(&condp->cond, &attr);
	if ((error1 = pthread_condattr_destroy(&attr)) != 0) {
		free(condp);
		return (fatal(L, "pthread_condattr_destroy", error1));
	}
	if (error != 0) {
		free(condp);
		return (fail(L, error));
	}
	refcount_init(&condp->refs, 1);
	return (new(L, condp, PTHREAD_COND_METATABLE));
}

static int
l_pthread_cond_retain(lua_State *L)
{
	struct rccond *condp;

	condp = checklightuserdata(L, 1);

	refcount_retain(&condp->refs);
	return (new(L, condp, PTHREAD_COND_METATABLE));
}

static int
l_pthread_cond_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_COND_METATABLE);

	return (1);
}

static int
l_pthread_cond_gc(lua_State *L)
{
	struct rccond *condp;
	int error;

	condp = checkcookie(L, 1, PTHREAD_COND_METATABLE);

	if (refcount_release(&condp->refs)) {
		error = pthread_cond_destroy(&condp->cond);
		free(condp);
		if (error != 0) {
			return (fatal(L, "pthread_cond_destroy", error));
		}
	}
	return (0);
}

static int
l_pthread_cond_broadcast(lua_State *L)
{
	struct rccond *condp;
	int error;

	condp = checkcookie(L, 1, PTHREAD_COND_METATABLE);

	if ((error = pthread_cond_broadcast(&condp->cond)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_cond_signal(lua_State *L)
{
	struct rccond *condp;
	int error;

	condp = checkcookie(L, 1, PTHREAD_COND_METATABLE);

	if ((error = pthread_cond_signal(&condp->cond)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_cond_timedwait(lua_State *L)
{
	struct timespec abstime;
	struct rccond *condp;
	struct rcmutex *mutexp;
	int error;

	condp = checkcookie(L, 1, PTHREAD_COND_METATABLE);
	mutexp = checkcookie(L, 2, PTHREAD_MUTEX_METATABLE);
	abstime.tv_sec = luaL_checkinteger(L, 3);
	abstime.tv_nsec = luaL_optinteger(L, 4, 0);

	if ((error = pthread_cond_timedwait(&condp->cond, &mutexp->mutex,
	    &abstime)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_cond_wait(lua_State *L)
{
	struct rccond *condp;
	struct rcmutex *mutexp;
	int error;

	condp = checkcookie(L, 1, PTHREAD_COND_METATABLE);
	mutexp = checkcookie(L, 2, PTHREAD_MUTEX_METATABLE);

	if ((error = pthread_cond_wait(&condp->cond, &mutexp->mutex)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

struct rcrwlock {
	pthread_rwlock_t lock;
	atomic_refcount refs;
};

static inline int
checkrwlockattr(lua_State *L, int idx, pthread_rwlockattr_t *attr)
{
	assert(lua_type(L, idx) == LUA_TTABLE);
	switch (lua_getfield(L, idx, "pshared")) {
	case LUA_TNUMBER: {
		int pshared = lua_tointeger(L, -1);

		if (pthread_rwlockattr_setpshared(attr, pshared) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	/* pthread_rwlockattr_setkind_np doesn't actually exist */
	return (0);
}

static inline void
rwlockattr_destroy(lua_State *L, pthread_rwlockattr_t *attr)
{
	int error;

	if ((error = pthread_rwlockattr_destroy(attr)) != 0) {
		fatal(L, "pthread_rwlockattr_destroy", error);
	}
}

static int
l_pthread_rwlock_new(lua_State *L)
{
	pthread_rwlockattr_t attr;
	struct rcrwlock *lockp;
	int error, error1;

	if ((error = pthread_rwlockattr_init(&attr)) != 0) {
		return (fatal(L, "pthread_rwlockattr_init", error));
	}

	switch (lua_type(L, 1)) {
	case LUA_TTABLE:
		if (checkrwlockattr(L, 1, &attr) != 0) {
			rwlockattr_destroy(L, &attr);
			return (luaL_argerror(L, 1, "invalid attr table"));
		}
		break;
	case LUA_TNIL:
	case LUA_TNONE:
		break;
	default:
		rwlockattr_destroy(L, &attr);
		return (luaL_argerror(L, 1, "invalid argument"));
	}

	if ((lockp = malloc(sizeof(*lockp))) == NULL) {
		rwlockattr_destroy(L, &attr);
		return (fatal(L, "malloc", ENOMEM));
	}
	error = pthread_rwlock_init(&lockp->lock, &attr);
	if ((error1 = pthread_rwlockattr_destroy(&attr)) != 0) {
		free(lockp);
		return (fatal(L, "pthread_rwlockattr_destroy", error1));
	}
	if (error != 0) {
		free(lockp);
		return (fail(L, error));
	}
	refcount_init(&lockp->refs, 1);
	return (new(L, lockp, PTHREAD_RWLOCK_METATABLE));
}

static int
l_pthread_rwlock_retain(lua_State *L)
{
	struct rcrwlock *lockp;

	lockp = checklightuserdata(L, 1);

	refcount_retain(&lockp->refs);
	return (new(L, lockp, PTHREAD_RWLOCK_METATABLE));
}

static int
l_pthread_rwlock_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_RWLOCK_METATABLE);

	return (1);
}

static int
l_pthread_rwlock_gc(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if (refcount_release(&lockp->refs)) {
		error = pthread_rwlock_destroy(&lockp->lock);
		free(lockp);
		if (error != 0) {
			return (fatal(L, "pthread_rwlock_destroy", error));
		}
	}
	return (0);
}

static int
l_pthread_rwlock_rdlock(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if ((error = pthread_rwlock_rdlock(&lockp->lock)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_rwlock_tryrdlock(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if ((error = pthread_rwlock_tryrdlock(&lockp->lock)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_rwlock_trywrlock(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if ((error = pthread_rwlock_trywrlock(&lockp->lock)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_rwlock_unlock(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if ((error = pthread_rwlock_unlock(&lockp->lock)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_rwlock_wrlock(lua_State *L)
{
	struct rcrwlock *lockp;
	int error;

	lockp = checkcookie(L, 1, PTHREAD_RWLOCK_METATABLE);

	if ((error = pthread_rwlock_wrlock(&lockp->lock)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

struct rckey {
	pthread_key_t key;
	atomic_refcount refs;
};

static int
l_pthread_key_create(lua_State *L)
{
	void (*destructor)(void *);
	struct rckey *keyp;
	int error;

	destructor = lua_islightuserdata(L, 1) ? lua_touserdata(L, 1) : NULL;

	if ((keyp = malloc(sizeof(*keyp))) == NULL) {
		return (fatal(L, "malloc", ENOMEM));
	}
	if ((error = pthread_key_create(&keyp->key, destructor)) != 0) {
		free(keyp);
		return (fail(L, error));
	}
	refcount_init(&keyp->refs, 1);
	return (new(L, keyp, PTHREAD_KEY_METATABLE));
}

static int
l_pthread_key_retain(lua_State *L)
{
	struct rckey *keyp;

	keyp = checklightuserdata(L, 1);

	refcount_retain(&keyp->refs);
	return (new(L, keyp, PTHREAD_KEY_METATABLE));
}

static int
l_pthread_key_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_KEY_METATABLE);

	return (1);
}

static int
l_pthread_key_gc(lua_State *L)
{
	struct rckey *keyp;
	int error;

	keyp = checkcookie(L, 1, PTHREAD_KEY_METATABLE);

	if (refcount_release(&keyp->refs)) {
		error = pthread_key_delete(keyp->key);
		free(keyp);
		if (error != 0) {
			return (fatal(L, "pthread_key_delete", error));
		}
	}
	return (0);
}

static int
l_pthread_key_getspecific(lua_State *L)
{
	struct rckey *keyp;
	void *value;

	keyp = checkcookie(L, 1, PTHREAD_KEY_METATABLE);

	value = pthread_getspecific(keyp->key);
	lua_pushlightuserdata(L, value);
	return (1);
}

static int
l_pthread_key_setspecific(lua_State *L)
{
	struct rckey *keyp;
	void *value;
	int error;

	keyp = checkcookie(L, 1, PTHREAD_KEY_METATABLE);
	value = checklightuserdata(L, 2);

	if ((error = pthread_setspecific(keyp->key, value)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

static int
l_pthread_getname_np(lua_State *L)
{
	char name[MAXCOMLEN + 1];
	struct rcthread *threadp;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);

	if ((error = pthread_getname_np(threadp->thread, name, sizeof(name)))
	    != 0) {
		return (fail(L, error));
	}
	lua_pushstring(L, name);
	return (1);
}

static int
l_pthread_setname_np(lua_State *L)
{
	struct rcthread *threadp;
	const char *name;
	int error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);
	name = luaL_checkstring(L, 2);

	if ((error = pthread_setname_np(threadp->thread, name)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}

#if __FreeBSD_version > 1500043
static int
l_pthread_sigqueue(lua_State *L)
{
	struct rcthread *threadp;
	union sigval value;
	int sig, error;

	threadp = checkcookie(L, 1, PTHREAD_METATABLE);
	sig = luaL_checkinteger(L, 2);
	if (lua_isinteger(L, 3)) {
		value.sival_int = lua_tointeger(L, 3);
	} else {
		value.sival_ptr = checklightuserdata(L, 3);
	}

	if ((error = pthread_sigqueue(threadp->thread, sig, value)) != 0) {
		return (fail(L, error));
	}
	return (success(L));
}
#endif

static int
l_pthread_cleanup_pop(lua_State *L)
{
	int idx, len;
	bool execute;

	execute = lua_toboolean(L, 1);

	getcleanupstack(L);
	idx = lua_gettop(L);
	tpop(L, idx);
	lua_remove(L, idx);
	lua_pushboolean(L, true);
	lua_insert(L, idx);
	if (!execute) {
		lua_settop(L, idx);
		return (1);
	}
	len = tunpack(L, -1);
	if (lua_pcall(L, len - 1, LUA_MULTRET, 0) != LUA_OK) {
		lua_pushboolean(L, false);
		lua_replace(L, idx);
	}
	return (lua_gettop(L) - idx + 1);
}

static int
l_pthread_cleanup_push(lua_State *L)
{
	int idx;

	tpack(L, lua_gettop(L));

	idx = lua_gettop(L);
	getcleanupstack(L);
	lua_pushvalue(L, idx);
	tpush(L, -2);
	return (0);
}

struct rcbarrier {
	pthread_barrier_t barrier;
	atomic_refcount refs;
};

static inline int
checkbarrierattr(lua_State *L, int idx, pthread_barrierattr_t *attr)
{
	assert(lua_type(L, idx) == LUA_TTABLE);
	switch (lua_getfield(L, idx, "pshared")) {
	case LUA_TNUMBER: {
		int pshared = lua_tointeger(L, -1);

		if (pthread_barrierattr_setpshared(attr, pshared) != 0) {
			return (-1);
		}
		break;
	}
	case LUA_TNIL:
		break;
	default:
		return (-1);
	}
	lua_pop(L, 1);
	return (0);
}

static inline void
barrierattr_destroy(lua_State *L, pthread_barrierattr_t *attr)
{
	int error;

	if ((error = pthread_barrierattr_destroy(attr)) != 0) {
		fatal(L, "pthread_barrierattr_destroy", error);
	}
}

static int
l_pthread_barrier_new(lua_State *L)
{
	pthread_barrierattr_t attr;
	struct rcbarrier *barrierp;
	unsigned count;
	int error, countidx, error1;

	if ((error = pthread_barrierattr_init(&attr)) != 0) {
		return (fatal(L, "pthread_barrierattr_init", error));
	}

	if (lua_type(L, 1) == LUA_TTABLE) {
		if (checkbarrierattr(L, 1, &attr) != 0) {
			barrierattr_destroy(L, &attr);
			return (luaL_argerror(L, 1, "invalid attr table"));
		}
		countidx = 2;
	} else {
		countidx = 1;
	}
	if (!lua_isinteger(L, countidx)) {
		barrierattr_destroy(L, &attr);
		return (luaL_typeerror(L, 1, "integer"));
	}
	count = lua_tointeger(L, countidx);

	if ((barrierp = malloc(sizeof(*barrierp))) == NULL) {
		barrierattr_destroy(L, &attr);
		return (fatal(L, "malloc", ENOMEM));
	}
	error = pthread_barrier_init(&barrierp->barrier, &attr, count);
	if ((error1 = pthread_barrierattr_destroy(&attr)) != 0) {
		free(barrierp);
		return (fatal(L, "pthread_barrierattr_destroy", error1));
	}
	if (error != 0) {
		free(barrierp);
		return (fail(L, error));
	}
	refcount_init(&barrierp->refs, 1);
	return (new(L, barrierp, PTHREAD_BARRIER_METATABLE));
}

static int
l_pthread_barrier_retain(lua_State *L)
{
	struct rcbarrier *barrierp;

	barrierp = checklightuserdata(L, 1);

	refcount_retain(&barrierp->refs);
	return (new(L, barrierp, PTHREAD_BARRIER_METATABLE));
}

static int
l_pthread_barrier_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_BARRIER_METATABLE);

	return (1);
}

static int
l_pthread_barrier_gc(lua_State *L)
{
	struct rcbarrier *barrierp;
	int error;

	barrierp = checkcookie(L, 1, PTHREAD_BARRIER_METATABLE);

	if (refcount_release(&barrierp->refs)) {
		error = pthread_barrier_destroy(&barrierp->barrier);
		free(barrierp);
		if (error != 0) {
			return (fatal(L, "pthread_barrier_destroy", error));
		}
	}
	return (0);
}

static int
l_pthread_barrier_wait(lua_State *L)
{
	struct rcbarrier *barrierp;
	int error;

	barrierp = checkcookie(L, 1, PTHREAD_BARRIER_METATABLE);

	if ((error = pthread_barrier_wait(&barrierp->barrier)) != 0) {
		if (error == PTHREAD_BARRIER_SERIAL_THREAD) {
			lua_pushinteger(L, error);
			return (1);
		}
		return (fail(L, error));
	}
	return (success(L));
}

/* TODO: variation using rcmutex and rccond? */
struct rcrendezvous {
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	lua_State *waiter;
	atomic_refcount refs;
};

static int
l_pthread_rendezvous_new(lua_State *L)
{
	struct rcrendezvous *rp;
	int error;

	if ((rp = malloc(sizeof(*rp))) == NULL) {
		return (fatal(L, "malloc", ENOMEM));
	}
	if ((error = pthread_mutex_init(&rp->mutex, NULL)) != 0) {
		free(rp);
		return (fatal(L, "pthread_mutex_init", error));
	}
	if ((error = pthread_cond_init(&rp->cond, NULL)) != 0) {
		pthread_mutex_destroy(&rp->mutex);
		free(rp);
		return (fatal(L, "pthread_cond_init", error));
	}
	rp->waiter = NULL;
	refcount_init(&rp->refs, 1);
	return (new(L, rp, PTHREAD_RENDEZVOUS_METATABLE));
}

static int
l_pthread_rendezvous_retain(lua_State *L)
{
	struct rcrendezvous *rp;

	rp = checklightuserdata(L, 1);

	refcount_retain(&rp->refs);
	return (new(L, rp, PTHREAD_RENDEZVOUS_METATABLE));
}

static int
l_pthread_rendezvous_gc(lua_State *L)
{
	struct rcrendezvous *rp;
	int error1, error2;

	rp = checkcookie(L, 1, PTHREAD_RENDEZVOUS_METATABLE);

	if (refcount_release(&rp->refs)) {
		error1 = pthread_cond_destroy(&rp->cond);
		error2 = pthread_mutex_destroy(&rp->mutex);
		free(rp);
		if (error1 != 0) {
			return (fatal(L, "pthread_cond_destroy", error1));
		}
		if (error2 != 0) {
			return (fatal(L, "pthread_mutex_destroy", error2));
		}
	}
	return (0);
}

static int
l_pthread_rendezvous_cookie(lua_State *L)
{
	checkcookieuv(L, 1, PTHREAD_RENDEZVOUS_METATABLE);

	return (1);
}

static inline int
exchange(lua_State *L, lua_State *l, int idx, int narg)
{
	int nres, error;

	nres = lua_tointeger(l, -1);
	lua_pop(l, 1);
	/* Copy results from waiter. */
	if ((error = copyn(l, L, lua_gettop(l) - nres + 1, nres)) != 0) {
		lua_pushfstring(l,
		    "bad argument #%d to 'exchange' (non-serializable value)",
		    error - 1);
		lua_pushinteger(l, -1);
		lua_pushliteral(L, "other thread attempted invalid 'exchange'");
		return (-1);
	}
	/* Copy args to waiter. */
	if ((error = copyn(L, l, idx, narg)) != 0) {
		lua_pushliteral(l, "other thread attempted invalid 'exchange'");
		lua_pushinteger(l, -1);
		lua_pushfstring(L,
		    "bad argument #%d to 'exchange' (non-serializable value)",
		    error - 1);
		return (-1);
	}
	lua_pushinteger(l, narg);
	return (nres);
}

static int
l_pthread_rendezvous_exchange(lua_State *L)
{
	struct rcrendezvous *rp;
	int narg, nres, error;

	narg = lua_gettop(L) - 1;
	rp = checkcookie(L, 1, PTHREAD_RENDEZVOUS_METATABLE);

	if ((error = pthread_mutex_lock(&rp->mutex)) != 0) {
		return (fatal(L, "pthread_mutex_lock", error));
	}
	if (rp->waiter == NULL) {
		lua_pushinteger(L, narg);
		rp->waiter = L;
		if ((error = pthread_cond_wait(&rp->cond, &rp->mutex)) == 0) {
			nres = lua_tointeger(L, -1);
			lua_pop(L, 1);
		} else {
			char msg[NL_TEXTMAX];

			/* XXX: sucks to be the other thread, maybe poison? */
			rp->waiter = NULL;
			strerror_r(error, msg, sizeof(msg));
			lua_pushfstring(L, "pthread_cond_wait: %s", msg);
			nres = -1;
		}
	} else {
		nres = exchange(L, rp->waiter, 2, narg);
		rp->waiter = NULL;
		if ((error = pthread_cond_signal(&rp->cond)) != 0) {
			char msg[NL_TEXTMAX];

			/* XXX: sucks to be the other thread */
			strerror_r(error, msg, sizeof(msg));
			lua_pushfstring(L, "pthread_cond_signal: %s", msg);
			nres = -1;
		}
	}
	if ((error = pthread_mutex_unlock(&rp->mutex)) != 0) {
		return (fatal(L, "pthread_mutex_unlock", error));
	}
	return (nres < 0 ? lua_error(L) : nres);
}

static int
l_pthread_rendezvous_timedexchange(lua_State *L)
{
	struct timespec abstime;
	struct rcrendezvous *rp;
	int narg, nres, error;

	narg = lua_gettop(L) - 3;
	rp = checkcookie(L, 1, PTHREAD_RENDEZVOUS_METATABLE);
	abstime.tv_sec = luaL_checkinteger(L, 2);
	abstime.tv_nsec = luaL_checkinteger(L, 3);

	if ((error = pthread_mutex_timedlock(&rp->mutex, &abstime)) != 0) {
		if (error == ETIMEDOUT) {
			lua_pushboolean(L, false);
			return (1);
		}
		return (fatal(L, "pthread_mutex_lock", error));
	}
	if (rp->waiter == NULL) {
		lua_pushinteger(L, narg);
		rp->waiter = L;
		if ((error = pthread_cond_timedwait(&rp->cond, &rp->mutex,
		    &abstime)) == 0) {
			nres = lua_tointeger(L, -1);
			lua_pop(L, 1);
		} else {
			rp->waiter = NULL;
			if (error == ETIMEDOUT) {
				nres = -2;
			} else {
				char msg[NL_TEXTMAX];

				/*
				 * XXX: sucks to be the other thread,
				 * maybe poison?
				 */
				strerror_r(error, msg, sizeof(msg));
				lua_pushfstring(L, "pthread_cond_wait: %s",
				    msg);
				nres = -1;
			}
		}
	} else {
		nres = exchange(L, rp->waiter, 4, narg);
		rp->waiter = NULL;
		if ((error = pthread_cond_signal(&rp->cond)) != 0) {
			char msg[NL_TEXTMAX];

			/* XXX: sucks to be the other thread */
			strerror_r(error, msg, sizeof(msg));
			lua_pushfstring(L, "pthread_cond_signal: %s", msg);
			nres = -1;
		}
	}
	if ((error = pthread_mutex_unlock(&rp->mutex)) != 0) {
		return (fatal(L, "pthread_mutex_unlock", error));
	}
	switch (nres) {
	case -1:
		return (lua_error(L));
	case -2:
		lua_pushboolean(L, false);
		return (1);
	default:
		lua_pushboolean(L, true);
		lua_insert(L, lua_gettop(L) - ++nres);
		return (nres);
	}
}

static const struct luaL_Reg l_pthread_funcs[] = {
	{"create", l_pthread_create}, /* (...) */
	{"retain", l_pthread_retain},
	{"exit", l_pthread_exit}, /* (...) */
	{"self", l_pthread_self},
	{"setcancelstate", l_pthread_setcancelstate},
	{"setcanceltype", l_pthread_setcanceltype},
	{"testcancel", l_pthread_testcancel}, /* (...) */
	{"yield", l_pthread_yield},
	{"getthreadid_np", l_pthread_getthreadid_np},
	{"main_np", l_pthread_main_np},
	{"multi_np", l_pthread_multi_np},
	{"resume_all_np", l_pthread_resume_all_np},
#if __FreeBSD_version > 1500043
	{"signals_block_np", l_pthread_signals_block_np},
	{"signals_unblock_np", l_pthread_signals_unblock_np},
#endif
	{"single_np", l_pthread_single_np},
	{"suspend_all_np", l_pthread_suspend_all_np},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_meta[] = {
	{"__eq", l_pthread_equal},
	{"__gc", l_pthread_gc},
	{"cookie", l_pthread_cookie},
	{"cancel", l_pthread_cancel},
	{"detach", l_pthread_detach},
	{"equal", l_pthread_equal},
	{"join", l_pthread_join},
	{"attr_get_np", l_pthread_attr_get_np},
	{"getaffinity_np", l_pthread_getaffinity_np},
	{"setaffinity_np", l_pthread_setaffinity_np},
	{"resume_np", l_pthread_resume_np},
	{"peekjoin_np", l_pthread_peekjoin_np},
	{"suspend_np", l_pthread_suspend_np},
	{"timedjoin_np", l_pthread_timedjoin_np},
	{"getname_np", l_pthread_getname_np},
	{"setname_np", l_pthread_setname_np},
#if __FreeBSD_version > 1500043
	{"sigqueue", l_pthread_sigqueue},
#endif
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_once_funcs[] = {
	{"new", l_pthread_once_new},
	{"retain", l_pthread_once_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_once_meta[] = {
	{"__call", l_pthread_once_call}, /* (...) */
	{"__gc", l_pthread_once_gc},
	{"cookie", l_pthread_once_cookie},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_mutex_funcs[] = {
	{"new", l_pthread_mutex_new},
	{"retain", l_pthread_mutex_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_mutex_meta[] = {
	{"__gc", l_pthread_mutex_gc},
	{"cookie", l_pthread_mutex_cookie},
	{"lock", l_pthread_mutex_lock},
	{"timedlock", l_pthread_mutex_timedlock},
	{"trylock", l_pthread_mutex_trylock},
	{"unlock", l_pthread_mutex_unlock},
	{"getspinloops_np", l_pthread_mutex_getspinloops_np},
	{"setspinloops_np", l_pthread_mutex_setspinloops_np},
	{"getyieldloops_np", l_pthread_mutex_getyieldloops_np},
	{"setyieldloops_np", l_pthread_mutex_setyieldloops_np},
	{"isowned_np", l_pthread_mutex_isowned_np},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_cond_funcs[] = {
	{"new", l_pthread_cond_new},
	{"retain", l_pthread_cond_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_cond_meta[] = {
	{"__gc", l_pthread_cond_gc},
	{"cookie", l_pthread_cond_cookie},
	{"broadcast", l_pthread_cond_broadcast},
	{"signal", l_pthread_cond_signal},
	{"timedwait", l_pthread_cond_timedwait},
	{"wait", l_pthread_cond_wait},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_rwlock_funcs[] = {
	{"new", l_pthread_rwlock_new},
	{"retain", l_pthread_rwlock_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_rwlock_meta[] = {
	{"__gc", l_pthread_rwlock_gc},
	{"cookie", l_pthread_rwlock_cookie},
	{"rdlock", l_pthread_rwlock_rdlock},
	{"tryrdlock", l_pthread_rwlock_tryrdlock},
	{"trywrlock", l_pthread_rwlock_trywrlock},
	{"unlock", l_pthread_rwlock_unlock},
	{"wrlock", l_pthread_rwlock_wrlock},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_key_funcs[] = {
	{"create", l_pthread_key_create},
	{"retain", l_pthread_key_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_key_meta[] = {
	{"__gc", l_pthread_key_gc},
	{"cookie", l_pthread_key_cookie},
	{"getspecific", l_pthread_key_getspecific},
	{"setspecific", l_pthread_key_setspecific},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_cleanup_funcs[] = {
	/* atfork handlers tricky to wrap */
	{"pop", l_pthread_cleanup_pop},
	{"push", l_pthread_cleanup_push},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_barrier_funcs[] = {
	{"new", l_pthread_barrier_new},
	{"retain", l_pthread_barrier_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_barrier_meta[] = {
	{"__gc", l_pthread_barrier_gc},
	{"cookie", l_pthread_barrier_cookie},
	{"wait", l_pthread_barrier_wait},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_rendezvous_funcs[] = {
	{"new", l_pthread_rendezvous_new},
	{"retain", l_pthread_rendezvous_retain},
	{NULL, NULL}
};

static const struct luaL_Reg l_pthread_rendezvous_meta[] = {
	{"__gc", l_pthread_rendezvous_gc},
	{"cookie", l_pthread_rendezvous_cookie},
	{"exchange", l_pthread_rendezvous_exchange},
	{"timedexchange", l_pthread_rendezvous_timedexchange},
	{NULL, NULL}
};

int
luaopen_pthread(lua_State *L)
{
	int error;

	/* A thread made by pthread.create() already has a cleanup stack. */
	getcleanupstack(L);
	if (lua_isnil(L, -1)) {
		initcleanupstack(L);
	}
	lua_pop(L, 1);

	/* Load cpuset module for its metatable. */
	lua_getglobal(L, "require");
	lua_pushstring(L, "sys.cpuset");
	lua_call(L, 1, 0);

	luaL_newmetatable(L, PTHREAD_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_meta, 0);

	luaL_newmetatable(L, PTHREAD_ONCE_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_once_meta, 0);

	luaL_newmetatable(L, PTHREAD_MUTEX_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_mutex_meta, 0);

	luaL_newmetatable(L, PTHREAD_COND_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_cond_meta, 0);

	luaL_newmetatable(L, PTHREAD_RWLOCK_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_rwlock_meta, 0);

	luaL_newmetatable(L, PTHREAD_KEY_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_key_meta, 0);

	luaL_newmetatable(L, PTHREAD_BARRIER_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_barrier_meta, 0);

	luaL_newmetatable(L, PTHREAD_RENDEZVOUS_METATABLE);
	lua_pushvalue(L, -1);
	lua_setfield(L, -2, "__index");
	luaL_setfuncs(L, l_pthread_rendezvous_meta, 0);

	luaL_newlib(L, l_pthread_funcs);

	luaL_newlib(L, l_pthread_once_funcs);
	lua_setfield(L, -2, "once");

	luaL_newlib(L, l_pthread_mutex_funcs);
#define DEFINE(ident) ({ \
	lua_pushinteger(L, PTHREAD_MUTEX_ ## ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(ERRORCHECK);
	DEFINE(RECURSIVE);
	DEFINE(NORMAL);
	DEFINE(ADAPTIVE_NP);
	DEFINE(TYPE_MAX);
	DEFINE(DEFAULT);

	DEFINE(STALLED);
	DEFINE(ROBUST);
#undef DEFINE
	lua_setfield(L, -2, "mutex");

	luaL_newlib(L, l_pthread_cond_funcs);
	lua_setfield(L, -2, "cond");

	luaL_newlib(L, l_pthread_rwlock_funcs);
	lua_setfield(L, -2, "rwlock");

	luaL_newlib(L, l_pthread_key_funcs);
	lua_setfield(L, -2, "key");

	luaL_newlib(L, l_pthread_cleanup_funcs);
	lua_setfield(L, -2, "cleanup");

	luaL_newlib(L, l_pthread_barrier_funcs);
	lua_pushinteger(L, PTHREAD_BARRIER_SERIAL_THREAD);
	lua_setfield(L, -2, "SERIAL_THREAD");
	lua_setfield(L, -2, "barrier");

	luaL_newlib(L, l_pthread_rendezvous_funcs);
	lua_setfield(L, -2, "rendezvous");

#define DEFINE(ident) ({ \
	lua_pushinteger(L, PTHREAD_ ## ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(DESTRUCTOR_ITERATIONS);
	DEFINE(KEYS_MAX);
	DEFINE(STACK_MIN);
	DEFINE(THREADS_MAX);

	DEFINE(DETACHED);
	DEFINE(SCOPE_SYSTEM);
	DEFINE(INHERIT_SCHED);
	DEFINE(NOFLOAT);

	DEFINE(CREATE_DETACHED);
	DEFINE(CREATE_JOINABLE);
	DEFINE(SCOPE_PROCESS);
	DEFINE(EXPLICIT_SCHED);

	DEFINE(PROCESS_PRIVATE);
	DEFINE(PROCESS_SHARED);

	DEFINE(CANCEL_ENABLE);
	DEFINE(CANCEL_DISABLE);
	DEFINE(CANCEL_DEFERRED);
	DEFINE(CANCEL_ASYNCHRONOUS);

	DEFINE(PRIO_NONE);
	DEFINE(PRIO_INHERIT);
	DEFINE(PRIO_PROTECT);
#undef DEFINE
	return (1);
}
