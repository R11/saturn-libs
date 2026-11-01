#!/usr/bin/env bash
# Builds the CD image in the lobby-saturn-build image, then makes the 2352-byte .bin/.cue on the host.
# Usage: ./build.sh [DIAL='#10*0*0*22#'] [BAUD_DIVISOR=1]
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

python3 -I "$HERE/mkcue.py" "$HERE/build/netlink-dialtest.iso" "$HERE/build/netlink-dialtest.bin"
cp "$HERE/netlink-dialtest.mgl" "$HERE/build/"
ls -l "$HERE/build/netlink-dialtest."{bin,cue,mgl}
