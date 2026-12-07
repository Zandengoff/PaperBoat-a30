#!/bin/sh
# Paper Mario - Miyoo A30 (spruceOS), A30PORTS layout.
# This file is packaged as "Paper Mario.sh" next to the "Paper Mario" game
# folder.  Extract the release zip into /mnt/SDCARD/Roms/A30PORTS/ and launch
# it from Games -> Ports.
GAME_DIR="$(CDPATH= cd -- "$(dirname "$0")" && pwd)/Paper Mario"
cd "$GAME_DIR" || exit 1
export HOME="$GAME_DIR"
export LD_LIBRARY_PATH="/usr/miyoo/lib:/usr/miyoo/lib/sdl2:/usr/lib:$GAME_DIR/lib:$LD_LIBRARY_PATH"
export SDL_VIDEODRIVER=mali
export SDL_AUDIODRIVER=alsa
# the A30 stick daemon: d-pad mode while the game runs
killall -q -USR2 joystickinput 2>/dev/null
./paperboat "$@" > log.txt 2>&1
ret=$?
killall -q -USR1 joystickinput 2>/dev/null
exit $ret
