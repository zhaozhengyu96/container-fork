CC	:= gcc
LIBDIR  := ../lib
LIB     := $(LIBDIR)/libzdtmtst.a
LDLIBS  += $(LIB)
CPPFLAGS += -I$(LIBDIR)
CFLAGS	?= -O2 -g -lpthread -I$(LIBDIR)

TESTS 	:= 			\
	victim			\
	eventfd00		\
	eventfd01		\
	eventfd02		\
	eventfs00		\
	epoll00			\
	epoll01			\
	pipe00			\
	pipe01			\
	pipe02			\
	fifo			\
	fifo_ro			\
	fifo-ghost 		\


all: $(TESTS)

clean:
	rm -f $(TESTS)
