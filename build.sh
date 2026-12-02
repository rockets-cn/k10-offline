#!/usr/bin/env bash
# 构建 K10 参数语音问答固件。
# 需要先激活 ESP-IDF v5.5.x，并把 LING_SDK_DIR 指到 lingasr-assistant 依赖包。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
: "${IDF_PATH:?Activate ESP-IDF before running this script}"

SDK="${LING_SDK_DIR:-$ROOT/../lingasr-assistant-1.4.0-demo4-deps}"
BUILD="${BUILD_DIR:-$ROOT/../build}"

if [ ! -f "$SDK/manifest.json" ]; then
  echo "找不到 SDK：$SDK" >&2
  echo "先运行 python3 get-assistant-deps.py --destination \"$SDK\"" >&2
  exit 1
fi

idf.py -C "$ROOT" -B "$BUILD" -DLING_SDK_DIR="$SDK" build
