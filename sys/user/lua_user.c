/*
 * Copyright (c) 2023-2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/user.h>
#include <errno.h>

#include <lua.h>
#include <lauxlib.h>

#include "sys/socket/lua_socket.h"
#include "sys/user/lua_user.h"
#include "array.h"
#include "utils.h"

int luaopen_sys_user(lua_State *);

static int
l_kinfo_proc_index(lua_State *L)
{
	struct kinfo_proc *p;
	const char *field;

	p = checkcookie(L, 1, KINFO_PROC_METATABLE);
	field = luaL_checkstring(L, 2);

#define PTRFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_pushinteger(L, (uintptr_t)p->ki_ ## name); \
		return (1); \
	} \
})
#define INTFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_pushinteger(L, p->ki_ ## name); \
		return (1); \
	} \
})
#define INTSFIELD(name, len) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_createtable(L, len, 0); \
		for (int i = 0; i < len; i++) { \
			lua_pushinteger(L, p->ki_ ## name[i]); \
			lua_rawseti(L, -2, i + 1); \
		} \
		return (1); \
	} \
})
#define STRFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_pushstring(L, p->ki_ ## name); \
		return (1); \
	} \
})
#define SIGSETFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_pushlstring(L, (char *)&p->ki_ ## name, sizeof(sigset_t)); \
		return (1); \
	} \
})
#define TVFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		pushtimeval(L, &p->ki_ ## name); \
		return (1); \
	} \
})
#define RUFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		pushrusage(L, &p->ki_ ## name); \
		return (1); \
	} \
})
	INTFIELD(structsize);
	INTFIELD(layout);
	PTRFIELD(args);
	PTRFIELD(paddr);
	PTRFIELD(addr);
	PTRFIELD(tracep);
	PTRFIELD(textvp);
	PTRFIELD(fd);
	PTRFIELD(vmspace);
	PTRFIELD(wchan);
	INTFIELD(pid);
	INTFIELD(ppid);
	INTFIELD(pgid);
	INTFIELD(tpgid);
	INTFIELD(sid);
	INTFIELD(tsid);
	INTFIELD(jobc);
	INTFIELD(tdev_freebsd11);
	SIGSETFIELD(siglist);
	SIGSETFIELD(sigmask);
	SIGSETFIELD(sigignore);
	SIGSETFIELD(sigcatch);
	INTFIELD(uid);
	INTFIELD(ruid);
	INTFIELD(svuid);
	INTFIELD(rgid);
	INTFIELD(svgid);
	INTFIELD(ngroups);
	INTSFIELD(groups, KI_NGROUPS);
	INTFIELD(size);
	INTFIELD(rssize);
	INTFIELD(swrss);
	INTFIELD(tsize);
	INTFIELD(dsize);
	INTFIELD(ssize);
	INTFIELD(xstat);
	INTFIELD(acflag);
	INTFIELD(pctcpu);
	INTFIELD(estcpu);
	INTFIELD(slptime);
	INTFIELD(swtime);
	INTFIELD(cow);
	INTFIELD(runtime);
	TVFIELD(start);
	TVFIELD(childtime);
	INTFIELD(flag);
	INTFIELD(kiflag);
	INTFIELD(traceflag);
	INTFIELD(stat);
	INTFIELD(nice);
	INTFIELD(lock);
	INTFIELD(rqindex);
	INTFIELD(oncpu_old);
	INTFIELD(lastcpu_old);
	STRFIELD(tdname);
	STRFIELD(wmesg);
	STRFIELD(login);
	STRFIELD(lockname);
	STRFIELD(comm);
	STRFIELD(emul);
	STRFIELD(loginclass);
	STRFIELD(moretdname);
	INTFIELD(tdev);
	INTFIELD(oncpu);
	INTFIELD(lastcpu);
	INTFIELD(tracer);
	INTFIELD(flag2);
	INTFIELD(fibnum);
	INTFIELD(cr_flags);
	INTFIELD(jid);
	INTFIELD(numthreads);
	INTFIELD(tid);
	if (strcmp(field, "pri") == 0) {
		lua_createtable(L, 0, 4);
#define FIELD(name) ({ \
		lua_pushinteger(L, p->ki_pri.pri_ ## name); \
		lua_setfield(L, -2, #name); \
})
		FIELD(class);
		FIELD(level);
		FIELD(native);
		FIELD(user);
#undef FIELD
		return (1);
	}
	RUFIELD(rusage);
	RUFIELD(rusage_ch);
	PTRFIELD(pcb);
	PTRFIELD(kstack);
	PTRFIELD(udata);
	PTRFIELD(tdaddr);
	PTRFIELD(pd);
#if __FreeBSD_version > 1500044
	PTRFIELD(uerrmsg);
#endif
	INTFIELD(sflag);
	INTFIELD(tdflags);
#undef PTRFIELD
#undef INTFIELD
#undef INTSFIELD
#undef STRFIELD
#undef SIGSETFIELD
#undef TVFIELD
	/* No field name match. */
	return (0);
}

static const struct luaL_Reg l_kinfo_proc_meta[] = {
	{"__index", l_kinfo_proc_index},
	{NULL, NULL}
};

/* The members of kf_un overlap, so only expose the one matching the type. */
static int
pushkinfofileun(lua_State *L, const struct kinfo_file *kif, const char *field)
{
#define FIELD(name, member) ({ \
	lua_pushinteger(L, (lua_Integer)(member)); \
	lua_setfield(L, -2, #name); \
})
#define ADDR(name, member) ({ \
	pushaddr(L, (const struct sockaddr *)&(member)); \
	lua_setfield(L, -2, #name); \
})
	if (strcmp(field, "sock") == 0 && kif->kf_type == KF_TYPE_SOCKET) {
		const typeof(kif->kf_un.kf_sock) *un = &kif->kf_un.kf_sock;

		lua_createtable(L, 0, 11);
		FIELD(sendq, un->kf_sock_sendq);
		FIELD(domain, un->kf_sock_domain0);
		FIELD(type, un->kf_sock_type0);
		FIELD(protocol, un->kf_sock_protocol0);
		ADDR(local, un->kf_sa_local);
		ADDR(peer, un->kf_sa_peer);
		FIELD(pcb, un->kf_sock_pcb);
		FIELD(unpconn, un->kf_sock_unpconn);
		FIELD(snd_sb_state, un->kf_sock_snd_sb_state);
		FIELD(rcv_sb_state, un->kf_sock_rcv_sb_state);
		FIELD(recvq, un->kf_sock_recvq);
		return (1);
	}
	if (strcmp(field, "file") == 0 &&
	    (kif->kf_type == KF_TYPE_VNODE || kif->kf_type == KF_TYPE_FIFO ||
	    kif->kf_type == KF_TYPE_DEV || kif->kf_type == KF_TYPE_SHM)) {
		const typeof(kif->kf_un.kf_file) *un = &kif->kf_un.kf_file;

		lua_createtable(L, 0, 7);
		FIELD(type, un->kf_file_type);
		FIELD(nlink, un->kf_file_nlink);
		FIELD(fsid, un->kf_file_fsid);
		FIELD(rdev, un->kf_file_rdev);
		FIELD(fileid, un->kf_file_fileid);
		FIELD(size, un->kf_file_size);
		FIELD(mode, un->kf_file_mode);
		return (1);
	}
	if (strcmp(field, "sem") == 0 && kif->kf_type == KF_TYPE_SEM) {
		const typeof(kif->kf_un.kf_sem) *un = &kif->kf_un.kf_sem;

		lua_createtable(L, 0, 2);
		FIELD(value, un->kf_sem_value);
		FIELD(mode, un->kf_sem_mode);
		return (1);
	}
	if (strcmp(field, "pipe") == 0 && kif->kf_type == KF_TYPE_PIPE) {
		const typeof(kif->kf_un.kf_pipe) *un = &kif->kf_un.kf_pipe;

		lua_createtable(L, 0, 6);
		FIELD(addr, un->kf_pipe_addr);
		FIELD(peer, un->kf_pipe_peer);
		FIELD(buffer_cnt, un->kf_pipe_buffer_cnt);
		FIELD(buffer_in, un->kf_pipe_buffer_in);
		FIELD(buffer_out, un->kf_pipe_buffer_out);
		FIELD(buffer_size, un->kf_pipe_buffer_size);
		return (1);
	}
	if (strcmp(field, "pts") == 0 && kif->kf_type == KF_TYPE_PTS) {
		const typeof(kif->kf_un.kf_pts) *un = &kif->kf_un.kf_pts;

		lua_createtable(L, 0, 1);
		FIELD(dev, un->kf_pts_dev);
		return (1);
	}
	if (strcmp(field, "proc") == 0 && kif->kf_type == KF_TYPE_PROCDESC) {
		const typeof(kif->kf_un.kf_proc) *un = &kif->kf_un.kf_proc;

		lua_createtable(L, 0, 1);
		FIELD(pid, un->kf_pid);
		return (1);
	}
	if (strcmp(field, "kqueue") == 0 && kif->kf_type == KF_TYPE_KQUEUE) {
		const typeof(kif->kf_un.kf_kqueue) *un = &kif->kf_un.kf_kqueue;

		lua_createtable(L, 0, 3);
		FIELD(addr, un->kf_kqueue_addr);
		FIELD(count, un->kf_kqueue_count);
		FIELD(state, un->kf_kqueue_state);
		return (1);
	}
#ifdef KF_TYPE_EVENTFD
	if (strcmp(field, "eventfd") == 0 && kif->kf_type == KF_TYPE_EVENTFD) {
		const typeof(kif->kf_un.kf_eventfd) *un = &kif->kf_un.kf_eventfd;

		lua_createtable(L, 0, 3);
		FIELD(value, un->kf_eventfd_value);
		FIELD(flags, un->kf_eventfd_flags);
		FIELD(addr, un->kf_eventfd_addr);
		return (1);
	}
#endif
#ifdef KF_TYPE_TIMERFD
	if (strcmp(field, "timerfd") == 0 && kif->kf_type == KF_TYPE_TIMERFD) {
		const typeof(kif->kf_un.kf_timerfd) *un = &kif->kf_un.kf_timerfd;

		lua_createtable(L, 0, 3);
		FIELD(clockid, un->kf_timerfd_clockid);
		FIELD(flags, un->kf_timerfd_flags);
		FIELD(addr, un->kf_timerfd_addr);
		return (1);
	}
#endif
#ifdef KF_TYPE_INOTIFY
	if (strcmp(field, "inotify") == 0 && kif->kf_type == KF_TYPE_INOTIFY) {
		const typeof(kif->kf_un.kf_inotify) *un = &kif->kf_un.kf_inotify;

		lua_createtable(L, 0, 2);
		FIELD(npending, un->kf_inotify_npending);
		FIELD(nbpending, un->kf_inotify_nbpending);
		return (1);
	}
#endif
#ifdef KF_TYPE_JAILDESC
	if (strcmp(field, "jail") == 0 && kif->kf_type == KF_TYPE_JAILDESC) {
		const typeof(kif->kf_un.kf_jail) *un = &kif->kf_un.kf_jail;

		lua_createtable(L, 0, 1);
		FIELD(jid, un->kf_jid);
		return (1);
	}
#endif
#ifdef KF_TYPE_NTSYNC
	if (strcmp(field, "ntsync") == 0 && kif->kf_type == KF_TYPE_NTSYNC) {
		const typeof(kif->kf_un.kf_ntsync) *un = &kif->kf_un.kf_ntsync;

		lua_createtable(L, 0, 3);
		FIELD(type, un->kf_ntsync_type);
		FIELD(dev, un->kf_ntsync_dev);
		switch (un->kf_ntsync_type) {
		case KF_NTSYNC_TYPE_SEM:
			FIELD(count, un->kf_ntsync_un.kf_ntsync_sem.count);
			FIELD(max, un->kf_ntsync_un.kf_ntsync_sem.max);
			break;
		case KF_NTSYNC_TYPE_MUTEX:
			FIELD(owner, un->kf_ntsync_un.kf_ntsync_mutex.owner);
			FIELD(count, un->kf_ntsync_un.kf_ntsync_mutex.count);
			break;
		case KF_NTSYNC_TYPE_EVENT:
			FIELD(signaled,
			    un->kf_ntsync_un.kf_ntsync_event.signaled);
			FIELD(manual, un->kf_ntsync_un.kf_ntsync_event.manual);
			break;
		}
		return (1);
	}
#endif
#undef FIELD
#undef ADDR
	return (0);
}

static int
l_kinfo_file_index(lua_State *L)
{
	const struct kinfo_file *kif;
	const char *field;

	kif = checkcookie(L, 1, KINFO_FILE_METATABLE);
	field = luaL_checkstring(L, 2);

#define INTFIELD(name) ({ \
	if (strcmp(field, #name) == 0) { \
		lua_pushinteger(L, kif->kf_ ## name); \
		return (1); \
	} \
})
	INTFIELD(structsize);
	INTFIELD(type);
	INTFIELD(fd);
	INTFIELD(ref_count);
	INTFIELD(flags);
	INTFIELD(offset);
	INTFIELD(status);
#undef INTFIELD
	if (strcmp(field, "path") == 0) {
		lua_pushlstring(L, kif->kf_path,
		    strnlen(kif->kf_path, sizeof(kif->kf_path)));
		return (1);
	}
	return (pushkinfofileun(L, kif, field));
}

static const struct luaL_Reg l_kinfo_file_meta[] = {
	{"__index", l_kinfo_file_index},
	{NULL, NULL}
};

static const struct luaL_Reg l_user_funcs[] = {
	{NULL, NULL}
};

int
luaopen_sys_user(lua_State *L)
{
	luaL_newmetatable(L, KINFO_FILE_METATABLE);
	luaL_setfuncs(L, l_kinfo_file_meta, 0);

	luaL_newmetatable(L, KINFO_PROC_METATABLE);
	luaL_setfuncs(L, l_kinfo_proc_meta, 0);

	newarraymeta(L, KINFO_PROCS_METATABLE,
	    sizeof(struct kinfo_proc), KINFO_PROC_METATABLE);

	luaL_newlib(L, l_user_funcs);
#define DEFINE(ident) ({ \
	lua_pushinteger(L, ident); \
	lua_setfield(L, -2, #ident); \
})
	DEFINE(KF_TYPE_NONE);
	DEFINE(KF_TYPE_VNODE);
	DEFINE(KF_TYPE_SOCKET);
	DEFINE(KF_TYPE_PIPE);
	DEFINE(KF_TYPE_FIFO);
	DEFINE(KF_TYPE_KQUEUE);
	DEFINE(KF_TYPE_MQUEUE);
	DEFINE(KF_TYPE_SHM);
	DEFINE(KF_TYPE_SEM);
	DEFINE(KF_TYPE_PTS);
	DEFINE(KF_TYPE_PROCDESC);
	DEFINE(KF_TYPE_DEV);
#ifdef KF_TYPE_EVENTFD
	DEFINE(KF_TYPE_EVENTFD);
#endif
#ifdef KF_TYPE_TIMERFD
	DEFINE(KF_TYPE_TIMERFD);
#endif
#ifdef KF_TYPE_INOTIFY
	DEFINE(KF_TYPE_INOTIFY);
#endif
#ifdef KF_TYPE_JAILDESC
	DEFINE(KF_TYPE_JAILDESC);
#endif
#ifdef KF_TYPE_NTSYNC
	DEFINE(KF_TYPE_NTSYNC);
	DEFINE(KF_NTSYNC_TYPE_DEV);
	DEFINE(KF_NTSYNC_TYPE_SEM);
	DEFINE(KF_NTSYNC_TYPE_MUTEX);
	DEFINE(KF_NTSYNC_TYPE_EVENT);
#endif
	DEFINE(KF_TYPE_UNKNOWN);

	DEFINE(KF_VTYPE_VNON);
	DEFINE(KF_VTYPE_VREG);
	DEFINE(KF_VTYPE_VDIR);
	DEFINE(KF_VTYPE_VBLK);
	DEFINE(KF_VTYPE_VCHR);
	DEFINE(KF_VTYPE_VLNK);
	DEFINE(KF_VTYPE_VSOCK);
	DEFINE(KF_VTYPE_VFIFO);
	DEFINE(KF_VTYPE_VBAD);
	DEFINE(KF_VTYPE_UNKNOWN);

	DEFINE(KF_FD_TYPE_CWD);
	DEFINE(KF_FD_TYPE_ROOT);
	DEFINE(KF_FD_TYPE_JAIL);
	DEFINE(KF_FD_TYPE_TRACE);
	DEFINE(KF_FD_TYPE_TEXT);
	DEFINE(KF_FD_TYPE_CTTY);

	DEFINE(KF_FLAG_READ);
	DEFINE(KF_FLAG_WRITE);
	DEFINE(KF_FLAG_APPEND);
	DEFINE(KF_FLAG_ASYNC);
	DEFINE(KF_FLAG_FSYNC);
	DEFINE(KF_FLAG_NONBLOCK);
	DEFINE(KF_FLAG_DIRECT);
	DEFINE(KF_FLAG_HASLOCK);
	DEFINE(KF_FLAG_SHLOCK);
	DEFINE(KF_FLAG_EXLOCK);
	DEFINE(KF_FLAG_NOFOLLOW);
	DEFINE(KF_FLAG_CREAT);
	DEFINE(KF_FLAG_TRUNC);
	DEFINE(KF_FLAG_EXCL);
	DEFINE(KF_FLAG_EXEC);
#undef DEFINE
	return (1);
}
