# The Relay codelab's app, for QNX 8.0 (aarch64le; for x86_64 use -Vgcc_ntox86_64).
#   make            (in a shell where qnxsdp-env.sh was sourced; builds car/ first for librelay.a)
CC     = qcc -Vgcc_ntoaarch64le
CFLAGS = -O2 -Wall -std=gnu11 -I../../car/include
LIB    = ../../car/build/aarch64le/librelay.a

all: ask
ask: ask.c $(LIB)
	$(CC) $(CFLAGS) -o $@ ask.c $(LIB)
$(LIB):
	$(MAKE) -C ../../car
clean:
	rm -f ask
.PHONY: all clean
