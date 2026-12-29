#!/bin/sh
# The whole doctest suite in four independent parts, each with its own temporary folder. Run from the clone in Git Bash.
cd "$(dirname "$0")/.." || exit 1
part() {
    d=build-direct/suite$1; mkdir -p "$d"; w=$(cygpath -w "$PWD/$d")
    TMP=$w TEMP=$w VAULTSEARCH_STATE_DIR=$w\\state ./build-direct/vault_tests.exe --first=$2 --last=$3 > "$d.log" 2>&1
    echo "part $1 exit $? $(grep -a 'test cases' "$d.log" | tr -d '\r')"
}
part 1 1 30 & part 2 31 62 & part 3 63 86 & part 4 87 999 &
wait
