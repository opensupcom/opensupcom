#!/usr/bin/env bash
# verify_stamp.sh against small repositories: without a tag, on one, after one, with
# changed files, and with a program of another commit.
#
# Usage: tools/test_verify_stamp.sh
set -u
HERE="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d -t osc-stamp.XXXXXX)" || exit 1
trap 'rm -rf "$WORK"' EXIT
# Nobody's settings, and no repository around this one.
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE
count=0 failed=0

repository() {                       # an empty one with the two scripts in it
    R="$WORK/$1"
    mkdir -p "$R/tools" "$R/src/core"
    cp "$HERE/tools/verify_stamp.sh" "$R/tools/"
    cp "$HERE/src/core/git_stamp.cmake" "$R/src/core/"
    printf '/build-rel/\n' > "$R/.gitignore"
    git -C "$R" init -q
    git -C "$R" config user.name Somebody
    git -C "$R" config user.email nobody@localhost
    commit one
}
commit() { echo "$1" > "$R/a.txt"; git -C "$R" add -A; git -C "$R" commit -qm "$1"; }

# What the compiler makes of the header, between bytes that are no text.
build() {
    mkdir -p "$R/build-rel"
    cmake -DSRC_DIR="$R" -DOUT_FILE="$R/build-rel/stamp.h" -P "$R/src/core/git_stamp.cmake"
    local commit
    commit="$(sed -n 's/^#define OSC_COMMIT "\(.*\)"$/\1/p' "$R/build-rel/stamp.h")"
    printf '\177ELF\0\1\2 build something\0build %s\0\3\4' "$commit" > "$R/build-rel/opensupcom"
    chmod +x "$R/build-rel/opensupcom"
}

says() {                             # name, exit code, words that must be in the answer
    local out rc
    out="$(bash "$R/tools/verify_stamp.sh" 2>&1)"; rc=$?
    count=$((count + 1))
    if [ "$rc" != "$2" ] || [[ "$out" != *"$3"* ]]; then
        failed=$((failed + 1))
        printf 'FAILED %s: exit code %s, not %s, or not "%s":\n%s\n' "$1" "$rc" "$2" "$3" "$out"
    fi
}
head_of() { git -C "$R" rev-parse HEAD; }

repository none
build; says "no tag" 0 "built from $(head_of)"
git clone -q --depth 1 "file://$R" "$WORK/shallow"
R="$WORK/shallow"
build; says "a clone without history" 0 "built from $(head_of)"

repository tags
git -C "$R" tag -a v1 -m v1
build; says "on a tag" 0 "built from $(head_of)"
git -C "$R" tag light
says "a second, light tag after the build" 0 "built from $(head_of)"
commit two
says "a commit after the build" 1 "STALE"
build; says "after a tag" 0 "built from $(head_of)"
echo three > "$R/a.txt"
says "changed after the build" 0 "files were changed"
build; says "changed before the build" 0 "$(head_of)-dirty"
git -C "$R" commit -qam three
says "and then committed" 1 "STALE"

printf 'a program without a stamp' > "$R/build-rel/opensupcom"
says "no stamp" 2 "could not read"
rm "$R/build-rel/opensupcom"
says "no program" 2 "no program"
build
rm -rf "$R/.git"
export GIT_CEILING_DIRECTORIES="$WORK"
says "no repository" 2 "which commit"

echo "$((count - failed)) of $count passed"
[ "$failed" = 0 ]
