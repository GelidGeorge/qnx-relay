/* safety-bus: a tiny message service for the codelab
 * (docs/codelab-safety-service-on-qnx.md). Relay (car/src/relayd.c) is the full version.
 *
 *   /dev/bus  write: one text message. A message starting with '!' is URGENT, and only a
 *                    program holding the QNX ability "bus/urgent" may send one.
 *             read:  the latest message, as a line of text.
 */
#ifndef BUS_H
#define BUS_H

#define BUS_PATH       "/dev/bus"
#define BUS_ABILITY    "bus/urgent"
#define BUS_MSG_MAX    128

#endif
