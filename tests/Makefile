CC	:= gcc
CFLAGS	?= -O2 -g
all: tcp_client udp_client victim fdtree_test

clean:
	rm -f tcp_client
	rm -f udp_client
	rm -f victim
	rm -f fdtree_test

tcp_client: tcp_client.c
	$(CC) $(CFLAGS) -o $@ $^

udp_client: udp_client.c
	$(CC) $(CFLAGS) -o $@ $^

victim: victim.c
	$(CC) $(CFLAGS) -lpthread -o $@ $^

fdtree_test: fdtree_test.c
	$(CC) $(CFLAGS) -I ../../../include/uapi -I ../include -o $@ $^ ../fdtree.c ../rbtree.c ../pstree.c
