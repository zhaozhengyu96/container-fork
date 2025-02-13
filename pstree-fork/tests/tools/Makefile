CC	:= gcc
LIBDIR	:= ../lib
LIB	:= $(LIBDIR)/libzdtmtst.a
LDLIBS	+= $(LIB)
CFLAGS	?= -O2 -g -lpthread -lrt -I$(LIBDIR) -D_GNU_SOURCE

SRC	= $(wildcard *.c)
TOOLS	= $(SRC:.c=)

all: $(TOOLS)

clean:
	rm -f $(TOOLS)
