#!/usr/bin/env python3
"""连真机跑「兆」自检：发串口命令 t 触发内嵌音频 ASR 自检，读回 REFERENCE 行。
只读操作，不烧录、不擦片。用标准库 termios/os，不依赖 pyserial。
"""
import termios, fcntl, select, os, time, sys

PORT = "/dev/cu.usbmodem11101"
BAUD = 115200

def open_port():
    fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0; attrs[1] = 0; attrs[2] = 0; attrs[3] = 0
    attrs[4] = termios.B115200; attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcsetattr(fd, termios.TCSAFLUSH, attrs)
    return fd

def drain(fd, secs):
    buf = b""
    end = time.time() + secs
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.1)
        if r:
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
    return buf

def main():
    fd = open_port()
    # 1) 读 3s 基线，判断板子是否在跑（有无串口输出）
    base = drain(fd, 3.0).decode("utf-8", "replace")
    print("=== 基线 3s 输出（判断板子是否在跑） ===")
    print(base[-800:] if base else "(无输出)")
    if not base.strip():
        print("!! 3s 无任何串口输出，板子可能未运行或未连接。不继续。")
        os.close(fd)
        return 1
    # 2) 发 t 触发内嵌自检（USB-Serial/JTAG：t 一行）
    os.write(fd, b"t\n")
    print("\n=== 已发 't'，读回自检输出（最多 40s，见到 REFERENCE 提前停） ===")
    out = b""
    end = time.time() + 40
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            chunk = os.read(fd, 8192)
            if not chunk:
                continue
            out += chunk
            tail = out[-400:].decode("utf-8", "replace")
            sys.stdout.write("\r" + "… " + tail.replace("\n", " | ") + "   ")
            sys.stdout.flush()
            if b"REFERENCE" in out and b"TEXT=" in out:
                break
    print("\n\n=== 完整抓到的自检段 ===")
    txt = out.decode("utf-8", "replace")
    for line in txt.splitlines():
        if any(k in line for k in ("SELFTEST", "ASR STATUS", "FAQ TOPIC", "FAQ SPEECH",
                                   "REFERENCE", "TTS CREATE", "TTS SYNTH", "TTS PLAY",
                                   "GAIN", "TRIM", "REC")):
            print(line)
    os.close(fd)
    return 0

if __name__ == "__main__":
    sys.exit(main())
