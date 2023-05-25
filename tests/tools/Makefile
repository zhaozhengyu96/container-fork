CC	:= gcc
CFLAGS	?= -O2 -g

TOOLS 	:= 			\
	tcp_client		\
	udp_client

all: $(TOOLS)

clean:
	rm -f $(TOOLS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $^
