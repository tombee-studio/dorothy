#!/bin/sh
# Checks that the compiler written in Dorothy can compile itself. From the repository root:
#   sh selfhost/bootstrap.sh dist/dorothy
# The version in C++ builds the first generation, which builds the second one. Both must write the
# same LLVM IR for everything in selfhost/. Chapter 6.7 of docs/spec/selfhost.md describes it.
export LC_ALL=C

usage() {
    cat <<'END'
Usage: sh selfhost/bootstrap.sh [options] <dorothy>

Builds selfhost/ with this compiler, which is the version in C++, and then with the result.
Needs clang. To compare the time and the memory, build the version in C++ with -O2.

Options:
  --runs <number>  How often to measure; the shortest time counts (default: 5)
  --keep <folder>  Keep the LLVM IR and the programs of both generations in this folder
  --help           Show this help

Exit code: 0 when the generations agree and the first one needs at most twice the time and the
memory of the version in C++, 1 when not, 2 for a mistake in the call
END
}

fail() {
    echo "bootstrap.sh: $*" >&2
    exit 2
}

runs=5
keep=
while [ $# -gt 0 ]; do
    case $1 in
        --runs)
            case ${2-} in '' | 0 | *[!0-9]*) fail "--runs needs a number" ;; esac
            runs=$2
            shift 2 ;;
        --keep)
            [ -n "${2-}" ] || fail "--keep needs a folder"
            keep=$2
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

if [ -n "$keep" ]; then
    mkdir -p "$keep" || exit 2
    work=$(cd "$keep" && pwd)
else
    work=$(mktemp -d) || exit 2
    trap 'rm -rf "$work"' EXIT
    trap 'exit 2' HUP INT TERM
fi
case $(uname -s) in
    MINGW* | MSYS* | CYGWIN*) main=selfhost/main_windows.dorothy windows=1 math= ;;
    *) main=selfhost/main.dorothy windows= math=-lm ;;
esac

# build <generation> <compiler> <option for clang>
build() {
    "$2" --no-verify --no-contracts --emit-llvm $main >"$work/generation$1.ll" 2>"$work/log" </dev/null &&
        clang "$3" -Wno-override-module "$work/generation$1.ll" -o "$work/generation$1.exe" $math 2>"$work/log" && return
    echo "FAILED: building generation $1"
    cat "$work/log"
    exit 1
}
# The second generation is not optimized: clang must not change what the compiler does, and this
# takes less time. Otherwise both would be the same program.
build 1 "$first" -O2
build 2 "$work/generation1.exe" -O0

failed=0
# same <what> <compare.sh options>...: whether both compilers write the same.
same() {
    echo "$1"
    shift
    sh selfhost/compare.sh --stage ir "$@" >"$work/result" || failed=1
    cat "$work/result"
}
if cmp -s "$work/generation1.ll" "$work/generation2.ll"; then
    echo "The version in C++ and generation 1 write the same LLVM IR for $main."
else
    failed=1
    echo "FAILED: the version in C++ and generation 1 write different LLVM IR for $main"
fi
same "Generation 1 and generation 2:" "$work/generation1.exe" "$work/generation2.exe" selfhost

# Both compilers run clang to read the C headers, which takes longer than the rest. So this gives
# them its output, except on Windows, where a script cannot take the place of a program.
without="with clang, which reads the C headers"
if [ -z "$windows" ]; then
    without="without clang, which reads the C headers"
    mkdir -p "$work/bin"
    cat >"$work/bin/clang" <<END
#!/bin/sh
for file; do :; done
name=\$(cksum <"\$file" | tr ' ' .)
[ -f "$work/bin/\$name" ] || "$(command -v clang)" "\$@" >"$work/bin/\$name" || { rm "$work/bin/\$name"; exit 1; }
exec cat "$work/bin/\$name"
END
    chmod +x "$work/bin/clang"
    PATH=$work/bin:$PATH
    export PATH
fi
run=0
: >"$work/times"
while [ "$run" -le "$runs" ]; do # the first one only fills the caches
    sh selfhost/compare.sh --stage ir --keep "$work/measure" "$first" "$work/generation1.exe" $main >"$work/result" ||
        { failed=1; cat "$work/result"; }
    [ "$run" -eq 0 ] || tail -n 1 "$work/measure/times.txt" >>"$work/times"
    run=$((run + 1))
done
echo "Time and memory for $main, $without:"
awk -F '\t' '
    function least(a, b) { return a == "" || b + 0 < a ? b + 0 : a }
    function show(what, a, b, unit, form) {
        if (a <= 0) { print "  " what ": not measured"; return }
        printf "  %s: C++ " form ", generation 1 " form " " unit ", %.2f times\n", what, a, b, b / a
        if (b / a > 2) { print "FAILED: more than twice the " what; failed = 1 }
    }
    { a = least(a, $3); b = least(b, $5); c = least(c, $4); d = least(d, $6) }
    END {
        show("time", a, b, "s", "%.2f")
        show("memory", c / 1024, d / 1024, "MB", "%.1f")
        exit failed
    }' "$work/times" || failed=1
rm -rf "$work/measure" "$work/bin" "$work/times" "$work/result" "$work/log"

[ "$failed" -ne 0 ] || echo "OK"
exit "$failed"
