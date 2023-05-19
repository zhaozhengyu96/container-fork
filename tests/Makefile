CC	:= gcc
CFLAGS	?= -O2 -g
all: tcp_client udp_client victim

clean:
	rm -f tcp_client
	rm -f udp_client
	rm -f victim

tcp_client: tcp_client.c
	$(CC) $(CFLAGS) -o $@ $^

udp_client: udp_client.c
	$(CC) $(CFLAGS) -o $@ $^

victim: victim.c
	$(CC) $(CFLAGS) -lpthread -o $@ $^
