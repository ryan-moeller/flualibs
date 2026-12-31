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

CHECKDIR=	${.OBJDIR}/checkdir

# Install to a temporary directory, so that the tests load the modules which
# were just built instead of the ones on the system.
check: .PHONY
	${_+_}cd ${.CURDIR}; ${MAKE} all
	rm -rf ${CHECKDIR}
	mkdir -p ${CHECKDIR}${SHLIBDIR}
	${_+_}cd ${.CURDIR}; ${MAKE} install DESTDIR=${CHECKDIR} \
	    MK_DEBUG_FILES=no MK_INSTALL_AS_USER=yes MK_MAN=no
	LUA_CPATH="${CHECKDIR}${SHLIBDIR}/?.so;;" \
	    kyua test -k ${.CURDIR}/Kyuafile -r ${CHECKDIR}/results.db || \
	    { kyua report -r ${CHECKDIR}/results.db --verbose \
	    --results-filter=broken,failed; false; }

clean:
	rm -rf ${CHECKDIR}

.include <bsd.subdir.mk>
