DIRS=	FLUA_SYS
FLUA_SYS=	${LIBDIR}/flua/sys

.include <bsd.own.mk>
.include <bsd.dirs.mk>

SUBDIR=	\
	acl \
	capsicum \
	cpuset \
	event \
	eventfd \
	extattr \
	limits \
	linker \
	mac \
	module \
	procdesc \
	reboot \
	socket \
	stat \
	sysctl \
	uio \
	user \

.if exists(/usr/include/sys/inotify.h)
SUBDIR+=inotify
.endif

.if exists(/usr/include/sys/timerfd.h)
SUBDIR+=timerfd
.endif

.include <bsd.subdir.mk>
