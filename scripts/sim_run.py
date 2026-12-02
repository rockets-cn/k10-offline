#!/usr/bin/env python3
"""Build the 16 MiB virtual flash from build/ + SDK assets and run it on esp32sim.

Never touches a physical board. The K10 board model in the simulator wires the
ILI9341 panel (SCLK12/MOSI21/CS14/DC13) and the XL9535 expander, so the screen,
the buttons and the audio all behave like the device.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# 仿真器与 ROM 用环境变量指定：K10_SIM / K10_ROM
SIM_BIN = Path(os.environ.get("K10_SIM", "esp32sim"))
ROM = Path(os.environ.get(
    "K10_ROM",
    Path.home() / ".espressif/tools/esp-rom-elfs/20241011/esp32s3_rev0_rom.elf",
))

SDK_NAME = "lingasr-assistant-1.4.0-demo4-deps"


def default_sdk():
    """与 build.sh 一致：K10_SDK → 仓库内 deps/ → 仓库同级目录"""
    env = os.environ.get("K10_SDK")
    if env:
        return Path(env)
    inside = ROOT / "deps" / SDK_NAME
    if (inside / "manifest.json").exists():
        return inside
    return ROOT.parent / SDK_NAME


ap = argparse.ArgumentParser()
ap.add_argument("--build", type=Path, default=ROOT / "build")
ap.add_argument("--sdk", type=Path, default=default_sdk())
ap.add_argument("--out", type=Path, default=ROOT / "sim")
ap.add_argument("--tag", default="run")
ap.add_argument("--script", default=None, help="action script file (host actions at emulated times)")
ap.add_argument("--serial", default=None, help="text into the USB-Serial/JTAG console at start")
ap.add_argument("--exit-on", default="READY")
ap.add_argument("--max-seconds", default="120")
ap.add_argument("--timeout", default="600s")
ap.add_argument("--mic-wav", default=None, help="16-bit PCM WAV injected once into I2S RX")
ap.add_argument("--no-jit", action="store_true")
args = ap.parse_args()

args.out.mkdir(parents=True, exist_ok=True)
image = bytearray(b"\xff" * (16 * 1024 * 1024))
entries = [
    (0, args.build / "bootloader/bootloader.bin"),
    (0x8000, args.build / "partition_table/partition-table.bin"),
    (0x20000, args.build / "k10_parameter_voice.bin"),
]
manifest = json.loads((args.sdk / "manifest.json").read_text())
for offset, rel in [(0x2a0000, "assets/asr/model.bin"), (0x9b1000, "assets/asr/frontend.bin"),
                    (0x9c7000, "assets/asr/tokens.bin"), (0x9c9000, "assets/asr/decoder.bin"),
                    (0xce2000, "assets/tts/lingtts.bin"), (0xea2000, "assets/tts/lingtts_fe.bin")]:
    path = args.sdk / rel
    if hashlib.sha256(path.read_bytes()).hexdigest() != manifest["files"][rel]:
        sys.exit("SDK asset hash mismatch: " + rel)
    entries.append((offset, path))
for offset, path in entries:
    data = path.read_bytes()
    if not data:
        sys.exit("empty image part: " + str(path))
    image[offset:offset + len(data)] = data
flash = args.out / "virtual-flash.bin"
flash.write_bytes(image)

png = args.out / (args.tag + ".png")
wav = args.out / (args.tag + ".wav")
log_path = args.out / (args.tag + ".log")
cmd = [str(SIM_BIN), "--chip", "s3", "--board", "unihiker-k10", "--boot", "rom",
       "--rom", str(ROM), "--flash-image", str(flash),
       "--elf", str(args.build / "k10_parameter_voice.elf"),
       "--flash-mb", "16", "--psram-mb", "8",
       "--max-seconds", args.max_seconds, "--timeout", args.timeout,
       "--console", "usb", "--no-dump",
       "--tft-png", str(png), "--wav", str(wav),
       "--exit-on", args.exit_on]
if args.script:
    cmd += ["--script", args.script]
if args.serial:
    cmd += ["--serial", args.serial]
if args.mic_wav:
    cmd += ["--mic-wav", args.mic_wav]
if args.no_jit:
    cmd.append("--no-jit")

run = subprocess.run(cmd, capture_output=True, text=True, timeout=float(args.timeout.rstrip("s")) + 60)
log = run.stdout + run.stderr
log_path.write_text(log)
print(log[-12000:])
print("--- exit=%d  png=%s(%s)  wav=%s(%s)" % (
    run.returncode, png.name, png.stat().st_size if png.exists() else "none",
    wav.name, wav.stat().st_size if wav.exists() else "none"))
