# here is a workaround for a bug in libnl-3:
# 6a8d90f5fec4 "attr: Allow attribute type 0"
WRAPFLAGS	+= -Wl,--wrap=nla_parse,--wrap=nlmsg_parse

CC		:= gcc
PKG_CONFIG 	:= pkg-config
CFLAGS		+= -O2 -g -I ../../include/uapi -I ./include -D_GNU_SOURCE $(PERF)
CFLAGS  	+=$(shell $(PKG_CONFIG) --cflags libnl-3.0)
LDFLAGS 	+=$(shell $(PKG_CONFIG) --libs libnl-3.0)
LDFLAGS 	+= ../../../soccr/libsoccr.a -lnet -lpthread
COMPEL		:= ../../../compel/compel-host

OBJS 		:=		\
		main.o		\
		spy.o 		\
		pstree.o 	\
		sockets.o 	\
		sk-unix.o 	\
		sk-tcp.o	\
		sk-inet.o 	\
		libnetlink.o	\
		fdtree.o 	\
		rbtree.o 	\
		files.o 	\
		pipes.o 	\
		fifo.o		\
		eventfd.o 	\
		eventpoll.o	\
		memfd.o 	\
		memory.o 	\
		files-reg.o	\
		timerfd.o	\
		file-lock.o	\
		kerndat.o	\
		util.o


all: compel pstree-fork test

clean:
	rm -rf *.o
	rm -rf pstree-fork
	$(Q) $(MAKE) -C pie clean
	$(Q) $(MAKE) -C criu clean
	$(Q) $(MAKE) -C tests clean

compel:
	$(Q) $(MAKE) -C criu

test:
	$(Q) $(MAKE) -C tests

pstree-fork: $(OBJS)
	$(CC) $(CFLAGS) $(WRAPFLAGS) -o $@ $^ $(LDFLAGS) $(shell $(COMPEL) --static libs)

spy.o: spy.c parasite.h
	$(CC) $(CFLAGS) -c $(shell $(COMPEL) includes) -o $@ $<

parasite.h:
	$(Q) $(MAKE) -C pie
