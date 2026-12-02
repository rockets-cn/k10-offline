#!/usr/bin/env bash
# 构建 K10 参数语音问答固件。
# 需要先激活 ESP-IDF v5.5.x，并把 LING_SDK_DIR 指到 lingasr-assistant 依赖包。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
: "${IDF_PATH:?Activate ESP-IDF before running this script}"

SDK_NAME="lingasr-assistant-1.4.0-demo4-deps"
# 依次尝试：显式指定 → 仓库内 deps/ → 仓库同级目录
if [ -n "${LING_SDK_DIR:-}" ]; then
  SDK="$LING_SDK_DIR"
elif [ -f "$ROOT/deps/$SDK_NAME/manifest.json" ]; then
  SDK="$ROOT/deps/$SDK_NAME"
else
  SDK="$ROOT/../$SDK_NAME"
fi
BUILD="${BUILD_DIR:-$ROOT/build}"

if [ ! -f "$SDK/manifest.json" ]; then
  echo "找不到 SDK：$SDK" >&2
  echo "先运行 python3 get-assistant-deps.py --destination \"$ROOT/deps/$SDK_NAME\"" >&2
  exit 1
fi

# idf.py 不是独立命令：优先用 PATH 里的，否则用 IDF 的 venv python 直接跑工具脚本
if command -v idf.py >/dev/null 2>&1; then
  IDF_PY=(idf.py)
elif [ -n "${IDF_PYTHON_ENV_PATH:-}" ] && [ -x "$IDF_PYTHON_ENV_PATH/bin/python" ]; then
  IDF_PY=("$IDF_PYTHON_ENV_PATH/bin/python" "$IDF_PATH/tools/idf.py")
else
  echo "找不到 idf.py，请先 source ESP-IDF 的 export.sh 或激活脚本" >&2
  exit 1
fi

"${IDF_PY[@]}" -C "$ROOT" -B "$BUILD" -DLING_SDK_DIR="$SDK" build
