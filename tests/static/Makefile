CC	:= gcc
CFLAGS	?= -O2 -g -lpthread

TESTS 	:= 			\
	victim

all: $(TESTS)

clean:
	rm -f $(TESTS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $^
