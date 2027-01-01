#!/usr/bin/env bash
# Quest APK. Run inside nix-shell.
#   quest/build.sh           -> quest/android/app/build/outputs/apk/debug/app-debug.apk
#   quest/build.sh release   -> quest/android/app/build/outputs/apk/release/app-release.apk
set -euo pipefail
ROOT=$(cd "$(dirname "$0")" && pwd)
type=${1:-debug}
case $type in
  debug) task=assembleDebug ;;
  release) task=assembleRelease ;;
  *) echo "usage: $0 [debug|release]" >&2; exit 2 ;;
esac
cd "$ROOT/android"
gradle --no-daemon -q "$task"
ls -la "$ROOT/android/app/build/outputs/apk/$type/app-$type.apk"
