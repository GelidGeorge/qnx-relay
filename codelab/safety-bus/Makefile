# The codelab's safety service, for QNX 8.0 (aarch64le; for x86_64 use -Vgcc_ntox86_64).
#   make            (in a shell where qnxsdp-env.sh was sourced)
CC     = qcc -Vgcc_ntoaarch64le
CFLAGS = -O2 -Wall -std=gnu11
PROGS  = busd bus_send noisy guard

all: $(PROGS)
%: %.c bus.h
	$(CC) $(CFLAGS) -o $@ $<
clean:
	rm -f $(PROGS)
.PHONY: all clean
