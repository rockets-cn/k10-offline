#!/usr/bin/env python3
"""读取 K10 USB Serial/JTAG console 日志并落盘。用法：serial_log.py <seconds> <outfile>

串口默认自动探测 /dev/cu.usbmodem*（Linux 为 /dev/ttyACM*），可用 K10_PORT 指定。
"""
import glob
import os
import sys
import time

import serial


def find_port():
    env = os.environ.get("K10_PORT")
    if env:
        return env
    for pattern in ("/dev/cu.usbmodem*", "/dev/ttyACM*"):
        found = sorted(glob.glob(pattern))
        if found:
            return found[0]
    sys.exit("找不到串口：插好 USB 线，或用 K10_PORT 指定")


port = find_port()
seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 30.0
out = sys.argv[2] if len(sys.argv) > 2 else ""

ser = serial.Serial(port, 115200, timeout=0.2)
ser.setDTR(False)
ser.setRTS(True)   # 拉低 EN，复位
time.sleep(0.15)
ser.setRTS(False)
time.sleep(0.05)
ser.reset_input_buffer()

buf = bytearray()
t0 = time.time()
while time.time() - t0 < seconds:
    chunk = ser.read(4096)
    if chunk:
        buf += chunk
        sys.stdout.write(chunk.decode("utf-8", "replace"))
        sys.stdout.flush()
ser.close()

if out:
    with open(out, "wb") as f:
        f.write(buf)
print("\n---- captured %d bytes in %.1fs ----" % (len(buf), seconds))
