#!/bin/sh
# Checks the command line of the compiler: help, version, argument errors, and that the
# valid calls still work. Run from the repository root:
#   sh tests/cli_test.sh dist/dorothy
# For a build with DOROTHY_VERSION set, give that version as a second argument.
#
# The version in Dorothy (selfhost/) cannot prove everything yet: see #324. A test that fails with its error '... is not
# supported yet' counts as unsupported, and when there is no other failure, the exit code is 3.
. tests/shard.sh
only_in_shard 0
dorothy=${1:-dist/dorothy}
version=${2:-dev}
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
passed=0
failed=0
unsupported=0

# Whether the files have the error of something that the compiler cannot do yet. Counts the test then.
is_unsupported() {
    grep -q 'is not supported yet' "$@" 2>/dev/null || return 1
    unsupported=$((unsupported + 1))
}

# expect <exit code> <text in stdout> <text in stderr> <arguments>...
# An empty text means that nothing may be written there.
expect() {
    want=$1 out=$2 err=$3
    shift 3
    "$dorothy" "$@" >"$tmp/out" 2>"$tmp/err" </dev/null
    code=$?
    if [ "$code" -eq "$want" ] && has "$tmp/out" "$out" && has "$tmp/err" "$err"; then
        passed=$((passed + 1))
    elif ! is_unsupported "$tmp/out" "$tmp/err"; then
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
echo 'func main() -> int { return missing; }' >"$tmp/variable.dorothy"
echo 'func main() -> int { return missing(); }' >"$tmp/function.dorothy"
echo 'func main() -> int { while (1) { break; } return 0; }' >"$tmp/break.dorothy"
echo 'import "stdio.h"; func main() -> int { return missing(); }' >"$tmp/header.dorothy"
echo 'func main() -> int { let n: int = 1; n = 2; return n; }' >"$tmp/constant.dorothy"
mkdir "$tmp/later"
echo 'spec func first() -> int;' >"$tmp/later/first.spec.dorothy"
echo 'import "first.spec.dorothy"; func first() -> int { return second() + 1; }' >"$tmp/later/first.dorothy"
echo 'spec func second() -> int;' >"$tmp/later/main.spec.dorothy"
echo 'import "first.dorothy"; import "main.spec.dorothy"; func main() -> int { return first(); } func second() -> int { return 4; }' >"$tmp/later/main.dorothy"
echo 'func main() -> int { let s: string = "abc; return 0; }' >"$tmp/text.dorothy"
printf '%s' 'func main() -> int { let s: string = "abc\' >"$tmp/backslash.dorothy"
echo "func main() -> int { let c: char = 'ab'; return 0; }" >"$tmp/character.dorothy"
echo 'func main() -> int { let a: int[2] = {1, 2}; a[0] = 3; return a[0]; }' >"$tmp/elements.dorothy"
printf 'func main() -> int { var n: int = 2;\nif (1 = n) { n = 3; } return n; }\n' >"$tmp/target.dorothy"
printf 'func main() -> int { let a = [1];\nif (a == 1) { return 1; } return 0; }\n' >"$tmp/compared.dorothy"
a=$tmp/a.dorothy
b=$tmp/b.dorothy
style=$tmp/style.dorothy
s=$tmp/s.dorothy

# Help
for option in --help -h; do
    for text in 'Usage:' '--help' '--version' '--emit-llvm' '--target' '--no-contracts' '--no-verify' \
                'dorothy check' '--json' '--strict' '--stats' 'dorothy lint' 'dorothy graph' '--focus' '--flow' '--relation' 'DOROTHY_Z3'; do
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
expect 1 '' "unknown option '--no-verify' for check" check --no-verify "$a"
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

# An assignment to a constant
for call in '' --emit-llvm; do
    expect 1 '' "constant.dorothy:1:38: error[constant.assign]: cannot assign to constant 'n'" $call "$tmp/constant.dorothy"
    expect 1 '' "elements.dorothy:1:46: error[constant.assign]: cannot assign to a part of constant 'a'" $call "$tmp/elements.dorothy"
done
expect 1 'elements.dorothy:1:46: error[constant.assign]' '1 error' check "$tmp/elements.dorothy"
for call in '' --emit-llvm; do
    expect 1 '' "target.dorothy:2:1: error[assign.target]: only a variable" $call "$tmp/target.dorothy"
done
expect 1 'target.dorothy:2:1: error[assign.target]: only a variable' '1 error' check "$tmp/target.dorothy"
expect 1 '' 'compared.dorothy:2:1: error[operand.type]: a dynamic array cannot be compared' "$tmp/compared.dorothy"
expect 1 'compared.dorothy:2:1: error[operand.type]: a dynamic array cannot be compared' '1 error' check "$tmp/compared.dorothy"
expect 1 'constant.dorothy:1:38: error[constant.assign]' '1 error' check "$tmp/constant.dorothy"

# The methods of an array
for call in 'push():takes 1 argument, not 0' 'push(1, 2):takes 1 argument, not 2' 'remove():takes 1 argument, not 0' \
            'remove(1, 2):takes 1 argument, not 2' 'size(5):takes no arguments, not 1' 'length(5):takes no arguments, not 1' \
            "pop():an array has no method 'pop'"; do
    echo "func main() -> int { let a: int[] = [1]; a.${call%%:*}; return 0; }" >"$tmp/method.dorothy"
    expect 1 'method.dorothy:1:44: error[array.method]: ' '1 error' check "$tmp/method.dorothy"
    expect 1 "${call#*:}" '1 error' check "$tmp/method.dorothy"
    expect 1 '' "method.dorothy:1:44: error[array.method]" --emit-llvm "$tmp/method.dorothy"
done
echo 'func main() -> int { let a: int[] = [1]; a.push(2); a.remove(1); return a.size() + a.length() + a.length; }' >"$tmp/method.dorothy"
expect 0 '' '0 errors' check "$tmp/method.dorothy"

# A number that does not fit
echo 'func main() -> int { let n = [1]; n.push(5000000000); return 0; }' >"$tmp/range.dorothy"
message='range.dorothy:1:35: error[integer.range]: 5000000000 cannot be used as array element, because an int holds'
expect 1 "$message" '1 error' check "$tmp/range.dorothy"
expect 1 '' "$message" --emit-llvm "$tmp/range.dorothy"
expect 1 '' "$message" "$tmp/range.dorothy"
echo 'func main() -> int { let n = 4294967301; let x: int = n; return x; }' >"$tmp/range.dorothy"
expect 0 '' '0 errors' check "$tmp/range.dorothy"
expect 5 '' '' "$tmp/range.dorothy"

# A function that returns a pointer to a function, declared without a typedef like signal() on macOS.
# 15 is SIGTERM, and 1 is SIG_IGN.
if command -v clang >/dev/null 2>&1; then
    mkdir "$tmp/pointers"
    echo 'void (*signal(int number, void (*handler)(int)))(int);' >"$tmp/pointers/own.h"
    echo 'import "./own.h"; func main() -> int { signal(15, 1); let before: long = signal(15, 0); return before + 4; }' >"$tmp/pointers/a.dorothy"
    echo 'import "./own.h"; func main() -> int { signal(15); return 0; }' >"$tmp/pointers/b.dorothy"
    case $dorothy in /* | ?:*) ;; *) dorothy=$(pwd)/$dorothy ;; esac
    back=$(pwd)
    cd "$tmp/pointers" || exit 1
    expect 0 '' '0 errors' check a.dorothy
    expect 0 '@signal(i32' '' --emit-llvm a.dorothy
    clang -Wno-override-module -x ir "$tmp/out" -o a.exe 2>"$tmp/log" && ./a.exe
    code=$?
    if [ $code -eq 5 ]; then passed=$((passed + 1)); elif ! is_unsupported "$tmp/err"; then
        failed=$((failed + 1)); echo "FAILED: calling signal() gives $code"; head -n 5 "$tmp/log"
    fi
    expect 1 "error[argument.count]: the C function 'signal' takes 2 arguments, not 1" '1 error' check b.dorothy
    cd "$back" || exit 1
fi

# A string is added to and compared with text only
while IFS='|' read -r code message; do
    printf 'import "stdlib.h";\nfunc main() -> int { let s: string = "abc"; var t: string = "a"; let n: int = 5;\n%s\nreturn 0; }\n' "$code" >"$tmp/operand.dorothy"
    expect 1 "operand.dorothy:3:1: error[operand.type]: $message" '1 error' check "$tmp/operand.dorothy"
    expect 1 '' "operand.dorothy:3:1: error[operand.type]: $message" --emit-llvm "$tmp/operand.dorothy"
    expect 1 '' "operand.dorothy:3:1: error[operand.type]: $message" "$tmp/operand.dorothy"
done <<'END'
t = s + 65;|an integer cannot be added to a string
t = n + "a";|an integer cannot be added to a string
t = t + s[1];|an integer cannot be added to a string
if (s == n) { t = s; }|an integer cannot be compared with a string
if (s) { t = s; }|a string cannot be used as a condition
var m: int = s;|a string cannot be used as variable 'm', which is a number
END
echo 'import "stdlib.h"; func main() -> int { var b: char[4] = "abc"; let s: string = "" + b + getenv("A"); if (s == b) { return 1; } return 2; }' >"$tmp/operand.dorothy"
expect 0 '' '0 errors' check "$tmp/operand.dorothy"
expect 0 '@_dorothy_str_concat' '' --emit-llvm "$tmp/operand.dorothy"

# The VM calls a function that is declared later, also in the file that imports the caller
expect 5 '' '' "$tmp/later/main.dorothy"

# A literal that is not closed
for file in text backslash; do
    message="no closing '\"'"
    expect 1 '' "$file.dorothy:1:38: this string literal has $message" "$tmp/$file.dorothy"
    expect 1 "$file.dorothy:1:38: error" '1 error' check "$tmp/$file.dorothy"
    expect 1 '"location":"' '1 error' check --json "$tmp/$file.dorothy"
    expect 1 "$file.dorothy:1:38\"" '1 error' lint --json "$tmp/$file.dorothy"
done
expect 1 '' 'character.dorothy:1:36: a character literal must be' "$tmp/character.dorothy"
expect 1 'character.dorothy:1:36"' '1 error' check --json "$tmp/character.dorothy"
expect 1 'character.dorothy:1:36"' '1 error' lint --json "$tmp/character.dorothy"

# A program that ends too early or misses a part, and symbols and numbers that do not exist
mistake() { # <position> <message> <program>
    printf '%s' "$3" >"$tmp/mistake.dorothy"
    expect 1 '' "mistake.dorothy:$1: $2" --emit-llvm "$tmp/mistake.dorothy"
    expect 1 "mistake.dorothy:$1: error[compile]: $2" '1 error' check "$tmp/mistake.dorothy"
}
mistake 1:31 'position: 10' 'func main() -> int { return 0;'
mistake 1:19 'expected function body' 'func main() -> int'
mistake 1:48 'expected a statement' 'func main() -> int { if (0) { return 1; } else }'
mistake 1:25 "expected '(' at 8" 'func main() -> int { if 1 { return 1; } return 0; }'
mistake 1:31 'undefined token: ^' 'func main() -> int { return 1 ^ 2; }'
mistake 1:29 'undefined token: `' 'func main() -> int { return `1`; }'
mistake 1:29 'undefined token: \' 'func main() -> int { return \1; }'
zeros=$(printf '%0330d' 0)
for number in "1$zeros.0" "0.${zeros}1"; do
    mistake 1:38 "real number literal does not fit in a double: $number" "func main() -> int { let x: double = $number; return 0; }"
done

# Array indices and divisors are warnings, unless the settings say otherwise
mkdir -p "$tmp/verify/.dorothy"
echo 'func main() -> int { let a: int[] = [1]; if (a.length > 5) { return a[9] / 0; } return 0; }' >"$tmp/verify.dorothy"
echo 'func main() -> int { let a: int[] = [1]; if (a.length == 1) { return 0; } return a[1]; }' >"$tmp/verify/fine.dorothy"
echo 'func main() -> int { let a: int[] = [1]; if (a[0] == 1) { return 0; } return a[1]; }' >"$tmp/verify/element.dorothy"
echo 'import "stdlib.h"; func main() -> int { let a: int[] = [1]; return a[abs(0)]; }' >"$tmp/verify/index.dorothy"
cp "$tmp/verify/index.dorothy" "$tmp/index.dorothy"
echo '{"verify": {"rules": {"array.unproved": "error"}}}' >"$tmp/verify/.dorothy/settings.json"
expect 0 'define' '' --emit-llvm "$tmp/verify.dorothy"
expect 0 'define' '' --emit-llvm "$tmp/verify/fine.dorothy"
expect 0 'define' '' --emit-llvm "$tmp/verify/element.dorothy"
expect 0 'define' 'warning[array.unproved]' --emit-llvm "$tmp/index.dorothy"
expect 0 'warning[array.unproved]' '0 errors' check "$tmp/index.dorothy"
expect 1 '' 'error[array.unproved]' --emit-llvm "$tmp/verify/index.dorothy"
expect 1 'error[array.unproved]' '1 error' check "$tmp/verify/index.dorothy"
echo '{"verify": {"rules": {"array.bound": "error"}}}' >"$tmp/verify/.dorothy/settings.json"
expect 1 "has no key 'array.bound'" '1 error' check "$tmp/verify/index.dorothy"

# A contract that is not proved is an error in Strict Contracts mode
echo 'spec func f(a: int[]) -> int { requires a.length > 0; ensures result > 0; }' >"$tmp/unproved.spec.dorothy"
echo 'import "unproved.spec.dorothy"; func f(a: int[]) -> int { return a[0]; } func main() -> int { return f([0]); }' >"$tmp/unproved.dorothy"
cp "$tmp/unproved.dorothy" "$tmp/unproved.spec.dorothy" "$tmp/verify/"
echo '{"verify": {"strict": true}}' >"$tmp/verify/.dorothy/settings.json"
expect 0 'warning[contract.unproved]' '0 errors' check "$tmp/unproved.dorothy"
expect 1 'error[contract.unproved]' '1 error' check --strict "$tmp/unproved.dorothy"
before=${DOROTHY_Z3-}
export DOROTHY_Z3=off
expect 0 'warning[contract.unproved]' 'Z3 is turned off by DOROTHY_Z3' check "$tmp/unproved.dorothy"
export DOROTHY_Z3="$tmp/nothing"
expect 0 'warning[contract.unproved]' 'cannot be used: it is not a program' check "$tmp/unproved.dorothy"
export DOROTHY_Z3="$before"
expect 1 '{"code":"contract.unproved","severity":"error",' '1 error' check "$tmp/unproved.dorothy" --strict --json
expect 1 'error[contract.unproved]' '1 error' check "$tmp/verify/unproved.dorothy"
expect 1 '' 'error[contract.unproved]' --emit-llvm "$tmp/verify/unproved.dorothy"
expect 0 'define' 'warning[contract.unproved]' --emit-llvm "$tmp/unproved.dorothy"
expect 1 '' "unknown option '--strict'" --strict "$a"

# --no-verify proves nothing, and leaves the contracts to the running program
echo 'import "broken.spec.dorothy"; func f(n: int) -> int { return n; } func main() -> int { var xs: int[2] = {1, 2}; var i: int = 5; if (f(0) == 1) { return xs[i]; } return 3; }' >"$tmp/broken.dorothy"
echo 'spec func f(n: int) -> int { ensures result > 0; }' >"$tmp/broken.spec.dorothy"
expect 1 '' 'error[contract.ensures]' --emit-llvm "$tmp/broken.dorothy"
expect 0 'define' '' --emit-llvm --no-verify "$tmp/broken.dorothy"
expect 1 '' "'result > 0' does not hold" --no-verify "$tmp/broken.dorothy"
expect 3 '' '' --no-verify --no-contracts "$tmp/broken.dorothy"
expect 0 'define' '' --emit-llvm --no-verify "$tmp/verify/unproved.dorothy"
echo 'func f() -> int { return 1; } func main() -> int { return f(); }' >"$tmp/nospec.dorothy"
expect 1 '' 'error[spec.required]' --no-verify "$tmp/nospec.dorothy"

# The proved share of the contracts comes last
expect 0 '' 'contracts: none' check "$a"
expect 0 'warning[contract.unproved]' 'contracts: 1 proved, 1 unproved, 0 may overflow, 0 violated (50% proved); 0 of 1 function without a contract' check "$tmp/unproved.dorothy"
expect 0 'f: 1 proved, 1 unproved, 0 may overflow, 0 violated (50% proved)' '0 errors' check --stats "$tmp/unproved.dorothy"
expect 0 '"contracts":{"proved":1,"unproved":1,"overflow":0,"violated":0,"percent":50,' '' check --json "$tmp/unproved.dorothy"
expect 1 '' "unknown option '--stats'" --stats "$a"

# A missing operand is the same error in every mode, not a crash
for op in '==' '!=' '<' '>' '<=' '>=' '+' '-' '*' '/' '%' '==>'; do
    echo "func main() -> int { var a: int = 3; return a $op ; }" >"$tmp/operand.dorothy"
    text="expected an expression on both sides of '$op'"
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

# Undefined names are ordinary errors in every mode
for error in "variable:1:29: error[undefined.variable]: undefined variable 'missing'" \
             "function:1:29: error[undefined.function]: undefined function 'missing'" \
             "break:1:34: error[unsupported.statement]: 'break' is not supported"; do
    file=${error%%:*}.dorothy
    expect 1 "$file:${error#*:}" '1 error' check "$tmp/$file"
    expect 1 "$file:1:" '1 error' check --json "$tmp/$file"
    expect 1 '' "$file:${error#*:}" "$tmp/$file"
    expect 1 '' "$file:${error#*:}" --emit-llvm "$tmp/$file"
done
# A header is read with clang. Without it, the VM finds this when it generates code: it has no C functions
if command -v clang >/dev/null 2>&1; then
    header="header.dorothy:1:47: error[undefined.function]: undefined function 'missing'"
    expect 1 "$header" '1 error' check "$tmp/header.dorothy"
    for call in '' --emit-llvm; do expect 1 '' "$header" $call "$tmp/header.dorothy"; done
    # Other systems may not have the headers of Linux, and then nothing is known about them
    [ "$(uname -s)" != Linux ] || expect 1 '' "$header" -t linux "$tmp/header.dorothy"
else
    expect 1 '' 'header.dorothy:1:47: undefined function: missing' "$tmp/header.dorothy"
fi

# Valid calls that also need clang
if command -v clang >/dev/null 2>&1; then
    expect 0 '' '1 of 1 example passed' check "$tmp/example.dorothy"
    expect 0 '{"code":"contract.summary","severity":"info",' '' check --json "$tmp/example.dorothy"
    expect 0 '{"code":"contract.summary","severity":"info",' '' check "$tmp/example.dorothy" --json
    # Functions of the program with the names of C functions. The contract checks use write and snprintf.
    # The contract is about the result of a C function, so it stays open with and without Z3.
    echo 'spec func abs(n: int) -> int; spec func write(n: int) -> long { ensures result < 10; }' >"$tmp/same.spec.dorothy"
    echo 'import "stdlib.h"; import "same.spec.dorothy"; func abs(n: int) -> int { return n; } func write(n: int) -> long { return labs(n); } example "one" { expect abs(-3) == -3; expect write(3) == 3; }' >"$tmp/same.dorothy"
    echo 'import "same.dorothy"; example "two" { expect write(10) == 10; }' >"$tmp/broken.dorothy"
    expect 0 'contract.unproved' '1 of 1 example passed' check "$tmp/same.dorothy"
    expect 1 "'result < 10' of write does not hold" '1 error' check "$tmp/broken.dorothy"
    # Two calls that return strings are compared and added by their text
    echo 'spec func same(text: string) -> string;' >"$tmp/result.spec.dorothy"
    echo 'import "result.spec.dorothy"; func same(text: string) -> string { return text + ""; } example "text" { expect same("x") == same("x"); expect same("x") < same("y"); expect same("x") + same("y") == "xy"; }' >"$tmp/result.dorothy"
    expect 0 '' '1 of 1 example passed' check "$tmp/result.dorothy"
else
    echo 'clang not found: skipped dorothy check'
fi

# Libraries that -t links. Stand-ins for the linkers record their arguments, so this
# needs no SDK of the target; only clang, which reads the headers.
case $dorothy in
    /*) dorothy_path=$dorothy ;;
    *) dorothy_path=$PWD/$dorothy ;;
esac
gl=$tmp/gl
mkdir -p "$gl/GL" "$gl/OpenGL" "$gl/llvm/bin" "$gl/path"
echo 'void glClear(unsigned mask); void glFlush(void);' >"$gl/GL/gl.h"
echo 'void glClear(unsigned mask); void glOnlyInFramework(void);' >"$gl/OpenGL/gl.h"
echo 'int SDL_Init(unsigned flags);' >"$gl/sdl.h"
cat >"$gl/llvm/bin/clang" <<EOF
#!/bin/sh
echo "\$*" >"$gl/link"
for arg; do case \$arg in *.ll) cp "\$arg" "$gl/ir" ;; esac; done
EOF
# llc <triple> <type> -o <object file> <IR file>
printf '#!/bin/sh\necho object >"$4"\ncp "$5" "%s"\n' "$gl/object" >"$gl/llvm/bin/llc"
cp "$gl/llvm/bin/clang" "$gl/path/x86_64-w64-mingw32-gcc"
chmod +x "$gl/llvm/bin/"* "$gl/path/"*

# Windows runs no shell scripts: there, a program beside each stand-in runs it with sh.
case $(uname) in MINGW* | MSYS*) windows=1 ;; *) windows= ;; esac
if [ -n "$windows" ] && command -v clang >/dev/null 2>&1; then
    cat >"$tmp/run.c" <<'EOF'
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    const char **args = calloc(argc + 2, sizeof *args);
    char script[1024];
    _get_pgmptr(&argv[0]);
    snprintf(script, sizeof script, "%s", argv[0]);
    script[strlen(script) - strlen(".exe")] = 0;
    args[0] = "sh";
    for (int i = 0; i < argc; i++) {
        const char *arg = i ? argv[i] : script;
        char *quoted = malloc(strlen(arg) + 3);
        sprintf(quoted, "\"%s\"", arg);
        args[i + 1] = quoted;
    }
    return (int)_spawnvp(_P_WAIT, "sh", args);
}
EOF
    clang -w "$tmp/run.c" -o "$tmp/run.exe"
    for tool in "$gl/llvm/bin/clang" "$gl/llvm/bin/llc" "$gl/path/x86_64-w64-mingw32-gcc"; do
        cp "$tmp/run.exe" "$tool.exe"
    done
fi

# dorothy prefers an installed MinGW to the stand-in on PATH
mingw=
for tool in /usr/bin /usr/local/bin /opt/homebrew/bin; do
    [ ! -x $tool/x86_64-w64-mingw32-gcc ] || mingw=1
done

# links <target> <text in the linker arguments, or !text that must be absent> <source> [<specs>]
links() {
    echo "${4-}" >"$gl/prog.spec.dorothy"
    echo "import \"prog.spec.dorothy\"; $3" >"$gl/prog.dorothy"
    : >"$gl/link"
    (cd "$gl" && LLVM_PREFIX=$gl/llvm PATH=$gl/path:$PATH "$dorothy_path" -t "$1" prog.dorothy) >"$tmp/out" 2>&1
    code=$?
    case $2 in
        !*) ! grep -qF -e "${2#!}" "$gl/link" ;;
        *) grep -qF -e "$2" "$gl/link" ;;
    esac
    if [ $? -eq 0 ] && [ "$code" -eq 0 ] && [ -s "$gl/link" ]; then
        passed=$((passed + 1))
    elif ! is_unsupported "$tmp/out"; then
        failed=$((failed + 1))
        echo "FAILED: dorothy -t $1, expected '$2' in the linker arguments (exit code $code): $3"
        cat "$gl/link" && head -n 5 "$tmp/out"
    fi
}

if command -v clang >/dev/null 2>&1; then
    targets='linux macos'
    if [ -n "$mingw" ]; then
        echo 'MinGW-w64 found: skipped the linker arguments for win'
    else
        targets="$targets win"
    fi
    for target in $targets; do
        case $target in
            linux) lib=-lGL ;;
            macos) lib='-framework OpenGL' ;;
            win) lib=-lopengl32 ;;
        esac
        links $target "$lib" 'import "GL/gl.h"; func main() -> int { glClear(0); return 0; }'
        links $target "$lib" 'import "GL/gl.h"; func glSetup() -> int { glClear(0); return 0; } func main() -> int { return glSetup(); }' \
            'spec func glSetup() -> int;'
        links $target "$lib" 'import "sdl.h"; import "GL/gl.h"; func main() -> int { SDL_Init(0); glClear(0); return 0; }'
        links $target -lSDL2 'import "sdl.h"; import "GL/gl.h"; func main() -> int { SDL_Init(0); glClear(0); return 0; }'
        # Not SDL: a header that is not used, and text
        links $target '!SDL2' 'import "sdl.h"; func main() -> int { return 0; }'
        links $target '!SDL2' 'func main() -> int { let s: string = "@SDL_Init @TTF_Init"; return s == ""; }'
        # Not OpenGL: nothing, a header that is not used, similar names, and text
        links $target "!$lib" 'func main() -> int { return 0; }'
        links $target "!$lib" 'import "GL/gl.h"; func main() -> int { return 0; }'
        links $target "!$lib" 'func glinda_key_down(k: int) -> int { return k; } func main() -> int { return glinda_key_down(0); }' \
            'spec func glinda_key_down(k: int) -> int;'
        links $target "!$lib" 'func main() -> int { return glClear(0); } func glClear(mask: int) -> int { return mask; }' \
            'spec func glClear(mask: int) -> int;'
        links $target "!$lib" 'class GLScene { var n: int; constructor() { this.n = 0; } } impl GLScene { func glDraw() -> int { return this.n; } } func main() -> int { let s = GLScene(); return s.glDraw(); }' \
            'spec class GLScene { func glDraw() -> int; }'
        links $target "!$lib" 'import "stdio.h"; func main() -> int { printf(" call void @glClear("); return 0; }'
    done

    # The same import reads the framework header for macOS, and GL/gl.h elsewhere
    source='import "GL/gl.h"; func main() -> int { glClear(0); return 0; }'
    links macos 'OpenGL' "$source"
    grep -q '@glOnlyInFramework' "$gl/ir" && passed=$((passed + 1)) ||
        { failed=$((failed + 1)); echo 'FAILED: -t macos did not read OpenGL/gl.h'; }
    links linux 'GL' "$source"
    grep -q '@glFlush' "$gl/ir" && passed=$((passed + 1)) ||
        { failed=$((failed + 1)); echo 'FAILED: -t linux did not read GL/gl.h'; }

    # Windows has only the functions of OpenGL 1.1 to link. The others, imported by
    # name, are looked up by the program.
    source='import "GL/gl.h"; import glUseProgram; func main() -> int { glUseProgram(0); return 0; }'
    lookup='define internal i64 @glUseProgram(...)'
    links linux -lGL "$source"
    ! grep -qF "$lookup" "$gl/ir" && grep -qF 'declare i64 @glUseProgram(...)' "$gl/ir" && passed=$((passed + 1)) ||
        { failed=$((failed + 1)); echo 'FAILED: -t linux did not leave glUseProgram to the linker'; }
    if [ -z "$mingw" ]; then
        links win -lopengl32 "$source"
        cp "$gl/object" "$gl/ir"
        grep -qF "$lookup" "$gl/ir" && ! grep -qF 'declare i64 @glUseProgram(...)' "$gl/ir" && passed=$((passed + 1)) ||
            { failed=$((failed + 1)); echo 'FAILED: -t win does not look up glUseProgram'; }
        # With the real compiler: the result has to be correct LLVM IR
        clang -Wno-override-module --target=x86_64-w64-mingw32 -x ir -c "$gl/ir" -o "$tmp/win.o" >"$tmp/out" 2>&1 && passed=$((passed + 1)) ||
            { failed=$((failed + 1)); echo 'FAILED: clang does not accept the lookup of glUseProgram'; head -n 5 "$tmp/out"; }
    fi

    # `%` of real numbers needs the C math library, which Windows links by itself
    remainder='func main() -> int { var x: double = 7.5; var y: double = 2.0; if (x % y == 1.5) { return 0; } return 1; }'
    links linux -lm "$remainder"
    links macos -lm "$remainder"
    if [ "$(uname)" = Linux ]; then
        mkdir "$tmp/math"
        echo "$remainder" >"$tmp/math/remainder.dorothy"
        if (cd "$tmp/math" && "$dorothy_path" -t linux remainder.dorothy && ./remainder) >"$tmp/out" 2>&1; then
            passed=$((passed + 1))
        elif ! is_unsupported "$tmp/out"; then
            failed=$((failed + 1))
            echo 'FAILED: build and run a program that uses the remainder of real numbers' && head -n 5 "$tmp/out"
        fi
    fi

    # With the real linker and library
    if [ "$(uname)" = Linux ] && [ -f /usr/include/GL/gl.h ]; then
        mkdir "$tmp/real"
        echo 'import "GL/gl.h"; func main() -> int { if (glGetError() == 12345) { return 1; } return 0; }' >"$tmp/real/gl.dorothy"
        if (cd "$tmp/real" && "$dorothy_path" -t linux gl.dorothy && ./gl) >"$tmp/out" 2>&1; then
            passed=$((passed + 1))
        else
            failed=$((failed + 1))
            echo 'FAILED: build and run a program that uses OpenGL' && head -n 5 "$tmp/out"
        fi
    else
        echo 'GL/gl.h not found: skipped building a program that uses OpenGL'
    fi
else
    echo 'clang not found: skipped the libraries that -t links'
fi

# The intermediate files of -t: in the temporary folder of the OS, under a name that no
# other build uses, and deleted after a success and after a failure
spool="$tmp/spool dir"
mkdir "$spool" "$tmp/broken" "$tmp/broken/bin" "$tmp/work"
printf '#!/bin/sh\nexit 1\n' >"$tmp/broken/bin/clang"
cp "$tmp/broken/bin/clang" "$tmp/broken/bin/llc"
chmod +x "$tmp/broken/bin/"*
if [ -f "$tmp/run.exe" ]; then
    cp "$tmp/run.exe" "$tmp/broken/bin/clang.exe"
    cp "$tmp/run.exe" "$tmp/broken/bin/llc.exe"
fi

# builds <exit code> <text in the output> <temporary folder> <LLVM_PREFIX> <target>
builds() {
    folder=$3
    [ -z "$windows" ] || folder=$(cygpath -m "$3")
    : >"$gl/link"
    (cd "$tmp/work" && TMPDIR=$folder TEMP=$folder TMP=$folder LLVM_PREFIX=$4 PATH=$gl/path:$PATH \
        "$dorothy_path" -t "$5" "$a") >"$tmp/out" 2>&1
    code=$?
    left=$(ls -A "$spool")
    if [ "$code" -eq "$1" ] && has "$tmp/out" "$2" && [ -z "$left" ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: dorothy -t $5 with the temporary folder '$3' (exit code $code, expected $1), files left: '$left'"
        echo "  output (expected: '$2'):" && head -n 5 "$tmp/out"
    fi
}

if [ -n "$windows" ] && [ ! -f "$tmp/run.exe" ]; then
    echo 'clang not found: skipped the intermediate files of -t'
else
    for target in linux win; do
        # An installed MinGW cannot link the output of the stand-in for llc
        if [ $target = linux ] || [ -z "$mingw" ]; then
            builds 0 'output: ' "$spool" "$gl/llvm" $target
            cp "$gl/link" "$tmp/first"
            builds 0 'output: ' "$spool" "$gl/llvm" $target
            if grep -qF 'spool dir/dorothy_' "$gl/link" && ! cmp -s "$tmp/first" "$gl/link"; then
                passed=$((passed + 1))
            else
                failed=$((failed + 1))
                echo "FAILED: dorothy -t $target did not use a new name in the temporary folder"
                cat "$tmp/first" "$gl/link"
            fi
        fi
        builds 1 '' "$spool" "$tmp/broken" $target
        builds 1 'error: cannot write the intermediate file' "$tmp/missing" "$gl/llvm" $target
    done
fi

# outputs <input file> <executable>: -t makes it in the current folder, and nothing beside the input
outputs() {
    rm -rf "$tmp/place"
    mkdir -p "$tmp/place/sub"
    cp "$a" "$tmp/place/sub/x.y.dorothy"
    [ -n "$windows" ] || cp "$a" "$tmp/place/sub\\x.y.dorothy"
    (cd "$tmp/place" && LLVM_PREFIX=$gl/llvm PATH=$gl/path:$PATH "$dorothy_path" -t linux "$1") >"$tmp/out" 2>&1
    if grep -qxF "output: $2" "$tmp/out" && grep -qF -e "-o $2 " "$gl/link" && [ "$(ls "$tmp/place/sub")" = x.y.dorothy ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: dorothy -t linux $1, expected the output '$2'" && head -n 5 "$tmp/out" && cat "$gl/link"
    fi
}

if [ -z "$windows" ] || [ -f "$tmp/run.exe" ]; then
    outputs sub/x.y.dorothy x.y
    outputs ./sub/x.y.dorothy x.y
    if [ -n "$windows" ]; then
        outputs 'sub\x.y.dorothy' x.y
        outputs '.\sub/x.y.dorothy' x.y
        outputs './sub\x.y.dorothy' x.y
        outputs "$(cygpath -w "$tmp")\\place\\sub\\x.y.dorothy" x.y
    else
        outputs 'sub\x.y.dorothy' 'sub\x.y' # '\' is part of the name
    fi
fi

# With the real linker on Windows. Without llc, clang takes its place.
if [ -n "$windows" ] && [ -f "$tmp/run.exe" ] && command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    mkdir "$tmp/llc"
    if ! command -v llc >/dev/null 2>&1; then
        echo 'llc not found: clang takes its place'
        printf '#!/bin/sh\nexec clang --target=x86_64-w64-mingw32 -Wno-override-module -c -o "$4" "$5"\n' >"$tmp/llc/llc"
        cp "$tmp/run.exe" "$tmp/llc/llc.exe"
    fi
    cp "$a" "$tmp/work/real.dorothy"
    (cd "$tmp/work" && PATH=$tmp/llc:$PATH && TEMP=$(cygpath -m "$spool") "$dorothy_path" -t win real.dorothy &&
        ./real.exe) >"$tmp/out" 2>&1
    if [ $? -eq 7 ] && [ -z "$(ls -A "$spool")" ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo 'FAILED: build and run a program with -t win' && head -n 5 "$tmp/out"
    fi
fi

echo "$passed passed, $failed failed, $unsupported unsupported"
[ "$failed" -eq 0 ] || exit 1
[ "$unsupported" -eq 0 ] || exit 3
