SUBDIR= \
	aio \
	b64 \
	capsicum_helpers \
	dirent \
	fcntl \
	grp \
	libcasper \
	libdevinfo \
	libdevstat \
	libefivar \
	libfetch \
	libgeom \
	libifconfig \
	libkvm \
	libmagic \
	libmd \
	libnv \
	libpathconv \
	libpthread \
	libutil \
	mqueue \
	netdb \
	netinet \
	netlink \
	pwd \
	readpassphrase \
	signal \
	stdio \
	sys \
	syslog \
	time \
	unistd \
	xor \

.include "Makefile.inc"

.if exists(${SRCTOP}/contrib/bsddialog/lib/bsddialog.h)
SUBDIR+=libbsddialog
.endif
.if exists(/usr/include/libnvpair.h)
SUBDIR+=libbe
SUBDIR+=libnvpair
SUBDIR+=libzfs
.endif
.if exists(/usr/include/dpv.h)
SUBDIR+=libdpv
.endif

MANDOC_CMD=	sh ../manlint.sh

.include <bsd.subdir.mk>
