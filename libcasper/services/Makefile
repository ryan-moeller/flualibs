DIRS+=	FLUA_CASPER
FLUA_CASPER=	${LIBDIR}/flua/casper

.include <bsd.own.mk>
.include <bsd.dirs.mk>

SUBDIR=	\
	fileargs \
	grp \
	net \
	pwd \
	sysctl \
	syslog \

.if exists(/usr/include/casper/cap_netdb.h)
SUBDIR+=netdb
.endif

.include <bsd.subdir.mk>
