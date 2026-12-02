# Car software for QNX 8.0 aarch64le. Build inside the qnx-build container:
#   ./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && make -C ~/qnxprojects/relay/car'
CC      = qcc -Vgcc_ntoaarch64le
CFLAGS  = -O2 -g -Wall -Wextra -Wno-unused-parameter -std=gnu11 -Iinclude
OUT     = build/aarch64le
PROGS   = carlink relayd driver
HDRS    = $(wildcard include/*.h)

all: $(addprefix $(OUT)/,$(PROGS))

$(OUT)/carlink: src/carlink.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lsocket

$(OUT)/%: src/%.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lm

$(OUT):
	mkdir -p $@

clean:
	rm -rf build

.PHONY: all clean
