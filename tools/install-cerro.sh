#!/usr/bin/env bash
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if ! python3 -c 'import sys; sys.exit(sys.version_info < (3, 8))' 2>/dev/null; then
    echo "Python 3.8 or newer is required."
    [ "$(uname)" = Darwin ] && echo "Run: xcode-select --install   (or install it from https://www.python.org/downloads/)"
    exit 1
fi
exec python3 "$DIR/install-cerro.py" "$@"
