#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
python3 "$DIR/install-cerro.py" "$@"
echo ""
read -rp "Press Enter to close..."
