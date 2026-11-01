#!/usr/bin/env bash
# Builds the CD image in the lobby-saturn-build image, then makes the 2352-byte .bin/.cue on the host.
# Usage: ./build.sh [DIAL='#10*0*0*22#'] [WAIT='#023#']
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LIBS="$(cd "$HERE/../../.." && pwd)"
REL="${HERE#"$LIBS"/}"
MAKEVARS=()
for a in "$@"; do MAKEVARS+=("$a"); done

docker run --rm --platform linux/amd64 \
    -v "$LIBS:/workspace" -w "/workspace/$REL" \
    lobby-saturn-build:latest \
    make clean all ${MAKEVARS[@]+"${MAKEVARS[@]}"}

python3 -I "$HERE/../netlink-dialtest/mkcue.py" "$HERE/build/modem-roles.iso" "$HERE/build/modem-roles.bin"
cp "$HERE/modem-roles.mgl" "$HERE/build/"
ls -l "$HERE/build/modem-roles."{bin,cue,mgl}
