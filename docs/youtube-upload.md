# YouTube upload: video 1

File: `video/relay-1-final.mp4` (2:53, 1920x1080), narrated in the author's own cloned voice.

## Title

Relay: car-to-car messaging for QNX 8.0 | QNX Global Hackathon

## Description

Relay is a car-to-car messaging platform for QNX-enabled cars: a service on every car (relayd)
and a small library for apps (librelay). Any car maker's app can send and receive; Relay signs
each message, passes it on from car to car, and tells the receiver where the sender is
(ahead or behind, how far, how many cars in between) without GPS.

What you see:
0:00 One safety message through 12 QNX-enabled cars (a recorded run, hops slowed down to be seen)
0:12 What Relay is
0:31 Inside one car: relayd, a QNX resource manager at /dev/relay
0:43 A car maker's app in four calls
0:54 Three urgencies on one radio
1:04 Passing messages on, and placing the sender without GPS
1:24 Why QNX: priority inheritance, measured in a kernel trace
1:39 The platform measured on 12 QNX 8.0 virtual machines
2:01 Position accuracy, and its weak spot
2:14 Breaking it: relayd killed and back in under 5 ms
2:23 Real footage: 8 QNX 8.0 virtual machines; what a car maker would swap in, and the limits

Built with QNX SDP 8.0 (qcc), QNX 8.0 on QEMU virtual machines (one per car), resource
managers, message passing with priority inheritance, QNX abilities and tracelogger.
The road, the sensors and the radio are simulated; the cars' software runs on QNX 8.0.
Measurements: docs/platform-bench.md and docs/results.md in the repository.

Entry for the QNX Global Hackathon, category Automotive and Mobility.
Code (open source): https://github.com/GelidGeorge/qnx-relay

## Settings

- Audience: No, it's not made for kids
- Visibility: Public (the rules do not accept private or unlisted videos)
- No music, no third-party logos

The chapter times above are from the placeholder-voice render; set them from the final render.
