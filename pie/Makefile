CC	:= gcc
CFLAGS	?= -O2 -g -Wall -Werror -DCR_NOGLIBC -D_GNU_SOURCE -I../include

COMPEL	:= ../criu/compel/compel-host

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
