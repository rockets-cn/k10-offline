#!/usr/bin/env python3
"""带定时命令注入的串口捕获。
用法：serial_cmd.py <总秒数> <日志文件> <延迟:命令> ...
例：serial_cmd.py 90 out.log 12:r 20:p 30:l 45:t
"""
import sys
import time

import serial

port = "/dev/cu.usbmodem11201"
total = float(sys.argv[1])
out = sys.argv[2]
sched = []
for item in sys.argv[3:]:
    d, _, c = item.partition(":")
    sched.append((float(d), c))
sched.sort()

ser = serial.Serial(port, 115200, timeout=0.2)
ser.setDTR(False)
ser.setRTS(True)
time.sleep(0.15)
ser.setRTS(False)
time.sleep(0.05)
ser.reset_input_buffer()

buf = bytearray()
t0 = time.time()
idx = 0
while time.time() - t0 < total:
    elapsed = time.time() - t0
    while idx < len(sched) and elapsed >= sched[idx][0]:
        cmd = sched[idx][1]
        ser.write(cmd.encode())
        print("\n>>> [%.1fs] send %r" % (elapsed, cmd), flush=True)
        idx += 1
    chunk = ser.read(4096)
    if chunk:
        buf += chunk
        sys.stdout.write(chunk.decode("utf-8", "replace"))
        sys.stdout.flush()
ser.close()

with open(out, "wb") as f:
    f.write(buf)
print("\n---- captured %d bytes in %.1fs ----" % (len(buf), total))
