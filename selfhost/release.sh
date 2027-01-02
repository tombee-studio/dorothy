#!/bin/sh
# Builds the compiler written in Dorothy in the way it is released. From the repository root:
#   sh selfhost/release.sh --version 0.0.11 dist/dorothy
# Chapter 6.8 of docs/spec/selfhost.md describes it. .github/workflows/release.yml still releases
# the version in C++ (#331).
export LC_ALL=C

usage() {
    cat <<'END'
Usage: sh selfhost/release.sh [options] <dorothy>

Builds selfhost/ for the system of this computer, and writes dorothy-linux, dorothy-macos or
dorothy-windows.exe. <dorothy> is a compiler that can build selfhost/: the version in C++, or an
earlier release. It builds the first generation, which builds the second one. That is the one to
release, if it writes the LLVM IR that it was made from when it compiles the compiler again.

Needs clang. On Windows, run it in the UCRT64 shell of MSYS2: msvcrt.dll, which other toolchains
use, lacks what the compiler needs to read C headers and paths with every character.

Options:
  --version <version>  What 'dorothy --version' shows, such as 0.0.11 (default: dev)
  --output <folder>    Where to write the program (default: dist)
  --optimize <level>   The level of clang from 0 to 3 (default: 0, as for the version in C++)
  --help               Show this help

Exit code: 0 when the program was written, 1 when not, 2 for a mistake in the call
END
}

fail() {
    echo "release.sh: $*" >&2
    exit 2
}

version=dev
output=dist
level=0
while [ $# -gt 0 ]; do
    case $1 in
        --version)
            # It becomes a part of the source code.
            case ${2-} in '' | *[!0-9A-Za-z.-]*) fail "--version needs a version such as 0.0.11" ;; esac
            version=$2
            shift 2 ;;
        --output)
            [ -n "${2-}" ] || fail "--output needs a folder"
            output=$2
            shift 2 ;;
        --optimize)
            case ${2-} in [0-3]) ;; *) fail "--optimize needs a level from 0 to 3" ;; esac
            level=$2
            shift 2 ;;
        --help) usage; exit 0 ;;
        -*) fail "unknown option '$1'; see --help" ;;
        *) break ;;
    esac
done
[ $# -eq 1 ] || fail "one compiler is needed; see --help"
command -v "$1" >/dev/null || fail "cannot run '$1'"
command -v clang >/dev/null || fail "clang is needed"
[ -f selfhost/main.dorothy ] || fail "run it from the root of the repository"
case $1 in */*) first=$(cd "$(dirname "$1")" && pwd)/$(basename "$1") ;; *) first=$1 ;; esac

main=selfhost/main.dorothy
static=
math=-lm
case $(uname -s) in
    Linux) name=dorothy-linux ;;
    Darwin) name=dorothy-macos ;;
    # Without -static, the program could need DLLs that only this computer has.
    MINGW* | MSYS* | CYGWIN*) name=dorothy-windows.exe main=selfhost/main_windows.dorothy static=-static math= ;;
    *) fail "there is no release for $(uname -s)" ;;
esac
mkdir -p "$output" && output=$(cd "$output" && pwd) || exit 2
work=$(mktemp -d) || exit 2
trap 'rm -rf "$work"' EXIT
trap 'exit 2' HUP INT TERM

# The version is only in a copy of the source code.
mkdir "$work/selfhost" && cp -R selfhost/.dorothy selfhost/*.dorothy "$work/selfhost" && cd "$work" || exit 2
sed "s/return \"dev\";/return \"$version\";/" selfhost/version.dorothy >version &&
    grep -q "return \"$version\";" version && mv version selfhost/version.dorothy ||
    { echo "FAILED: selfhost/version.dorothy does not return \"dev\""; exit 1; }

# ir <compiler> <file>: the code of the compiler.
ir() {
    # shellcheck disable=SC2086 # $options is a list
    "$1" $options --no-contracts --emit-llvm $main >"$2" 2>log </dev/null && return
    echo "FAILED: $1 does not compile $main"
    cat log
    exit 1
}
# link <IR> <program> <level>
link() {
    # shellcheck disable=SC2086 # $static and $math are empty or one option
    clang "-O$3" -Wno-override-module "$1" $static -o "$2" $math 2>log && return
    echo "FAILED: clang does not build $2"
    cat log
    exit 1
}
# v0.0.10 and earlier versions prove everything, which takes minutes.
if "$first" --help 2>/dev/null | grep -q '^  --no-verify '; then options=--no-verify; else options=; fi
ir "$first" generation1.ll
options=--no-verify
# With another level than the second one. Otherwise, when <dorothy> writes the same IR as the
# first generation, both would be the same program, and their comparison would show nothing.
case $level in 0) other=2 ;; *) other=0 ;; esac
link generation1.ll ./generation1.exe $other
ir ./generation1.exe generation2.ll
link generation2.ll "./$name" "$level"
ir "./$name" generation3.ll
if ! cmp -s generation2.ll generation3.ll; then
    echo "FAILED: generation 1 and generation 2 write different LLVM IR for $main"
    exit 1
fi
echo "Generation 1 and generation 2 write the same LLVM IR for $main."
shown=$("./$name" --version | tr -d '\r')
[ "$shown" = "dorothy $version" ] || { echo "FAILED: the version is '$shown'"; exit 1; }
mv "$name" "$output/$name" || exit 1
echo "$shown: $output/$name"
