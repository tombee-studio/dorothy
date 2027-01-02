#!/bin/sh
# Checks how the Dorothy version (selfhost/z3.dorothy) finds and runs Z3: it has to answer like the
# one in C++, also when Z3 misbehaves, and must leave no program and no file behind. Most of this
# uses a program that pretends to be Z3. The rest needs the real one, and is skipped when there is
# none, unless DOROTHY_TEST_Z3 is set. Needs clang. Run from the repository root:
#   sh tests/z3_process_test.sh dist/dorothy
export LC_ALL=C.UTF-8 # with C, Git Bash loses the Japanese letters of a path
dorothy=$1
[ -n "$dorothy" ] || { echo "Usage: sh tests/z3_process_test.sh <dorothy>" >&2; exit 2; }
. tests/shard.sh
only_in_shard 0
case $dorothy in /* | ?:*) ;; *) dorothy=$(pwd)/$dorothy ;; esac
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
passed=0
failed=0
pass() { passed=$((passed + 1)); }
fail() {
    failed=$((failed + 1))
    echo "FAILED: $1"
    [ -z "${2-}" ] || head -n 15 "$2"
}

case $(uname -s) in
    MINGW* | MSYS* | CYGWIN*) main=prover_main_windows math= exe=.exe ;;
    *) main=prover_main math=-lm exe= ;;
esac
# A path in the form of this system. Nothing else changes it on the way to the program.
native() { if [ -n "$exe" ]; then cygpath -m "$1"; else echo "$1"; fi; }

"$dorothy" --no-verify --emit-llvm selfhost/$main.dorothy >"$tmp/prover.ll" 2>"$tmp/log" &&
    clang -Wno-override-module -o "$tmp/prover.exe" "$tmp/prover.ll" $math 2>"$tmp/log" &&
    mkdir "$tmp/a folder 日本" "$tmp/a folder 日本/tmp" &&
    clang -w -o "$tmp/fake.exe" tests/fake_z3.c 2>"$tmp/log" &&
    mv "$tmp/fake.exe" "$tmp/a folder 日本/z3$exe" ||
    { echo "FAILED: building selfhost/$main.dorothy or tests/fake_z3.c"; cat "$tmp/log"; exit 1; }

real=${DOROTHY_Z3-}
path=$PATH
folder=$(native "$tmp/a folder 日本")
DOROTHY_Z3=$folder/z3$exe
DOROTHY_FAKE_ALIVE=$(native "$tmp/alive")
export DOROTHY_Z3 DOROTHY_FAKE_Z3 DOROTHY_FAKE_ALIVE

# Two conditions that the built-in prover leaves open: no square is 2, and one whose numbers are too
# large. Because of the product, Z3 is asked about the first one without names, and then with them.
cat >"$tmp/one.txt" <<'END'
condition
atom - - - -
product 0 0
against-le -2,1:1
against-le 2,1:-1
END
cat >"$tmp/plain.txt" <<'END'
condition
atom - - - -
atom - - - -
le 7,0:9223372036854775807,1:-9223372036854775783
le 5,0:-9223372036854775805,1:9223372036854775771
subject 0
END

# answers <name> <file> [<option>...]: both versions give the same answer, which is in $tmp/log.
answers() {
    name=$1 file=$2
    shift 2
    "$dorothy" --ask-z3 "$(native "$file")" "$@" >"$tmp/want" 2>&1
    want=$?
    # The temporary files of the Windows version go to this folder.
    TMP="$folder/tmp" TEMP="$folder/tmp" TMPDIR="$folder/tmp" "$tmp/prover.exe" --ask-z3 "$(native "$file")" "$@" >"$tmp/log" 2>&1
    got=$?
    tr -d '\r' <"$tmp/want" >"$tmp/want.txt"
    tr -d '\r' <"$tmp/log" >"$tmp/log.txt"
    if [ $want -eq 0 ] && [ $got -eq 0 ] && cmp -s "$tmp/want.txt" "$tmp/log.txt"; then pass; else
        fail "$name: exit codes $want and $got" "$tmp/want.txt"
        head -n 15 "$tmp/log.txt"
    fi
    if [ -z "$(ls "$tmp/a folder 日本/tmp")" ]; then pass; else fail "$name: files are left"; fi
}
shows() { if grep -qF -e "$1" "$tmp/log.txt"; then pass; else fail "'$1' is missing" "$tmp/log.txt"; fi; }
# fakes <mode> <text that the output has>
fakes() {
    DOROTHY_FAKE_Z3=$1
    for file in one plain; do answers "$1 ($file)" "$tmp/$file.txt" --z3-seconds 30; done
    shows "$2"
}

fakes unsat 'settled 1 of 1 condition'
fakes echo '  example 0:'
fakes negative '  example 0:-7'
# It has not read which names it was asked for.
fakes 'closed input' 'settled 0 of 1'
fakes unknown 'settled 0 of 1 condition that the built-in prover left open'
for mode in nothing 'no input' 'cut off' deep 'wrong name' crash status 'errors first' endless; do
    fakes "$mode" 'settled 0 of 1'
done
fakes 'large value' 'unproved'

# More input than a pipe holds, and a program that does not read it
{
    cat "$tmp/plain.txt"
    i=0
    while [ $i -lt 20000 ]; do echo "le -$i,0:3,1:-5"; i=$((i + 1)); done
} >"$tmp/large.txt"
for DOROTHY_FAKE_Z3 in echo 'errors first' 'no input' 'closed input'; do
    answers "a large condition with '$DOROTHY_FAKE_Z3'" "$tmp/large.txt"
done

# One that never ends is stopped
for DOROTHY_FAKE_Z3 in hang 'answer and hang'; do
    rm -f "$tmp/alive"
    answers "$DOROTHY_FAKE_Z3" "$tmp/plain.txt" --z3-seconds 1
    shows 'settled 0 of 1'
    if [ -s "$tmp/alive" ]; then pass; else fail "$DOROTHY_FAKE_Z3: it did not run"; fi
    before=$(wc -c <"$tmp/alive")
    sleep 1
    if [ "$before" -eq "$(wc -c <"$tmp/alive")" ]; then pass; else fail "$DOROTHY_FAKE_Z3: it still runs"; fi
done

# ===== Finding it =====

DOROTHY_FAKE_Z3=unsat
export DOROTHY_FAKE_VERSION
for DOROTHY_FAKE_VERSION in 'Z3 version 4.8.12 - 64 bit' 'Z3 version 5.5.0' 'Z3 version 4.8.11' 'Z3 version 3.9.99' \
                            'Z3 version 6.0.0' 'usage: z3' ''; do
    answers "the version '$DOROTHY_FAKE_VERSION'" "$tmp/one.txt"
done
# The variables are not set in the line of the call, because the sh of macOS keeps them after the
# call of a function.
DOROTHY_FAKE_VERSION='Z3 version 4.8.11'
answers 'an old version' "$tmp/one.txt"
shows 'version 4.8.11 is not supported'
DOROTHY_FAKE_VERSION='Z3 version 4.99.9'
DOROTHY_FAKE_Z3='version fails'
answers 'a version with an exit code' "$tmp/one.txt"
shows 'it did not tell its version'
DOROTHY_FAKE_Z3=unsat
DOROTHY_Z3=off
answers 'off' "$tmp/one.txt"
shows '"state":"off"'
for wanted in "$folder/nothing$exe" "$folder" "$tmp/one.txt"; do
    DOROTHY_Z3=$wanted
    answers "$wanted" "$tmp/one.txt"
    shows 'it is not a program'
done
if (cd "$tmp/a folder 日本" && failed=0 && DOROTHY_Z3=./z3$exe answers 'a relative path' "$tmp/one.txt" &&
    shows 'Z3 4.99.9' && [ "$failed" -eq 0 ]); then pass; else fail 'a relative path'; fi
DOROTHY_Z3=
PATH="$tmp/nothing:$tmp/a folder 日本:$path"
answers 'PATH' "$tmp/one.txt"
shows 'Z3 4.99.9 ('
PATH=$path
# A project must not be able to bring its own Z3.
for start in . ./ ''; do
    if (cd "$tmp/a folder 日本" && failed=0 && PATH="$start:$path" answers "the folder '$start' in PATH" "$tmp/one.txt" &&
        ! grep -q 'Z3 4.99.9' "$tmp/log.txt" && [ "$failed" -eq 0 ]); then pass; else
        fail "the folder '$start' in PATH is used" "$tmp/log.txt"
    fi
done

# ===== The real one =====

DOROTHY_Z3=$real
unset DOROTHY_FAKE_Z3 DOROTHY_FAKE_VERSION
answers 'the real Z3 and a condition' "$tmp/one.txt"
if grep -qF '"state":"used"' "$tmp/log.txt"; then
    # Products, elements of arrays, floating-point numbers and facts about all numbers of a range
    cat >"$tmp/kinds.txt" <<'END'
condition
atom 0 - - -
atom 0 - - -
atom 1 2147483647 - -
atom 1 2147483647 - -
product 1 2
product 2 3
le 1,0:1,2:-1
le 1,1:1,3:-1
against-le 0,0:-1,4:-1,5:1
condition
atom 2 9 - -
atom 2 9 - -
product 0 1
against-ne -35,2:1
against-le -36,2:1
against-le 34,2:-1
condition
atom 0 9 - -
atom 0 9 - -
atom - - - -
atom - - - -
product 2 2
write 0 1 0,0:1 0,2:1
read 0 1 0,1:1 0,3:1
le 0,0:1,1:-1
le 0,0:-1,1:1
against-ne 0,2:1,3:-1
against-le 1,4:1
condition
real any double
real any double
real add 0 1
real constant 0
real constant 1
holds le 3 0
holds le 0 4
holds le 3 1
holds le 1 4
fails le 3 2
subject 2
condition
atom - - - -
atom - - - -
atom - - - -
atom - - - -
atom - - - -
product 3 4
read 0 1 0,0:1 0,1:1
universal 1 usable 3
 outer 2
 bound 3 0 0,2:1
 case
  le 0,3:-1
  le 1,2:-1,3:1
  le 1,5:1
  read 0 1 0,3:1 0,4:1
le 0,0:-1
le 1,0:1,2:-1
against-le 1,0:2,1:2
END
    answers 'the real Z3 and every kind of condition' "$tmp/kinds.txt"
    shows '  by Z3'
    for program in frameworks/glinda/gpu.dorothy selfhost/wide.dorothy; do
        "$dorothy" --emit-conditions $program >"$tmp/conditions.txt" 2>/dev/null
        answers "the real Z3 and $program" "$tmp/conditions.txt"
        shows ' settled '
    done
elif [ -n "${DOROTHY_TEST_Z3-}" ]; then
    fail 'there is no Z3' "$tmp/log.txt"
else
    echo "SKIPPED: the real Z3: $(grep '^Z3' "$tmp/log.txt")"
fi

echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ]
