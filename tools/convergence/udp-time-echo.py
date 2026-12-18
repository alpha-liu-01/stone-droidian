#!/usr/bin/python3 -I
"""Answer each UDP datagram with this machine's CLOCK_REALTIME in
nanoseconds, so latency-measure.py on the receiver can estimate the clock
offset from the round trips (docs/desktop-convergence.md).

    udp-time-echo.py [PORT]      (default 5601)
"""
import socket
import struct
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 else 5601
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", port))
while True:
    data, addr = s.recvfrom(64)
    s.sendto(data[:8] + struct.pack("<q", time.clock_gettime_ns(time.CLOCK_REALTIME)), addr)
