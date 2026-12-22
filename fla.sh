#!/bin/sh

set -eu

FQBN=${FQBN:-m5stack:esp32:m5stack_stopwatch}
SKETCH_DIR=${SKETCH_DIR:-$(CDPATH= cd "$(dirname "$0")" && pwd)}
TMP_ROOT=$(CDPATH= cd -P "${TMPDIR:-/tmp}" && pwd -P)
BUILD_DIR=${BUILD_DIR:-${TMP_ROOT%/}/counterclock-arduino-build}
FRESH=0
DEBUG=0
JOBS=0
PORT=${PORT:-}
COMPILE_ONLY=0

usage() {
	cat <<EOF
Usage: $0 [options]

Compile counterclock.ino and upload it to an attached M5Stack StopWatch.

Options:
  -p, --port PORT       Serial port to upload to, for example /dev/cu.usbmodem1101
  -b, --fqbn FQBN       Arduino board FQBN (default: $FQBN)
  -c, --compile-only    Compile without uploading
  -j, --jobs N          Parallel compiler jobs (0: automatic, 1: serial)
      --fresh           Use a temporary build directory for this run
      --debug           Enable Arduino CLI debug logs during compilation
  -h, --help            Show this help

Environment:
  ARDUINO_CLI           Path to arduino-cli
  ARDUINO_LIBRARIES     Parent directory of M5Unified, M5GFX and M5PM1
  BUILD_DIR             Build output directory (default: $BUILD_DIR)
  PORT                  Serial port, same as --port
  FQBN                  Board FQBN, same as --fqbn
EOF
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--fresh)
			FRESH=1
			shift
			;;
		--debug)
			DEBUG=1
			shift
			;;
		-j|--jobs)
			case "${2:-}" in
				''|*[!0-9]*) echo "Expected a non-negative integer after $1" >&2; exit 2 ;;
			esac
			JOBS=$2
			shift 2
			;;
		-p|--port)
			if [ "$#" -lt 2 ]; then
				echo "Missing value for $1" >&2
				exit 2
			fi
			PORT=$2
			shift 2
			;;
		-b|--fqbn)
			if [ "$#" -lt 2 ]; then
				echo "Missing value for $1" >&2
				exit 2
			fi
			FQBN=$2
			shift 2
			;;
		-c|--compile-only)
			COMPILE_ONLY=1
			shift
			;;
		-h|--help)
			usage
			exit 0
			;;
		*)
			echo "Unknown option: $1" >&2
			usage >&2
			exit 2
			;;
	esac
done

find_arduino_cli() {
	if [ -n "${ARDUINO_CLI:-}" ]; then
		printf '%s\n' "$ARDUINO_CLI"
		return
	fi

	if command -v arduino-cli >/dev/null 2>&1; then
		command -v arduino-cli
		return
	fi

	for candidate in \
		"/opt/homebrew/bin/arduino-cli" \
		"/usr/local/bin/arduino-cli" \
		"/opt/arduino-ide/resources/app/lib/backend/resources/arduino-cli" \
		"/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
	do
		if [ -x "$candidate" ]; then
			printf '%s\n' "$candidate"
			return
		fi
	done

	echo "Could not find arduino-cli. Install it or set ARDUINO_CLI=/path/to/arduino-cli." >&2
	exit 1
}

find_libraries() {
	if [ -n "${ARDUINO_LIBRARIES:-}" ]; then
		printf '%s\n' "$ARDUINO_LIBRARIES"
		return
	fi

	for candidate in \
		"$HOME/Library/Arduino/libraries" \
		"$HOME/Arduino/libraries" \
		"$HOME/Documents/Arduino/libraries"
	do
		if [ -d "$candidate/M5Unified" ] && [ -d "$candidate/M5GFX" ] && [ -d "$candidate/M5PM1" ]; then
			printf '%s\n' "$candidate"
			return
		fi
	done

	printf '%s\n' ""
}

first_existing_port() {
	for pattern in \
		/dev/cu.usbmodem* \
		/dev/cu.usbserial* \
		/dev/ttyACM* \
		/dev/ttyUSB*
	do
		for candidate in $pattern; do
			if [ -e "$candidate" ]; then
				printf '%s\n' "$candidate"
				return
			fi
		done
	done
}

ARDUINO_CLI_PATH=$(find_arduino_cli)
LIBRARIES=$(find_libraries)

if [ "$FRESH" -eq 1 ]; then
	BUILD_DIR=$(mktemp -d "${TMP_ROOT%/}/counterclock-build.XXXXXXXX")
	trap 'rm -rf -- "$BUILD_DIR"' EXIT
fi

firmware_version() {
	version=$(git -C "$SKETCH_DIR" describe --tags --match 'v[0-9]*' --always --abbrev=7 --dirty='*' 2>/dev/null) || version=dev
	# Keep the compiler flag safe and the label within 24 C64 characters.
	case "$version" in
		*[!a-zA-Z0-9.*+-]*) version=dev ;;
	esac
	if [ "${#version}" -gt 24 ]; then
		version=$(git -C "$SKETCH_DIR" describe --always --match '' --abbrev=7 --dirty='*' 2>/dev/null) || version=dev
	fi
	echo "$version"
}

compile_cmd() {
	# Reusing Arduino CLI's include cache can stall library discovery.
	# Keep the compiled sketch, libraries and core for incremental builds.
	if [ -f "$BUILD_DIR/build.options.json" ] && [ -f "$BUILD_DIR/includes.cache" ]; then
		rm -f -- "$BUILD_DIR/includes.cache"
	fi
	set -- compile --fqbn "$FQBN" --build-path "$BUILD_DIR" --jobs "$JOBS"
	version=$(firmware_version)
	echo "Firmware: $version"
	set -- "$@" --build-property "compiler.cpp.extra_flags=-DCOUNTERCLOCK_VERSION=\"$version\""
	if [ "$DEBUG" -eq 1 ]; then
		set -- "$@" -v --log --log-level debug
	fi
	if [ -n "$LIBRARIES" ]; then
		for lib in M5Unified M5GFX M5PM1; do
			echo "Library: $LIBRARIES/$lib"
			set -- "$@" --library "$LIBRARIES/$lib"
		done
	else
		echo "Libraries: arduino-cli defaults"
	fi
	"$ARDUINO_CLI_PATH" "$@" "$SKETCH_DIR"
	echo "Compilation complete"
}

echo "Compiling $SKETCH_DIR"
echo "Board: $FQBN"
echo "Build directory: $BUILD_DIR"
compile_cmd

if [ "$COMPILE_ONLY" -eq 1 ]; then
	exit 0
fi

if [ -z "$PORT" ]; then
	PORT=$(first_existing_port || true)
fi

if [ -z "$PORT" ]; then
	echo "No serial port found. Connect the board or pass --port /dev/..." >&2
	exit 1
fi

echo "Uploading to $PORT"
"$ARDUINO_CLI_PATH" upload --fqbn "$FQBN" --port "$PORT" --input-dir "$BUILD_DIR" "$SKETCH_DIR"
