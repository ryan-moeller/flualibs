SHLIB_NAME=	efivar.so
SRCS+=	lua_efivar.c
CFLAGS+=${FLUA_CFLAGS}
LDADD+=	-lefivar -lgeom
MAN=	efivar.3lua

.include "../Makefile.inc"
.include <bsd.lib.mk>
