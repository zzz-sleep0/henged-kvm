CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11
all: proto
proto: proto.c tramp.S
	$(CC) $(CFLAGS) proto.c tramp.S -o $@
check: proto
	./proto
clean:
	rm -f proto
.PHONY: all check clean
