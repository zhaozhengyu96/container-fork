SUBARCH ?= $(shell uname -m)
ARCH    ?= $(shell echo $(SUBARCH) | sed	\
		-e s/x86_64/x86/		\
		-e s/aarch64.*/arm64/)

ifeq ($(ARCH),arm64)
	ARCH	:= aarch64
endif


CC	:= gcc
LIBDIR  := ../lib
LIB     := $(LIBDIR)/libzdtmtst.a
LDLIBS  += $(LIB)
CPPFLAGS += -I$(LIBDIR)/arch/$(ARCH)/include
CFLAGS	?= -O2 -g -lpthread -lrt -I$(LIBDIR) -D_GNU_SOURCE

SRC	= $(wildcard *.c)
TESTS	= $(SRC:.c=)

all: $(TESTS) .gitignore

.gitignore:
	@echo .gitignore > .gitignore
	@echo $(TESTS) | sed -e 's/ /\n/g' >> .gitignore

clean:
	rm -f $(TESTS) .gitignore

sockets00-seqpacket:		CFLAGS += -D ZDTM_UNIX_SEQPACKET
socket_listen6:			CFLAGS += -D ZDTM_IPV6
socket_listen4v6:		CFLAGS += -D ZDTM_IPV4V6
sock_filter01:			CFLAGS += -DSOCK_FILTER01
unlink_fstat04:			CFLAGS += -DUNLINK_FSTAT04
unlink_fstat01+:		CFLAGS += -DUNLINK_OVER
socket-tcp01-6:			CFLAGS += -D ZDTM_IPV6
socket-tcp01-4v6:		CFLAGS += -D ZDTM_IPV4V6
socket-tcp6:			CFLAGS += -D ZDTM_IPV6
socket-tcp4v6:			CFLAGS += -D ZDTM_IPV4V6
socket-tcp6-unconn:		CFLAGS += -D ZDTM_IPV6
socket-tcp6-closed:		CFLAGS += -D ZDTM_IPV6
socket-tcp4v6-closed:		CFLAGS += -D ZDTM_IPV4V6
socket-tcp6-reuseport:		CFLAGS += -D ZDTM_IPV6
socket-tcp6-listen:		CFLAGS += -D ZDTM_IPV6
socket-tcp4v6-listen:		CFLAGS += -D ZDTM_IPV4V6
fpu03:				CFLAGS += -pthread -D ZDTM_FPU00_RUN_IN_THREAD
fpu03:				LDFLAGS += -pthread
stopped01:			CFLAGS += -DZDTM_STOPPED_KILL
stopped02:			CFLAGS += -DZDTM_STOPPED_TKILL
stopped12:			CFLAGS += -DZDTM_STOPPED_KILL -DZDTM_STOPPED_TKILL
remap_dead_pid_root:		CFLAGS += -DREMAP_PID_ROOT
symlink01:			CFLAGS += -DZDTM_UNLINK_SYMLINK
