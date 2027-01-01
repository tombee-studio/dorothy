#!/bin/sh
# Runs two versions of the compiler on the same programs and compares what they print:
# the one in C++ with the one in Dorothy, or any two builds. From the repository root:
#   sh selfhost/compare.sh dist/dorothy dist/dorothy-selfhost
# docs/spec/selfhost-compare.md describes the stages and the form of their output.
export LC_ALL=C # sort and compare bytes, and write the time as 0.12

usage() {
    cat <<'END'
Usage: sh selfhost/compare.sh [options] <reference> <other> [<file or folder>]...

Compares two compilers by the standard output, the standard error and the exit code for
each program, and shows the first line that differs. Without a file or folder, the
programs are those in example, frameworks and selfhost.

Options:
  --stage <stage>   What to compare; repeat it for more (default: tokens, ast and ir)
                      tokens   the tokens; the only stage that reads .spec.dorothy files
                      ast      the syntax tree
                      errors   the errors and warnings of a build, without the LLVM IR
                      ir       the same with the LLVM IR
  --keep <folder>   Keep all output in this folder, and the time and peak memory of each
                    program in times.txt
  --help            Show this help

Exit code: 0 when everything is equal, 1 when something differs, 2 for a mistake in the call
END
}

fail() {
    echo "compare.sh: $*" >&2
    exit 2
}

stages=
keep=
while [ $# -gt 0 ]; do
    case $1 in
        --stage)
            case ${2-} in
                tokens | ast | errors | ir) stages="$stages $2" ;;
                *) fail "--stage needs tokens, ast, errors or ir" ;;
            esac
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
[ $# -ge 2 ] || fail "two compilers are needed; see --help"
reference=$1
other=$2
shift 2
[ $# -gt 0 ] || set -- example frameworks selfhost
for path in "$@"; do [ -e "$path" ] || fail "no such file or folder: '$path'"; done
for compiler in "$reference" "$other"; do
    command -v "$compiler" >/dev/null || fail "cannot run '$compiler'"
done

if [ -n "$keep" ]; then
    mkdir -p "$keep" || exit 2
    work=$keep
else
    work=$(mktemp -d) || exit 2
    trap 'rm -rf "$work"' EXIT
    trap 'exit 2' HUP INT TERM
fi

# One program on each line: its path, and a name for the files with its output.
for path in "$@"; do
    if [ -d "$path" ]; then find "$path" -type f -name '*.dorothy' | sort; else echo "$path"; fi
done | sed 'h; s/[^A-Za-z0-9_.-]/_/g; x; G; s/\n/	/' >"$work/programs.txt"

# How to measure the time and the peak memory: the `time` of GNU and of macOS can do both, and
# the one in bash, which is the shell of Git Bash, only the time.
clock=none
if /usr/bin/time -o "$work/time" -f '%e %M' true 2>/dev/null; then
    clock=gnu
elif /usr/bin/time -l true >/dev/null 2>&1; then
    clock=macos
elif [ -n "${BASH_VERSION-}" ]; then
    clock=bash
    TIMEFORMAT=%R
fi

# run <compiler> <output>: compiles $program up to $stage. Writes <output>.out and <output>.err,
# and sets $code, $seconds and $memory (in KB); the last two are '-' when they are not known.
run() {
    compiler=$1
    output=$2
    case $stage in
        tokens) set -- --emit-tokens "$program" ;;
        ast) set -- --emit-ast "$program" ;;
        # Without the verifier, and without the checks that depend on what it proves.
        *) set -- --no-verify --no-contracts --emit-llvm "$program" ;;
    esac
    seconds=- memory=-
    case $clock in
        gnu)
            /usr/bin/time -o "$work/time" -f '%e %M' "$compiler" "$@" >"$output.out" 2>"$output.err" </dev/null
            code=$?
            # After a failure, a line with the exit code comes first.
            while read -r first second; do seconds=$first memory=$second; done <"$work/time"
            ;;
        macos)
            # It writes to the standard error, so that of the compiler is redirected inside.
            output=$output /usr/bin/time -l sh -c 'exec "$0" "$@" 2>"$output.err"' "$compiler" "$@" \
                >"$output.out" 2>"$work/time" </dev/null
            code=$?
            read -r seconds memory <<END
$(awk '$2 == "real" { s = $1 } /maximum resident set size/ { m = int($1 / 1024) } END { print s, m }' "$work/time")
END
            ;;
        bash)
            { time "$compiler" "$@" >"$output.out" 2>"$output.err" </dev/null; } 2>"$work/time"
            code=$?
            read -r seconds <"$work/time"
            ;;
        *)
            "$compiler" "$@" >"$output.out" 2>"$output.err" </dev/null
            code=$?
            ;;
    esac
}

# Most files with errors are empty, and starting `cmp` takes long on Windows.
same() {
    { [ ! -s "$1" ] && [ ! -s "$2" ]; } || cmp -s "$1" "$2"
}

# first_difference <file> <file>: the first line that differs, in both.
first_difference() {
    awk 'BEGIN {
        do {
            line++
            more_a = (getline a <ARGV[1]) > 0
            more_b = (getline b <ARGV[2]) > 0
        } while (more_a && more_b && (a "") == (b ""))
        if (!more_a && !more_b) {
            print "  only line breaks differ"
            exit
        }
        print "  line " line
        print "    reference: " (more_a ? a : "(no more lines)")
        print "    other:     " (more_b ? b : "(no more lines)")
    }' "$1" "$2"
}

# differs <what>: reports a difference in $program. Only the first one names the program.
differs() {
    [ "$equal" = no ] || echo "DIFFERENT: $stage $program"
    equal=no
    echo "  $1"
}

# Both compilers must know the stage. Otherwise two equal errors would count as equal output.
program=$work/probe.dorothy
echo 'func main() -> int { return 0; }' >"$program"
[ -n "$stages" ] || stages='tokens ast ir'
for stage in $stages; do
    for compiler in "$reference" "$other"; do
        run "$compiler" "$work/probe"
        if [ "$code" -ne 0 ] || { [ "$stage" != errors ] && [ ! -s "$work/probe.out" ]; }; then
            echo "compare.sh: '$compiler' cannot do the stage '$stage' (exit code $code)" >&2
            head -n 5 "$work/probe.err" >&2
            exit 2
        fi
    done
done
rm -f "$work"/probe.*

result=0
tab='	'
echo "stage${tab}program${tab}reference seconds${tab}reference KB${tab}other seconds${tab}other KB" >"$work/times.txt"
for stage in $stages; do
    mkdir -p "$work/$stage" || exit 2
    count=0
    different=0
    while IFS=$tab read -r program name; do
        case $stage:$program in
            tokens:*) ;;
            *.spec.dorothy) continue ;;
        esac
        count=$((count + 1))
        equal=yes
        a=$work/$stage/$name.reference
        b=$work/$stage/$name.other
        run "$reference" "$a"
        code_a=$code
        times="$seconds$tab$memory"
        run "$other" "$b"
        echo "$stage$tab$program$tab$times$tab$seconds$tab$memory" >>"$work/times.txt"

        if [ "$code_a" -ne "$code" ]; then
            differs "exit code: reference $code_a, other $code"
        elif [ "$code" -gt 1 ]; then
            differs "exit code: both $code, so both crashed"
        fi
        if ! same "$a.err" "$b.err"; then
            differs 'standard error:'
            first_difference "$a.err" "$b.err"
        fi
        if [ "$stage" != errors ] && ! same "$a.out" "$b.out"; then
            differs 'standard output:'
            first_difference "$a.out" "$b.out"
        fi
        [ "$equal" = yes ] || different=$((different + 1))
    done <"$work/programs.txt"
    [ "$count" -gt 0 ] || fail "no programs for the stage '$stage'"
    [ "$different" -eq 0 ] || result=1

    awk -F '\t' -v stage="$stage" -v count="$count" -v different="$different" '
        $1 == stage {
            for (i = 3; i <= 6; i++) if ($i == "-") missing[i] = 1
            time_a += $3; time_b += $5
            if ($4 + 0 > peak_a) peak_a = $4 + 0
            if ($6 + 0 > peak_b) peak_b = $6 + 0
        }
        function usage(time, peak, no_time, no_peak) {
            return (no_time ? "time not measured" : sprintf("%.2f s", time)) ", " \
                   (no_peak ? "memory not measured" : sprintf("%.1f MB", peak / 1024))
        }
        END {
            printf "%s: %d program%s, %d different\n", stage, count, (count == 1 ? "" : "s"), different
            print "  reference: " usage(time_a, peak_a, missing[3], missing[4])
            print "  other:     " usage(time_b, peak_b, missing[5], missing[6])
        }' "$work/times.txt"
done
rm -f "$work/time" "$work/programs.txt"
exit $result
