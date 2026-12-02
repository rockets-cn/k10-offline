#!/usr/bin/env python3
"""Run the actual LingASR + LingTTS PCM probe on the K10 emulator; never writes a physical board."""
import array
import wave
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--build", type=Path, default=ROOT / "build")
parser.add_argument("--sdk", type=Path, default=ROOT.parent / "lingasr-assistant-1.4.0-demo4-deps")
parser.add_argument("--sim", type=Path, required=True, help="Simulator with MV.QR and signed VSR32 support")
parser.add_argument("--rom", type=Path, default=Path.home() / ".platformio/packages/tool-esp-rom-elfs/esp32s3_rev0_rom.elf")
parser.add_argument("--out", type=Path, default=ROOT / "sim")
args = parser.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
manifest = json.loads((args.sdk / "manifest.json").read_text())
image = bytearray(b"\xff" * (16 * 1024 * 1024))
entries = [
    (0, args.build / "bootloader/bootloader.bin"),
    (0x8000, args.build / "partition_table/partition-table.bin"),
    (0x20000, args.build / "k10_parameter_voice.bin"),
]
for offset, rel in [(0x2a0000, "assets/asr/model.bin"), (0x9b1000, "assets/asr/frontend.bin"),
                    (0x9c7000, "assets/asr/tokens.bin"), (0x9c9000, "assets/asr/decoder.bin"),
                    (0xce2000, "assets/tts/lingtts.bin"), (0xea2000, "assets/tts/lingtts_fe.bin")]:
    path = args.sdk / rel
    if hashlib.sha256(path.read_bytes()).hexdigest() != manifest["files"][rel]:
        raise RuntimeError("SDK asset hash mismatch: " + rel)
    entries.append((offset, path))
for offset, path in entries:
    data = path.read_bytes()
    if offset + len(data) > len(image):
        raise RuntimeError("Flash image exceeds 16 MiB")
    image[offset:offset + len(data)] = data
flash = args.out / "virtual-flash.bin"
flash.write_bytes(image)
results = []
for mode in ["nojit", "jit"]:
    command = [str(args.sim), "--chip", "s3", "--board", "unihiker-k10", "--boot", "rom",
               "--rom", str(args.rom), "--flash-image", str(flash),
               "--elf", str(args.build / "k10_parameter_voice.elf"), "--flash-mb", "16", "--psram-mb", "8",
               "--max-seconds", "90", "--timeout", "160s", "--console", "uart0", "--no-dump",
               "--exit-on", "PROBE FINISHED", "--wav", str(args.out / (mode + ".wav"))]
    if mode == "nojit":
        command.append("--no-jit")
    run = subprocess.run(command, capture_output=True, text=True, timeout=165)
    log = run.stdout + run.stderr
    (args.out / (mode + ".log")).write_text(log)
    text = re.search(r"PROBE TEXT=([^\r\n]*)", log)
    actual = text.group(1) if text else ""
    roundtrip = re.search(r"ROUNDTRIP TRANSCRIBE=0 TEXT=([^\r\n]*)", log)
    tts = re.search(r"TTS SPEAK=0 SAMPLES=(\d+) CALLBACKS=(\d+) NONZERO=(\d+) PEAK=(\d+) IO_FAILED=0", log)
    wav_path = args.out / (mode + ".wav")
    wav_info = {}
    if wav_path.exists():
        with wave.open(str(wav_path)) as wav:
            samples = array.array("h", wav.readframes(wav.getnframes()))
            wav_info = {"rate": wav.getframerate(), "channels": wav.getnchannels(),
                        "width": wav.getsampwidth(), "frames": wav.getnframes(),
                        "peak": max((abs(x) for x in samples), default=0),
                        "nonzero": sum(x != 0 for x in samples)}
    checks = {"process_ok": run.returncode == 0, "create_ok": "PROBE CREATE=0 " in log,
              "invalid_input_rejected": "PROBE INVALID_ZERO_SAMPLES=-1" in log,
              "transcribe_ok": "PROBE TRANSCRIBE=0 " in log,
              "expected_words": re.sub(r"[^\u4e00-\u9fff]", "", actual) == "你有多大的内存",
              "no_panic": "Guru Meditation" not in log, "done": "PROBE DONE" in log,
              "faq_offline_ram": "FAQ TOPIC=ram MATCHED=1 ONLINE_CANDIDATE=0" in log,
              "natural_answer": "FAQ SPEECH=我的扩展内存有八兆。" in log,
              "tts_created": "TTS CREATE=0 " in log,
              "invalid_speed_rejected": "TTS INVALID_SPEED=-3" in log,
              "synthesized_pcm": bool(tts and int(tts.group(1)) > 1000 and int(tts.group(3)) > 1000),
              "cancellation_ok": "TTS CANCEL=1 CALLBACKS=1" in log,
              "roundtrip_words": bool(roundtrip and re.sub(r"[^\u4e00-\u9fffa-z]", "", roundtrip.group(1).lower().replace("8", "八")) == "我的扩展内存有八兆"),
              "wav_audio": bool(wav_info and wav_info["width"] == 2 and wav_info["rate"] == 16000 and wav_info["nonzero"] > 1000 and wav_info["peak"] > 64)}
    reference = re.search(r"REFERENCE TRANSCRIBE=0 TEXT=([^\r\n]*)", log)
    results.append({"reference_asr_text": reference.group(1) if reference else "", "mode": mode, "text": actual, "roundtrip_text": roundtrip.group(1) if roundtrip else "", "tts_samples": int(tts.group(1)) if tts else 0, "wav": wav_info, "checks": checks})
    (args.out / "results.json").write_text(json.dumps(results, ensure_ascii=False, indent=2))

print(json.dumps(results, ensure_ascii=False, indent=2))
if not all(all(row["checks"].values()) for row in results):
    raise SystemExit("Strict verification failed; see retained per-check results and raw transcripts")
