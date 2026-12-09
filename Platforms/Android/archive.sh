#!/usr/bin/env bash
# Archive operations need a resolved JDK; the first argument selects its Java executable.
set -euo pipefail
java="$1"
shift
helper_dir="$(cd "$(dirname "$0")" && pwd -P)"
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*)
    # JDK 17's Windows launcher narrows argv to the system code page. Java reads
    # environment variables as Unicode, including paths that argv cannot represent.
    export LEVYE_ARCHIVE_CWD="$(cygpath -am "$PWD")"
    operation="$1"
    index=0
    for argument in "$@"; do
      # Environment arguments bypass MSYS argv conversion. Convert filesystem
      # paths explicitly, while keeping ZIP entry names relative and unchanged.
      if [[ "$index" == 1 || ( "$index" == 2 && "$operation" != store ) ]]; then
        argument="$(cygpath -am "$argument")"
      fi
      export "LEVYE_ARCHIVE_ARG_$index=$argument"
      index=$((index + 1))
    done
    export LEVYE_ARCHIVE_ARG_COUNT="$index"
    # Use a relative ASCII source filename even when the framework path is Unicode.
    java="$(command -v "$java")"
    cd "$helper_dir"
    exec "$java" AndroidArchive.java --environment
    ;;
  *) exec "$java" "$helper_dir/AndroidArchive.java" "$@" ;;
esac
