# Relay as a messaging platform: measured

12 QNX 8.0 virtual machines (`sim/scenarios/bench_line.json`): one lane, 30 m apart, radio range 70 m, so a message to the last car is passed on 5 times. Car 1 pings every 200 ms; the 11 other cars answer. Messages signed (`relayd -k`). Run: `./fleet/bench.sh`, report: `tools/bench_report.py`.

**Round trip** is app to app and back, measured on car 1's clock. It includes the simulated radio (2-3 ms a frame) and the virtual network between this laptop and each QEMU machine, so it is an upper bound. **Relay on QNX, one way** is only the time inside the cars: the send call, every car that passed it on, and the receiving car's radio to its app.

| Case | Delivered | Round trip, 1 hop / 3 hops / 6 hops (median) | Relay on QNX, one way (median / 99%) |
|---|---|---|---|
| NORMAL, clear radio | 100.0% (1320 of 1320) | 20.3 ms / 75.5 ms / 152.6 ms | 0.090 / 0.195 ms |
| SAFETY, clear radio | 100.0% (1320 of 1320) | 7.6 ms / 30.1 ms / 58.7 ms | 0.136 / 0.310 ms |
| NORMAL, 10% of frames lost | 94.1% (1242 of 1320) | 18.5 ms / 69.8 ms / 150.5 ms | 0.128 / 0.233 ms |
| NORMAL, 30% lost | 62.3% (822 of 1320) | 19.7 ms / 66.5 ms / 134.5 ms | 0.098 / 0.219 ms |
| NORMAL, 50% lost | 20.3% (268 of 1320) | 18.7 ms / 48.1 ms / 85.1 ms | 0.114 / 0.316 ms |
| SAFETY, 30% lost | 68.0% (898 of 1320) | 7.7 ms / 25.5 ms / 50.9 ms | 0.117 / 0.281 ms |
| NORMAL, every car busy, app below the busy app (priority 10 < 20) | 100.0% (1320 of 1320) | 98.7 ms / 1000.9 ms / 1003.7 ms | 194.690 / 395.364 ms |
| SAFETY, every car busy, app below the busy app (10 < 20) | 100.0% (1320 of 1320) | 10.3 ms / 57.7 ms / 501.2 ms | 0.116 / 397.478 ms |
| NORMAL, every car busy, app above the busy app (30 > 20) | 100.0% (1320 of 1320) | 39.3 ms / 132.0 ms / 273.2 ms | 0.094 / 1.988 ms |
| SAFETY, every car busy, app above the busy app (30 > 20) | 100.0% (1320 of 1320) | 8.2 ms / 31.8 ms / 66.1 ms | 0.163 / 3.803 ms |

**Where the sender is, without GPS.** Each answering car's Relay says where car 1 is: ahead or behind, how far, and how many cars are in between, from lidar gaps matched through beacons. A message is delivered at once; its position comes as soon as the chain of matches reaches the sender (a repeat delivery if it was not known yet). Warm-up is from the cars switching on (together, at the start of the run) to a car's first answer that places car 1; car 1 starts pinging 3 s in, so 3 s is the earliest possible. The last car needs every link of the chain. The truth is the simulator's positions.

| Case | Warm-up, median car / last car (car 12) | Placed after warm-up | Cars in between right | Distance error (median / 99%) |
|---|---|---|---|---|
| NORMAL, clear radio | 2.8 s / 2.8 s | 99% | 99% | 0.3 / 0.9 m |
| SAFETY, clear radio | 7.4 s / 9.6 s | 97% | 100% | 0.3 / 0.8 m |
| NORMAL, 10% of frames lost | 5.6 s / 21.4 s | 63% | 100% | 0.2 / 0.7 m |
| NORMAL, 30% lost | 2.8 s / 2.8 s | 87% | 96% | 0.2 / 30.3 m |
| NORMAL, 50% lost | 5.6 s / never (6 cars never) | 48% | 94% | 0.1 / 59.8 m |
| SAFETY, 30% lost | 7.4 s / 11.0 s | 53% | 99% | 0.2 / 30.2 m |
| NORMAL, every car busy, app below the busy app (priority 10 < 20) | 3.1 s / 3.2 s | 90% | 99% | 0.3 / 0.9 m |
| SAFETY, every car busy, app below the busy app (10 < 20) | 3.2 s / 3.2 s | 99% | 99% | 0.3 / 0.9 m |
| NORMAL, every car busy, app above the busy app (30 > 20) | 3.1 s / 3.1 s | 98% | 100% | 0.3 / 0.8 m |
| SAFETY, every car busy, app above the busy app (30 > 20) | 6.2 s / 6.6 s | 98% | 99% | 0.3 / 0.8 m |

Open question: on the same clear radio, the SAFETY runs placed car 1 later at the start (car 2, directly behind it, after 0.8 s; car 12 after 6.8 s) than the NORMAL runs (every car from the first ping), although every car beacons from 0.1 s in both. Once placed, both stay placed (97-99%). Not explained yet.

Round trip by hops (median / 99% / answers):

- NORMAL, clear radio: 1 hop 20.3 / 21.7 ms (240); 2 hops 44.5 / 57.5 ms (240); 3 hops 75.5 / 83.0 ms (240); 4 hops 99.5 / 122.3 ms (240); 5 hops 130.7 / 146.4 ms (240); 6 hops 152.6 / 166.1 ms (120)
- SAFETY, clear radio: 1 hop 7.6 / 8.8 ms (240); 2 hops 16.0 / 19.4 ms (240); 3 hops 30.1 / 35.0 ms (240); 4 hops 47.4 / 51.1 ms (240); 5 hops 53.7 / 56.9 ms (240); 6 hops 58.7 / 61.9 ms (120)
- NORMAL, 10% of frames lost: 1 hop 18.5 / 38.2 ms (208); 2 hops 41.9 / 65.8 ms (220); 3 hops 69.8 / 103.3 ms (212); 4 hops 97.4 / 133.6 ms (216); 5 hops 125.1 / 155.3 ms (216); 6 hops 150.5 / 174.2 ms (153); 7 hops 152.1 / 174.8 ms (17)
- NORMAL, 30% lost: 1 hop 19.7 / 58.7 ms (133); 2 hops 43.0 / 66.4 ms (155); 3 hops 66.5 / 103.9 ms (143); 4 hops 86.8 / 141.0 ms (134); 5 hops 112.0 / 151.2 ms (120); 6 hops 134.5 / 163.8 ms (86); 7 hops 138.8 / 166.2 ms (39); 8 hops 142.4 / 163.0 ms (9); 9 hops 145.3 / 155.1 ms (3)
- NORMAL, 50% lost: 1 hop 18.7 / 40.1 ms (85); 2 hops 37.0 / 77.7 ms (68); 3 hops 48.1 / 89.1 ms (41); 4 hops 66.3 / 120.4 ms (25); 5 hops 85.1 / 135.1 ms (21); 6 hops 85.1 / 122.6 ms (16); 7 hops 108.5 / 151.6 ms (10); 8 hops 150.6 / 150.6 ms (1); 9 hops 84.6 / 84.6 ms (1)
- SAFETY, 30% lost: 1 hop 7.7 / 18.6 ms (171); 2 hops 15.5 / 29.3 ms (159); 3 hops 25.5 / 39.4 ms (148); 4 hops 37.6 / 49.1 ms (139); 5 hops 45.4 / 54.9 ms (117); 6 hops 50.9 / 61.1 ms (120); 7 hops 53.1 / 63.0 ms (39); 8 hops 57.7 / 59.8 ms (5)
- NORMAL, every car busy, app below the busy app (priority 10 < 20): 1 hop 98.7 / 505.9 ms (240); 2 hops 501.6 / 1003.4 ms (239); 3 hops 1000.9 / 1006.1 ms (232); 4 hops 1002.4 / 1007.3 ms (237); 5 hops 1002.9 / 1427.2 ms (226); 6 hops 1003.7 / 1506.1 ms (138); 7 hops 1003.9 / 1503.0 ms (8)
- SAFETY, every car busy, app below the busy app (10 < 20): 1 hop 10.3 / 419.0 ms (240); 2 hops 25.6 / 427.5 ms (240); 3 hops 57.7 / 450.3 ms (240); 4 hops 437.2 / 501.5 ms (240); 5 hops 501.1 / 514.9 ms (240); 6 hops 501.2 / 531.9 ms (120)
- NORMAL, every car busy, app above the busy app (30 > 20): 1 hop 39.3 / 131.4 ms (240); 2 hops 81.5 / 149.0 ms (225); 3 hops 132.0 / 199.4 ms (235); 4 hops 174.7 / 242.3 ms (217); 5 hops 215.6 / 321.8 ms (220); 6 hops 273.2 / 349.7 ms (165); 7 hops 304.0 / 391.0 ms (18)
- SAFETY, every car busy, app above the busy app (30 > 20): 1 hop 8.2 / 36.3 ms (240); 2 hops 17.8 / 47.1 ms (228); 3 hops 31.8 / 75.1 ms (228); 4 hops 47.8 / 103.6 ms (234); 5 hops 58.5 / 104.5 ms (231); 6 hops 66.1 / 104.8 ms (155); 7 hops 63.4 / 80.9 ms (4)
