#!/usr/bin/env python3
"""The shared air between the cars' network radios, for the virtual test bench.

Every car's second network card (QEMU "-netdev dgram") sends its Ethernet frames here;
this process copies each frame, unchanged, to every other car, like one shared radio
channel. It adds no range, loss or delay model and never looks inside a frame: what the
cars send and receive is decided by QNX's own network stack on each car.

On real hardware this file is not used: the cars' radios share the real air.

  radio_air.py [PORT] [FIRST_CAR_PORT] [CARS]    default 17700 17701 12
  car I sends from 127.0.0.1:(FIRST_CAR_PORT + I - 1) to 127.0.0.1:PORT
"""
import socket
import sys

port = int(sys.argv[1]) if len(sys.argv) > 1 else 17700
first = int(sys.argv[2]) if len(sys.argv) > 2 else 17701
cars = int(sys.argv[3]) if len(sys.argv) > 3 else 12
peers = [("127.0.0.1", first + i) for i in range(cars)]

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", port))
frames = 0
while True:
    data, src = s.recvfrom(65536)
    for p in peers:
        if p != src:
            try:
                s.sendto(data, p)
            except OSError:
                pass          # that car is not running
    frames += 1
