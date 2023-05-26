CC	:= gcc
LIBDIR  := ../lib
LIB     := $(LIBDIR)/libzdtmtst.a
LDLIBS  += $(LIB)
CPPFLAGS += -I$(LIBDIR)
CFLAGS	?= -O2 -g -lpthread -I$(LIBDIR)

TESTS 	:= 			\
	victim			\
	eventfd00		\


all: $(TESTS)

clean:
	rm -f $(TESTS)
