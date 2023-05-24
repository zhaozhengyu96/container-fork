CC	:= gcc
CFLAGS	?= -O2 -g -lpthread

TOOLS 	:= 			\
	tcp_client		\
	udp_client

TESTS 	:=			\
	victim


all: $(TOOLS) $(TESTS)

clean:
	rm -f $(TOOLS)
	rm -f $(TESTS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $^
