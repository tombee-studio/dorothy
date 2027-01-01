#!/bin/sh
# Checks the command line of the compiler: help, version, argument errors, and that the
# valid calls still work. Run from the repository root:
#   sh tests/cli_test.sh dist/dorothy
# For a build with DOROTHY_VERSION set, give that version as a second argument.
dorothy=${1:-dist/dorothy}
version=${2:-dev}
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
passed=0
failed=0

# expect <exit code> <text in stdout> <text in stderr> <arguments>...
# An empty text means that nothing may be written there.
expect() {
    want=$1 out=$2 err=$3
    shift 3
    "$dorothy" "$@" >"$tmp/out" 2>"$tmp/err" </dev/null
    code=$?
    if [ "$code" -eq "$want" ] && has "$tmp/out" "$out" && has "$tmp/err" "$err"; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: dorothy $*"
        echo "  exit code $code, expected $want"
        echo "  stdout (expected: '$out'):" && head -n 5 "$tmp/out"
        echo "  stderr (expected: '$err'):" && head -n 5 "$tmp/err"
    fi
}

has() {
    if [ -z "$2" ]; then [ ! -s "$1" ]; else grep -qF -e "$2" "$1"; fi
}

echo 'func main() { return 7; }' >"$tmp/a.dorothy"
echo 'func main() { return 0; }' >"$tmp/b.dorothy"
echo 'func main() { let a_b = 1; return a_b; }' >"$tmp/style.dorothy"
mkdir -p "$tmp/strict/.dorothy"
cp "$tmp/style.dorothy" "$tmp/strict/"
echo '{"lint": {"rules": {"naming": "error"}}}' >"$tmp/strict/.dorothy/settings.json"
echo 'example "one" { expect 1; }' >"$tmp/example.dorothy"
echo 'spec struct S { var n: int; } spec struct T { var n: int; }' >"$tmp/s.spec.dorothy"
echo 'import "s.spec.dorothy"; func main() { return 0; }' >"$tmp/s.dorothy"
echo 'spec flow F { initial A; A -> B; terminal B; }' >"$tmp/flow.spec.dorothy"
echo 'import "flow.spec.dorothy"; func main() { return 0; }' >"$tmp/flow.dorothy"
echo 'spec relation R { S 1 -> 0..1 T; } spec struct S { var t: T?; } spec struct T { var n: int; }' >"$tmp/relation.spec.dorothy"
echo 'import "relation.spec.dorothy"; func main() { return 0; }' >"$tmp/relation.dorothy"
a=$tmp/a.dorothy
b=$tmp/b.dorothy
style=$tmp/style.dorothy
s=$tmp/s.dorothy

# Help
for option in --help -h; do
    for text in 'Usage:' '--help' '--version' '--emit-llvm' '--target' '--no-contracts' \
                'dorothy check' '--json' 'dorothy lint' 'dorothy graph' '--focus' '--flow' '--relation'; do
        expect 0 "$text" '' $option
    done
    expect 0 'Usage:' '' "$a" $option
    expect 0 'Usage:' '' check $option
    expect 0 'Usage:' '' graph $option
    expect 0 'Usage:' '' lint $option
done

# Version
for option in --version -v; do
    expect 0 "dorothy $version" '' $option
    expect 0 "dorothy $version" '' "$a" $option
    expect 0 "dorothy $version" '' check $option
    expect 0 "dorothy $version" '' graph $option
    expect 0 "dorothy $version" '' lint $option
done

# Unknown options
expect 1 '' "unknown option '--unknown'" --unknown "$a"
expect 1 '' "unknown option '-x'" -x "$a"
expect 1 '' "unknown option '-x'" "$a" -x
expect 1 '' "unknown option '--json'" --json "$a"
expect 1 '' "unknown option '-x' for check" check -x "$a"
expect 1 '' "unknown option '-t' for check" check -t linux "$a"
expect 1 '' "unknown option '--no-contracts' for check" check --no-contracts "$a"
expect 1 '' "unknown option '-x' for graph" graph -x "$s"
expect 1 '' "unknown option '--json' for graph" graph --json "$s"
expect 1 '' "unknown option '-x' for lint" lint -x "$a"

# No input file
expect 1 '' 'no input file'
expect 1 '' 'no input file' --emit-llvm
expect 1 '' 'no input file' -t linux
expect 1 '' 'check requires a file' check
expect 1 '' 'check requires a file' check --json
expect 1 '' 'graph requires a file' graph
expect 1 '' 'lint requires a file' lint
expect 1 '' 'lint requires a file' lint --json
expect 1 '' 'graph requires a file' graph --focus S

# More than one input file
expect 1 '' 'more than one input file' "$a" "$b"
expect 1 '' 'more than one input file' "$a" --emit-llvm "$b"
expect 1 '' 'more than one input file' check "$a" "$b"
expect 1 '' 'more than one input file' graph "$s" "$b"
expect 1 '' 'more than one input file' lint "$a" "$b"

# Options without a valid value
expect 1 '' '--target requires an argument' "$a" --target
expect 1 '' '--target requires an argument' "$a" -t
expect 1 '' "unknown target 'amiga'" --target amiga "$a"
expect 1 '' '--focus requires the name' graph "$s" --focus
expect 1 '' '--flow requires the name' graph "$s" --flow
expect 1 '' '--flow can only be used once' graph --flow F --flow F "$tmp/flow.dorothy"
expect 1 '' 'cannot be used together' graph --flow F --focus S "$s"
expect 1 '' "'X' is not a flow" graph --flow X "$tmp/flow.dorothy"
expect 1 '' '--relation requires the name' graph "$s" --relation
expect 1 '' '--relation can only be used once' graph --relation R --relation R "$tmp/relation.dorothy"
expect 1 '' 'cannot be used together' graph --relation R --focus S "$tmp/relation.dorothy"
expect 1 '' 'cannot be used together' graph --relation R --flow F "$tmp/relation.dorothy"
expect 1 '' "'X' is not a relation" graph --relation X "$tmp/relation.dorothy"

# A missing operand is the same error in every mode, not a crash
for op in '==' '!=' '<' '>' '<=' '>=' '+' '-' '*' '/' '%' '==>'; do
    echo "func main() -> int { var a: int = 3; return a $op ; }" >"$tmp/operand.dorothy"
    # '==>' is '==' and then a '>' without operands
    text="expected an expression on both sides of '${op#==>}"
    expect 1 "$text" '1 error' check "$tmp/operand.dorothy"
    expect 1 '' "$text" "$tmp/operand.dorothy"
    expect 1 '' "$text" --emit-llvm "$tmp/operand.dorothy"
done

# Valid calls
expect 7 '' '' "$a"
expect 7 '' '' --no-contracts "$a"
expect 0 'define' '' --emit-llvm "$a"
expect 0 'define' '' "$a" --emit-llvm --no-contracts
expect 0 'flowchart' '' graph "$s"
expect 0 'flowchart' '' graph --focus S "$s" --focus T
expect 0 'stateDiagram-v2' '' graph --flow F "$tmp/flow.dorothy"
expect 0 'flow.unused' '0 errors' check "$tmp/flow.dorothy"
expect 0 'erDiagram' '' graph --relation R "$tmp/relation.dorothy"

expect 0 '' '0 errors, 0 warnings' lint "$a"
expect 0 'style.dorothy:1:19: warning[lint.naming]:' '0 errors, 1 warning' lint "$style"
expect 0 '{"code":"lint.naming","severity":"warning",' '' lint --json "$style"
expect 1 'style.dorothy:1:19: error[lint.naming]:' '1 error, 0 warnings' lint "$tmp/strict/style.dorothy"
expect 1 '{"code":"lint.naming","severity":"error",' '1 error' lint --json "$tmp/strict/style.dorothy"
expect 1 'error[compile]: file not found' '1 error' lint "$tmp/missing.dorothy"

# Valid calls that also need clang
if command -v clang >/dev/null 2>&1; then
    expect 0 '' '1 of 1 example passed' check "$tmp/example.dorothy"
    expect 0 '' '' check --json "$tmp/example.dorothy"
    expect 0 '' '' check "$tmp/example.dorothy" --json
else
    echo 'clang not found: skipped dorothy check'
fi

echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ]
