# Car software for QNX 8.0 aarch64le. Build inside the qnx-build container:
#   ./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && make -C ~/qnxprojects/relay/car'
CC      = qcc -Vgcc_ntoaarch64le
CFLAGS  = -O2 -g -Wall -Wextra -Wno-unused-parameter -std=gnu11 -Iinclude
OUT     = build/aarch64le
PROGS   = carlink radio_net relayd relay_guard advisor driver maker_a convoy relay_selftest relay_spoof relay_chaos relay_conformance relay_bench
HDRS    = $(wildcard include/*.h)

all: $(addprefix $(OUT)/,$(PROGS)) $(OUT)/librelay.a

# librelay: the client library apps link against
$(OUT)/librelay.o: src/librelay.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -c -o $@ $<
# private groups (relay_group.h): apps that use them also link -lcrypto
$(OUT)/relay_group.o: src/relay_group.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -c -o $@ $<
$(OUT)/librelay.a: $(OUT)/librelay.o $(OUT)/relay_group.o
	rm -f $@ && $(AR) rcs $@ $^
AR      = ntoaarch64-ar

$(OUT)/carlink: src/carlink.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lsocket

# /dev/radio on a real network interface (replaces carlink's simulated radio; carlink -R)
$(OUT)/radio_net: src/radio_net.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lsocket

$(OUT)/relayd: src/relayd.c src/relay_cert.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ src/relayd.c src/relay_cert.c -lm -lcrypto

$(OUT)/driver: src/driver.c src/chainbreak.c src/manoeuvre.c src/decide.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ src/driver.c src/chainbreak.c src/manoeuvre.c src/decide.c $(OUT)/librelay.a -lm

# the risk advisor: a small neural network in its own process (decide.h)
$(OUT)/advisor: src/advisor.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lm

$(OUT)/relay_selftest: src/relay_selftest.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a

$(OUT)/relay_spoof: src/relay_spoof.c src/relay_cert.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ src/relay_spoof.c src/relay_cert.c $(OUT)/librelay.a -lm -lcrypto

$(OUT)/relay_conformance: src/relay_conformance.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a -lcrypto

$(OUT)/relay_chaos: src/relay_chaos.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a -lm

$(OUT)/relay_bench: src/relay_bench.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a -lm

# convoy: a private group of cars (radar, private orders)
$(OUT)/convoy: src/convoy.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a -lcrypto

$(OUT)/maker_a: src/maker_a.c $(HDRS) $(OUT)/librelay.a | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(OUT)/librelay.a -lm

$(OUT)/%: src/%.c $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< -lm

$(OUT):
	mkdir -p $@

clean:
	rm -rf build

.PHONY: all clean
