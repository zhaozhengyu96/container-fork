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

TESTS 	:= 				\
	victim				\
	eventfd00			\
	eventfd01			\
	eventfd02			\
	eventfs00			\
	epoll00				\
	epoll01				\
	pipe00				\
	pipe01				\
	pipe02				\
	pipe03				\
	fifo				\
	fifo_ro				\
	fifo-ghost 			\
	sockets00			\
	sockets_spair			\
	sk-freebind			\
	sock_filter00			\
	sock_filter01			\
	socket_udp			\
	socket_udp-corked		\
	socket6_udp			\
	sk-unix01			\
	sockets01			\
	sockets03			\
	sk-unix-rel			\
	sk-unix-unconn			\
	sock_opts00			\
	sock_opts01			\
	unbound_sock			\
	socket-linger			\
	socket-tcp-keepalive		\
	socket-tcp-listen		\
	socket-tcp-unconn		\
	socket-tcp-closed		\
	socket-tcp			\
	socket-tcp01			\
	socket_listen			\
	sockets_dgram			\
	sk-unix-dgram-ghost		\
	memfd00 			\
	memfd01 			\
	memfd02 			\
	memfd03 			\
	tempfs				\
	write_read00			\
	write_read01			\
	write_read02			\
	write_read10			\
	maps_file_prot			\
	maps00				\
	maps01				\
	maps02				\
	maps03				\
	maps04				\
	maps05				\
	maps06				\
	cow00				\
	cow01				\
	shmemfd				\
	shmemfd-priv			\
	unlink_mmap00			\
	unlink_mmap01			\
	unlink_mmap02			\
	shm_open			\
	mmap_file_shared		\
	chroot				\
	chroot-file			\
	cwd00				\
	cwd01				\
	cwd02				\
	env00				\
	fpu00				\
	fpu03				\
	futex				\
	mem-touch			\
	child_subreaper			\
	child_subreaper_existing_child	\


all: $(TESTS) .gitignore

.gitignore:
	@echo .gitignore > .gitignore
	@echo $(TESTS) | sed -e 's/ /\n/g' >> .gitignore

clean:
	rm -f $(TESTS) .gitignore
