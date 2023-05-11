CC	:= gcc
CFLAGS	?= -O2 -g -Wall -Werror -DCR_NOGLIBC

COMPEL	:= ../../../../compel/compel-host

all: parasite.h

clean:
	rm parasite.h -rf
	rm parasite.po -rf
	rm parasite.o -rf

parasite.h: parasite.po
	$(COMPEL) hgen -o $@ -f $<

parasite.po: parasite.o
	ld $(shell $(COMPEL) ldflags) -o $@ $^ $(shell $(COMPEL) plugins fds)

parasite.o: parasite.c
	$(CC) $(CFLAGS) -c $(shell $(COMPEL) cflags) -o $@ $^
