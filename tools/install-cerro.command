#!/usr/bin/env bash
cd "$(dirname "$0")" || exit 1
bash ./install-cerro.sh "$@"
echo ""
read -rp "Press Enter to close..."
