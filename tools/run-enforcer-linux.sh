#!/bin/bash
# Start the built SurrealEngine with an X-COM: Enforcer folder.
# Usage: tools/run-enforcer-linux.sh "/path/to/X-COM Enforcer" [more args]

set -e

if [ -z "$1" ]; then
	echo "usage: $0 \"/path/to/X-COM Enforcer\"" >&2
	exit 1
fi

GAME_DIR=$1
shift

HERE=$(cd "$(dirname "$0")/.." && pwd)
ENGINE=$HERE/build/SurrealEngine

if [ ! -x "$ENGINE" ]; then
	echo "Build the engine first: cmake --build build -j" >&2
	exit 1
fi

# Use the null audio device when the machine has no sound card.
if [ -z "$ALSOFT_DRIVERS" ] && [ ! -e /dev/snd ]; then
	export ALSOFT_DRIVERS=null
fi

exec "$ENGINE" "$GAME_DIR" "$@"
