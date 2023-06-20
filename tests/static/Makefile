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
