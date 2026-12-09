CC = qcc -Vgcc_ntoaarch64le
build/ping_car: ping_car.c
	mkdir -p build && $(CC) -O2 -Wall -o $@ $< -lsocket
