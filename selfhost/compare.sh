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
                      code-facts
                               what the code of each program does, for the checks of its specs
                      ir       the same as errors with the LLVM IR
                      contracts
                               the same as ir with the checks of contracts at run time
                      c-functions
                               the functions of each C header that the programs import, for
                               this computer and for each target of -t; needs clang
                      conditions
                               what the verifier asks the prover
                      summary  how many clauses are proved, and the errors and warnings of that
                      verify   the LLVM IR of a normal build, which only checks at run time what
                               is not proved, and its errors and warnings
                      proofs   what the prover answers to the conditions of each program,
                               which are those of the reference; a file that does not end
                               with .dorothy holds the conditions themselves
                      smt      what Z3 would be asked about the same conditions; Z3 is not run
                      z3       the answers to the same conditions with the help of Z3
  --missing <regex> Count a program as unsupported if the reference reports errors or warnings that match
                    this extended regular expression and the other compiler reports only the rest
  --keep <folder>   Keep all output in this folder, and the time and peak memory of each
                    program in times.txt
  --help            Show this help

When the other compiler cannot do something yet, it ends with an error '... is not supported
yet'. Such a program counts as 'unsupported', and not as equal. If the reference finds a
mistake in it, the program and the mistake are shown.

Exit code: 0 when everything is equal, 1 when something differs, 2 for a mistake in the call, 3
when nothing differs but something is unsupported
END
}

fail() {
    echo "compare.sh: $*" >&2
    exit 2
}

stages=
missing=
keep=
while [ $# -gt 0 ]; do
    case $1 in
        --stage)
            case ${2-} in
                tokens | ast | errors | code-facts | ir | contracts | c-functions | conditions | summary | verify | proofs | smt | z3) stages="$stages $2" ;;
                *) fail "--stage needs tokens, ast, errors, code-facts, ir, contracts, c-functions, conditions, summary, verify, proofs, smt or z3" ;;
            esac
            shift 2 ;;
        --missing)
            [ -n "${2-}" ] || fail "--missing needs a regular expression"
            missing=$2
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

# Adds a name for the files with the output to each line, after a tab. No two lines have the same
# name, also where the file system does not distinguish 'a' and 'A'.
named() {
    awk '{
        name = $0
        gsub(/[^A-Za-z0-9_.-]/, "_", name)
        count = seen[tolower(name)]++
        print $0 "\t" name (count ? "." count : "")
    }'
}

# One program on each line: its path, and the name.
for path in "$@"; do
    if [ -d "$path" ]; then find "$path" -type f -name '*.dorothy' | sort; else echo "$path"; fi
done | named >"$work/programs.txt"
# The same for c-functions, where a "program" is a header and the option for the target.
case " $stages " in
    *' c-functions '*)
        while IFS='	' read -r path name; do cat "$path"; echo; done <"$work/programs.txt" |
            grep -o '^[^/]*import *"[^"]*[.]h"' | sed 's/.*import *"//; s/"$//' | sort -u |
            while read -r header; do
                for target in '' ' -t linux' ' -t win' ' -t macos'; do echo "$header$target"; done
            done | named >"$work/headers.txt" ;;
esac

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
        c-functions)
            case $program in
                *' -t '*) set -- --emit-c-functions -t "${program##* }" "${program% -t *}" ;;
                *) set -- --emit-c-functions "$program" ;;
            esac ;;
        code-facts) set -- --no-verify --no-contracts --emit-code-facts "$program" ;;
        conditions) set -- --emit-conditions "$program" ;;
        summary) set -- --emit-summary "$program" ;;
        verify) set -- --emit-llvm "$program" ;;
        proofs) set -- --prove-conditions "$conditions" ;;
        smt) set -- --emit-smt "$conditions" ;;
        z3) set -- --ask-z3 "$conditions" ;;
        # Every clause is checked at run time, because nothing is proved.
        contracts) set -- --no-verify --emit-llvm "$program" ;;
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

# is_unsupported: whether the last run ended because the compiler cannot do something yet.
is_unsupported() {
    [ "$code" -eq 1 ] || return 1
    case $(tail -n 1 "$output.err" | tr -d '\r') in *' is not supported yet') return 0 ;; esac
    return 1
}

# verifies_less: for the stage verify, whether the other compiler cannot prove something yet. Its build does
# not fail then, because that is the same as code that is too complex to follow.
verifies_less() {
    [ "$stage" = verify ] && ! { cmp -s "$a.out" "$b.out" && cmp -s "$a.err" "$b.err"; } || return 1
    stage=summary
    run "$other" "$work/less"
    is_unsupported
    less=$?
    stage=verify
    rm -f "$work/less.out" "$work/less.err"
    return $less
}

# lacks_only_missing: whether the output in $a.err and $b.err is the same without the lines of --missing.
lacks_only_missing() {
    grep -qE "$missing" "$a.err" || return 1
    grep -vE "$missing" "$a.err" | sed '1s/^error: //' >"$work/rest"
    sed '1s/^error: //' "$b.err" | cmp -s "$work/rest" -
}

# Both compilers must know the stage. Otherwise two equal errors would count as equal output.
echo 'func main() -> int { let n = 1; let p = &n; return 0; }' >"$work/probe.dorothy"
echo 'func main() -> int { var n: int = 3; if (n > 1) { n = n - 1; } return 9 / n; }' >"$work/probe_divide.dorothy"
printf 'condition\nagainst-le 1\n' >"$work/probe.txt"
conditions=$work/probe.txt
[ -n "$stages" ] || stages='tokens ast ir'
for stage in $stages; do
    program=$work/probe.dorothy
    [ "$stage" != c-functions ] || program=stdio.h
    [ "$stage" != conditions ] || program=$work/probe_divide.dorothy
    for compiler in "$reference" "$other"; do
        run "$compiler" "$work/probe"
        [ "$stage" != errors ] || ! is_unsupported || continue
        if [ "$code" -ne 0 ] || { [ "$stage" != errors ] && [ ! -s "$work/probe.out" ]; }; then
            echo "compare.sh: '$compiler' cannot do the stage '$stage' (exit code $code)" >&2
            head -n 5 "$work/probe.err" >&2
            exit 2
        fi
    done
done
rm -f "$work"/probe.* "$work"/probe_divide.*

result=0
tab='	'
echo "stage${tab}program${tab}reference seconds${tab}reference KB${tab}other seconds${tab}other KB" >"$work/times.txt"
for stage in $stages; do
    count=0
    different=0
    skipped=0
    unsupported=0
    list=$work/programs.txt what=program
    [ "$stage" != c-functions ] || list=$work/headers.txt what=header
    mkdir -p "$work/$stage/reference" "$work/$stage/other" || exit 2
    : >"$work/codes.txt"
    while IFS=$tab read -r program name; do
        case $stage:$program in
            tokens:*) ;;
            *.spec.dorothy) continue ;;
            proofs:*.dorothy | smt:*.dorothy | z3:*.dorothy)
                # Most files of a folder are only imported, or have an error, and give none.
                conditions=$work/conditions.txt
                "$reference" --emit-conditions "$program" >"$conditions" 2>/dev/null </dev/null
                [ -s "$conditions" ] || continue ;;
            proofs:* | smt:* | z3:*) conditions=$program ;;
        esac
        run "$reference" "$work/$stage/reference/$name"
        code_a=$code
        times="$seconds$tab$memory"
        run "$other" "$work/$stage/other/$name"
        echo "$stage$tab$program$tab$times$tab$seconds$tab$memory" >>"$work/times.txt"
        ! is_unsupported || code=unsupported
        a=$work/$stage/reference/$name
        b=$work/$stage/other/$name
        code_b=$code
        if verifies_less; then code=unsupported; else code=$code_b; fi
        # A mistake that the other compiler does not look for yet.
        if [ -n "$missing" ] && [ "$code" != unsupported ] && lacks_only_missing; then code=unsupported; fi
        echo "$code_a$tab$code$tab$name$tab$program" >>"$work/codes.txt"
    done <"$list"

    # One call for all files, because starting a program for each of them takes long on Windows.
    # The names have no spaces: " a.out b.err ".
    unequal=" $(cd "$work/$stage" && diff -rq reference other | sed 's/ differ$//; s/.*[/]//' | tr '\n' ' ') "
    while IFS=$tab read -r code_a code name program; do
        count=$((count + 1))
        equal=yes
        a=$work/$stage/reference/$name
        b=$work/$stage/other/$name
        if [ "$code" = unsupported ]; then
            unsupported=$((unsupported + 1))
            [ "$code_a" -eq 0 ] || { echo "UNSUPPORTED: $stage $program" && sed 's/^/  reference: /' "$a.err"; }
            continue
        fi
        if [ "$code_a" -ne "$code" ]; then
            differs "exit code: reference $code_a, other $code"
        elif [ "$code" -gt 1 ]; then
            differs "exit code: both $code, so both crashed"
        fi
        case $unequal in
            *" $name.err "*)
                differs 'standard error:'
                first_difference "$a.err" "$b.err" ;;
        esac
        case $stage:$unequal in
            errors:*) ;;
            *" $name.out "*)
                differs 'standard output:'
                first_difference "$a.out" "$b.out" ;;
        esac
        if [ "$equal" = no ]; then
            different=$((different + 1))
        elif [ "$stage" = c-functions ] && [ ! -s "$a.out" ]; then
            skipped=$((skipped + 1))
            echo "SKIPPED: $stage $program: clang found no functions, so the header may be missing"
        fi
    done <"$work/codes.txt"
    [ "$count" -gt 0 ] || fail "no ${what}s for the stage '$stage'"
    [ "$unsupported" -eq 0 ] || [ "$result" -ne 0 ] || result=3
    [ "$different" -eq 0 ] || result=1

    awk -F '\t' -v stage="$stage" -v count="$count" -v different="$different" -v skipped="$skipped" \
        -v unsupported="$unsupported" -v what="$what" '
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
            printf "%s: %d %s%s, %d different%s%s\n", stage, count, what, (count == 1 ? "" : "s"), different, \
                   (skipped ? ", " skipped " skipped" : ""), (unsupported ? ", " unsupported " unsupported" : "")
            print "  reference: " usage(time_a, peak_a, missing[3], missing[4])
            print "  other:     " usage(time_b, peak_b, missing[5], missing[6])
        }' "$work/times.txt"
done
rm -f "$work/time" "$work/rest" "$work/codes.txt" "$work/conditions.txt" "$work/programs.txt" "$work/headers.txt"
exit $result
