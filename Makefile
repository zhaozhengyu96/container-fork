CC	:= gcc
CFLAGS	?= -O2 -g -I ../../include/uapi

COMPEL		:= ../../../compel/compel-host

all: compel pstree-fork

clean:
	rm -rf *.o
	rm -rf pstree-fork
	$(Q) $(MAKE) -C pie clean
	$(Q) $(MAKE) -C criu clean

compel:
	$(Q) $(MAKE) -C criu

pstree-fork: main.o spy.o pstree.o
	$(CC) $(CFLAFGS) -o $@ $^ $(shell $(COMPEL) --static libs)

spy.o: spy.c parasite.h
	$(CC) $(CFLAGS) -c $(shell $(COMPEL) includes) -o $@ $<

parasite.h:
	$(Q) $(MAKE) -C pie
