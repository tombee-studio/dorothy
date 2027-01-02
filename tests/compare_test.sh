#!/bin/sh
# Checks selfhost/compare.sh, the output of the options that it compares, and how
# tests/language_test.sh finds the programs that clang rejects.
# Run from the repository root:
#   sh tests/compare_test.sh dist/dorothy
# Without a compiler, only the script is checked, with small scripts in place of compilers.
. tests/shard.sh
only_in_shard 3
dorothy=$1
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
passed=0
failed=0

pass() { passed=$((passed + 1)); }
fail() {
    failed=$((failed + 1))
    echo "FAILED: $1"
    [ $# -lt 2 ] || sed 's/^/  /' "$2" | head -n 20
}

# compares <exit code> <arguments>...: the output is in $tmp/log
compares() {
    want=$1
    shift
    sh selfhost/compare.sh "$@" >"$tmp/log" 2>&1
    code=$?
    if [ "$code" -eq "$want" ]; then pass; else fail "compare.sh $* (exit code $code, expected $want)" "$tmp/log"; fi
}

# shows <text>: a whole line of the output of the last call
shows() {
    if grep -qxF -e "$1" "$tmp/log"; then pass; else fail "the output has no line '$1'" "$tmp/log"; fi
}

# compiler <name>: makes a stand-in for a compiler from the shell code in the standard input.
# It gets the program in $file.
compiler() {
    { printf '#!/bin/sh\nfor file in "$@"; do :; done\n'; cat; } >"$tmp/$1"
    chmod +x "$tmp/$1"
}

# ===== The script =====

mkdir -p "$tmp/programs/sub folder"
programs=$tmp/programs
printf 'one\n10\nthree\n' >"$programs/good.dorothy"
printf 'wrong\n' >"$programs/sub folder/bad.dorothy"
printf 'spec\n' >"$programs/good.spec.dorothy"

compiler same <<'END'
echo "$*" >>"$0.calls"
if grep -q wrong "$file"; then echo "error: wrong" >&2; exit 1; fi
echo "start"
cat "$file"
END
same=$tmp/same

compares 0 "$same" "$same" "$programs"
shows 'tokens: 3 programs, 0 different'
shows 'ast: 2 programs, 0 different'
shows 'ir: 2 programs, 0 different'
for call in "--emit-tokens $programs/good.dorothy" "--emit-tokens $programs/good.spec.dorothy" "--emit-ast $programs/good.dorothy" \
            "--no-verify --no-contracts --emit-llvm $programs/sub folder/bad.dorothy"; do
    if grep -qxF -e "$call" "$same.calls"; then pass; else fail "the compiler was not called with $call" "$same.calls"; fi
done
if grep -q -e '--emit-ast .*[.]spec[.]dorothy' "$same.calls"; then fail 'the stage ast reads a .spec.dorothy file'; else pass; fi

compares 0 --stage errors "$same" "$same" "$programs/good.dorothy"
shows 'errors: 1 program, 0 different'
compares 0 --stage contracts "$same" "$same" "$programs/good.dorothy"
shows 'contracts: 1 program, 0 different'
compares 0 --stage code-facts "$same" "$same" "$programs"
shows 'code-facts: 2 programs, 0 different'
if grep -qxF -e "--no-verify --no-contracts --emit-code-facts $programs/good.dorothy" "$same.calls"; then pass; else
    fail 'the compiler was not called with --emit-code-facts' "$same.calls"
fi

# The headers of the programs, for each target
printf 'import "stdio.h";\nimport "own.h"; import "a.dorothy";\n// import "no.h";\n' >"$programs/good.dorothy"
compiler functions <<'END'
echo "$*" >>"$0.calls"
case $file in own.h) ;; *) echo 'puts i32 ptr' ;; esac
END
compares 0 --stage c-functions "$tmp/functions" "$tmp/functions" "$programs"
shows 'c-functions: 8 headers, 0 different, 4 skipped'
shows 'SKIPPED: c-functions own.h -t win: clang found no functions, so the header may be missing'
for call in '--emit-c-functions stdio.h' '--emit-c-functions -t macos own.h'; do
    if grep -qxF -e "$call" "$tmp/functions.calls"; then pass; else fail "the compiler was not called with $call" "$tmp/functions.calls"; fi
done
if grep -q 'no[.]h' "$tmp/functions.calls"; then fail 'the stage c-functions reads a comment'; else pass; fi
compiler none <<'END'
[ "$file" = stdio.h ] && echo 'puts i32 ptr'
exit 0
END
printf '#!/bin/sh\n"%s" "$@"\n[ "$2" != -t ] || echo "more i32"\n' "$tmp/none" >"$tmp/more"
chmod +x "$tmp/more"
compares 1 --stage c-functions "$tmp/none" "$tmp/more" "$programs/good.dorothy"
shows 'DIFFERENT: c-functions own.h -t win'
shows 'c-functions: 8 headers, 6 different, 1 skipped'
printf 'one\n10\nthree\n' >"$programs/good.dorothy"

# The conditions of the reference, answered by both
compiler asks <<'END'
echo "$*" >>"$0.calls"
case $1 in
    --emit-conditions) if grep -q wrong "$file"; then echo "error: wrong" >&2; exit 1; fi
                       if grep -q -e one -e '9 / n' "$file"; then echo condition; fi ;;
    *) sed 's/condition/proved/; s/against.*/0/' "$file" ;;
esac
END
compiler answers <<'END'
[ "$1" = --prove-conditions ] || exit 1
sed 's/condition/proved/; s/against.*/0/; s/rows/unsure/' "$file"
END
printf 'rows\n' >"$tmp/rows.txt"
compares 0 --stage conditions --stage proofs "$tmp/asks" "$tmp/asks" "$programs/good.dorothy"
shows 'conditions: 1 program, 0 different'
shows 'proofs: 1 program, 0 different'
compares 0 --stage smt --stage z3 "$tmp/asks" "$tmp/asks" "$programs/good.dorothy"
shows 'smt: 1 program, 0 different'
shows 'z3: 1 program, 0 different'
for option in --emit-smt --ask-z3; do
    if grep -q -e "^$option " "$tmp/asks.calls"; then pass; else fail "$option is not used" "$tmp/asks.calls"; fi
done
compares 1 --stage proofs "$tmp/asks" "$tmp/answers" "$programs" "$tmp/rows.txt"
shows "DIFFERENT: proofs $tmp/rows.txt"
shows '    other:     unsure'
shows 'proofs: 2 programs, 1 different'
if grep -qxF -e "--prove-conditions $tmp/rows.txt" "$tmp/asks.calls"; then pass; else fail 'a file with conditions is not used itself' "$tmp/asks.calls"; fi
compares 2 --stage conditions "$tmp/asks" "$tmp/answers" "$programs"

# The first line that differs
compiler changed <<'END'
"${0%/*}/same" "$@" | sed 's/three/four/'
[ "$file" != "${file%bad.dorothy}" ] && exit 1
exit 0
END
compares 1 --stage tokens --stage ir "$same" "$tmp/changed" "$programs"
shows "DIFFERENT: tokens $programs/good.dorothy"
shows "DIFFERENT: ir $programs/good.dorothy"
shows '  standard output:'
shows '  line 4'
shows '    reference: three'
shows '    other:     four'
shows 'tokens: 3 programs, 1 different'
compares 0 --stage errors "$same" "$tmp/changed" "$programs"

# As numbers, both lines would be equal
compiler number <<'END'
"${0%/*}/same" "$@" | sed 's/^10$/1e1/'
END
compares 1 --stage ast "$same" "$tmp/number" "$programs/good.dorothy"
shows '    reference: 10'
shows '    other:     1e1'

compiler short <<'END'
"${0%/*}/same" "$@" | sed '$d'
[ "$file" = "${file%probe.dorothy}" ] || echo probe
END
compares 1 --stage ast "$same" "$tmp/short" "$programs/good.dorothy"
shows '  line 4'
shows '    other:     (no more lines)'
compares 1 --stage ast "$tmp/short" "$same" "$programs/good.dorothy"
shows '    reference: (no more lines)'

compiler unended <<'END'
printf '%s' "$("${0%/*}/same" "$@")"
END
compares 1 --stage ast "$same" "$tmp/unended" "$programs/good.dorothy"
shows '  only line breaks differ'

# The errors and the exit code
compiler message <<'END'
"${0%/*}/same" "$@" 2>/dev/null && exit 0
echo 'error: bad' >&2
exit 1
END
compares 1 --stage errors "$same" "$tmp/message" "$programs"
shows "DIFFERENT: errors $programs/sub folder/bad.dorothy"
shows '  standard error:'
shows '    reference: error: wrong'
shows '    other:     error: bad'

# What the other compiler cannot do yet
compiler unfinished <<'END'
grep -q three "$file" || exec "${0%/*}/same" "$@"
echo "error: 'three' is not supported yet" >&2
exit 1
END
compares 3 --stage errors --stage ir "$same" "$tmp/unfinished" "$programs"
shows 'errors: 2 programs, 0 different, 1 unsupported'
shows 'ir: 2 programs, 0 different, 1 unsupported'
compiler unfinished_message <<'END'
"${0%/*}/message" "$@" || exit 1
exec "${0%/*}/unfinished" "$@"
END
compares 1 --stage errors "$same" "$tmp/unfinished_message" "$programs"
shows 'errors: 2 programs, 1 different, 1 unsupported'
compiler unchecked <<'END'
echo 'error: the check is not supported yet' >&2
exit 1
END
compares 3 --stage errors "$same" "$tmp/unchecked" "$programs"
shows "UNSUPPORTED: errors $programs/sub folder/bad.dorothy"
shows '  reference: error: wrong'
shows 'errors: 2 programs, 0 different, 2 unsupported'
compares 2 --stage ir "$same" "$tmp/unchecked" "$programs"

# A build also succeeds if the verifier cannot do something yet, so --emit-summary tells it
compiler proves <<'END'
echo "$*" >>"$0.calls"
cat "$file"
END
compiler proves_less <<'END'
if [ "$1" = --emit-summary ] && grep -q three "$file"; then echo 'error: a loop is not supported yet' >&2; exit 1; fi
sed 's/three/four/; s/wrong/bad/' "$file"
END
compares 0 --stage summary --stage verify "$tmp/proves" "$tmp/proves" "$programs/good.dorothy"
for call in "--emit-summary $programs/good.dorothy" "--emit-llvm $programs/good.dorothy"; do
    if grep -qxF -e "$call" "$tmp/proves.calls"; then pass; else fail "the compiler was not called with $call" "$tmp/proves.calls"; fi
done
compares 3 --stage summary --stage verify "$tmp/proves" "$tmp/proves_less" "$programs/good.dorothy"
shows 'summary: 1 program, 0 different, 1 unsupported'
shows 'verify: 1 program, 0 different, 1 unsupported'
compares 1 --stage verify "$tmp/proves" "$tmp/proves_less" "$programs"
shows 'verify: 2 programs, 1 different, 1 unsupported'

compiler success <<'END'
"${0%/*}/same" "$@"
exit 0
END
compares 1 --stage tokens "$same" "$tmp/success" "$programs"
shows '  exit code: reference 1, other 0'

# A mistake that the other compiler does not look for yet
compiler silent <<'END'
"${0%/*}/same" "$@" 2>/dev/null
exit 0
END
compares 3 --stage ir --missing 'null safety in|wro[n]g' "$same" "$tmp/silent" "$programs"
shows 'ir: 2 programs, 0 different, 1 unsupported'
shows "UNSUPPORTED: ir $programs/sub folder/bad.dorothy"
compares 1 --stage ir --missing 'null safety in' "$same" "$tmp/silent" "$programs"
shows 'ir: 2 programs, 1 different'
compares 1 --stage ir --missing 'wrong' "$same" "$tmp/message" "$programs"
# The other mistakes of the same program have to be there
for name in both rest other; do
    compiler $name <<'END'
grep -q one "$file" || exit 0
case $0 in
    *both) printf 'error: one: later\ntwo: now\n' >&2 ;;
    *rest) echo 'error: two: now' >&2 ;;
    *) echo 'error: three: now' >&2 ;;
esac
exit 1
END
done
compares 3 --stage errors --missing ': later' "$tmp/both" "$tmp/rest" "$programs/good.dorothy"
compares 1 --stage errors --missing ': later' "$tmp/both" "$tmp/other" "$programs/good.dorothy"
compares 1 --stage errors --missing ': later' "$tmp/rest" "$tmp/other" "$programs/good.dorothy"

compiler crash <<'END'
"${0%/*}/same" "$@" || exit 139
END
compares 1 --stage tokens "$tmp/crash" "$tmp/crash" "$programs"
shows '  exit code: both 139, so both crashed'

# A compiler without the stage
compiler old <<'END'
echo "error: unknown option '$1'" >&2
exit 1
END
compares 2 --stage ast "$tmp/old" "$tmp/old" "$programs"
shows "error: unknown option '--emit-ast'"
compiler silent </dev/null
compares 2 --stage ast "$same" "$tmp/silent" "$programs"

# Two paths that only differ in characters that the name of a file cannot have
mkdir "$tmp/names" "$tmp/names/a b" "$tmp/names/a_b"
echo one >"$tmp/names/a b/c.dorothy"
echo two >"$tmp/names/a_b/c.dorothy"
compiler changes_one <<'END'
echo start
sed 's/one/1/' "$file"
END
compares 1 --stage ast "$same" "$tmp/changes_one" "$tmp/names"
shows "DIFFERENT: ast $tmp/names/a b/c.dorothy"
shows 'ast: 2 programs, 1 different'

# The files that are kept, and the time and memory
compares 0 --keep "$tmp/kept folder" --stage tokens --stage ast "$same" "$same" "$programs/good.dorothy" "$programs/sub folder"
for stage in tokens ast; do
    for version in reference other; do
        kept=$(find "$tmp/kept folder/$stage/$version" -name '*programs_good.dorothy.out')
        if [ -n "$kept" ] && [ "$(sed -n 2p "$kept")" = one ]; then pass; else fail "--keep has no output of the $version for $stage"; fi
    done
done
tab='	'
number='[0-9][0-9]*'
time="$number[.]$number"
if [ "$(uname)" = Darwin ] || /usr/bin/time -f %M true >/dev/null 2>&1; then
    measured="$time$tab$number" # also on Windows, when MSYS2 has the package `time`
else
    case $(uname) in
        MINGW* | MSYS* | CYGWIN*) measured="$time$tab-" ;;
        *) measured=".*$tab-" ;;
    esac
fi
for program in good.dorothy 'sub folder/bad.dorothy'; do
    if grep -qx "ast$tab$programs/$program$tab$measured$tab$measured" "$tmp/kept folder/times.txt"; then pass; else
        fail "times.txt has no time of $program" "$tmp/kept folder/times.txt"
    fi
done

# Mistakes in the call
compares 2
compares 2 "$same"
compares 2 --unknown "$same" "$same"
compares 2 --stage
compares 2 --stage unknown "$same" "$same"
compares 2 --keep
compares 2 "$same" "$tmp/missing"
compares 2 "$same" "$same" "$tmp/missing"
compares 2 --stage ast "$same" "$same" "$programs/good.spec.dorothy"
compares 0 --help

# ===== The language tests =====

if command -v clang >/dev/null; then
    compiler writes_ir <<'END'
result=$(sed -n 's/.*return \(.*\);.*/\1/p' "$file")
printf 'define i32 @main() {\nentry:\n  ret i32 %s\n}\n' "$result"
END
    cat >"$tmp/rejected.txt" <<'END'
=== good
func main() -> int { return 3; }
--- exit 3
=== bad
func main() -> int { return nothing; }
=== good after
func main() -> int { return 4; }
--- exit 4
=== good memory
func main() -> int { return 5; }
--- exit 5
--- memory
=== bad memory
func main() -> int { return nothing; }
--- memory
=== wrong memory
func main() -> int { return 6; }
--- exit 7
--- memory
END
    # All of them, also in a job of CI that has a part of the tests
    GTEST_TOTAL_SHARDS= sh tests/language_test.sh --stage run "$tmp/writes_ir" "$tmp/rejected.txt" >"$tmp/log" 2>&1
    if [ $? -eq 1 ]; then pass; else fail 'language_test.sh with programs that clang rejects' "$tmp/log"; fi
    shows "FAILED: $tmp/rejected.txt:4: bad"
    shows "FAILED: $tmp/rejected.txt:13: bad memory"
    shows "FAILED: $tmp/rejected.txt:16: wrong memory"
    shows '  exit code of the program (-O0): 6, expected 7'
    shows 'run: 6 programs, 3 passed, 3 failed'
    for mode in -O0 -O2 memory; do
        if grep -q "^  clang rejects the IR ($mode): .*error: " "$tmp/log"; then pass; else
            fail "the error of clang is missing ($mode)" "$tmp/log"
        fi
    done
fi

# ===== The compiler =====

# prints <name> <arguments>...: writes exactly the text in the standard input
prints() {
    name=$1
    shift
    cat >"$tmp/want"
    "$dorothy" "$@" 2>&1 | tr -d '\r' >"$tmp/log"
    if cmp -s "$tmp/want" "$tmp/log"; then pass; else
        fail "$name" /dev/null
        diff "$tmp/want" "$tmp/log" | head -n 20
    fi
}

if [ -n "$dorothy" ]; then
    root=$(pwd)
    case $dorothy in */*) dorothy=$(cd "$(dirname "$dorothy")" && pwd)/$(basename "$dorothy") ;; esac
    cat >"$tmp/a.dorothy" <<'END'
import "stdio.h";
// あ
class Box { var size: int; weak var next: Box?; constructor(size: int) { this.size = size; } }
trait Sized { func area(scale: double) -> int; func twice() { return this.area(2.0); } }
impl Sized for Box { func area(scale: double) -> int { return this.size; } }
func main() -> int {
    let text: string = "\0 \"あ\\";
    let box = Box(-3);
    var list: int[2] = {1, 2};
    if (list[0] >= 1 && text != null) { box.twice(); } else return 1;
}
END
    cd "$tmp" || exit 1
    prints 'the tokens' --emit-tokens a.dorothy <<'END'
1:1 import
1:8 STRING "stdio.h"
1:17 ;
3:1 class
3:7 ID Box
3:11 {
3:13 var
3:17 ID size
3:21 :
3:23 int
3:26 ;
3:28 weak
3:33 var
3:37 ID next
3:41 :
3:43 ID Box
3:46 ?
3:47 ;
3:49 constructor
3:60 (
3:61 ID size
3:65 :
3:67 int
3:70 )
3:72 {
3:74 this
3:78 .
3:79 ID size
3:84 =
3:86 ID size
3:90 ;
3:92 }
3:94 }
4:1 trait
4:7 ID Sized
4:13 {
4:15 func
4:20 ID area
4:24 (
4:25 ID scale
4:30 :
4:32 double
4:38 )
4:40 ->
4:43 int
4:46 ;
4:48 func
4:53 ID twice
4:58 (
4:59 )
4:61 {
4:63 return
4:70 this
4:74 .
4:75 ID area
4:79 (
4:80 FLOAT 2
4:83 )
4:84 ;
4:86 }
4:88 }
5:1 impl
5:6 ID Sized
5:12 for
5:16 ID Box
5:20 {
5:22 func
5:27 ID area
5:31 (
5:32 ID scale
5:37 :
5:39 double
5:45 )
5:47 ->
5:50 int
5:54 {
5:56 return
5:63 this
5:67 .
5:68 ID size
5:72 ;
5:74 }
5:76 }
6:1 func
6:6 ID main
6:10 (
6:11 )
6:13 ->
6:16 int
6:20 {
7:5 let
7:9 ID text
7:13 :
7:15 string
7:22 =
7:24 STRING "\00 \22\E3\81\82\5C"
7:36 ;
8:5 let
8:9 ID box
8:13 =
8:15 ID Box
8:18 (
8:19 -
8:20 INT 3
8:21 )
8:22 ;
9:5 var
9:9 ID list
9:13 :
9:15 int
9:18 [
9:19 INT 2
9:20 ]
9:22 =
9:24 {
9:25 INT 1
9:26 ,
9:28 INT 2
9:29 }
9:30 ;
10:5 if
10:8 (
10:9 ID list
10:13 [
10:14 INT 0
10:15 ]
10:17 >=
10:20 INT 1
10:22 &&
10:25 ID text
10:30 !=
10:33 null
10:37 )
10:39 {
10:41 ID box
10:44 .
10:45 ID twice
10:50 (
10:51 )
10:52 ;
10:54 }
10:56 else
10:61 return
10:68 INT 1
10:69 ;
11:1 }
12:1 EOF
END
    prints 'the syntax tree' --emit-ast a.dorothy <<'END'
class a.dorothy:3:7 Box
  impl a.dorothy:5:6 Sized
  field - size int
  weak-field - next Box?
  constructor -
    param - size int
    block -
      expr 3:74
        assign -
          member - size
            this -
          name 3:86 size
  method a.dorothy:5:22 area Sized int
    param - scale double
    block -
      return 5:56
        member - size
          this -
  method a.dorothy:4:48 twice Sized -
    block -
      return 4:63
        call-method 4:75 area
          this -
          float - 2
trait a.dorothy:4:7 Sized
  method a.dorothy:4:15 area - int
    param - scale double
  method a.dorothy:4:48 twice - -
  default a.dorothy:4:48 twice - -
    block -
      return 4:63
        call-method 4:75 area
          this -
          float - 2
include - "stdio.h"
func a.dorothy:6:6 main int
  block -
    let 7:5 text string
      string - "\00 \22\E3\81\82\5C"
    let 8:5 box Box
      new-class 8:15 Box
        neg 8:19
          int - 0
          int - 3
    var 9:5 list int[2]
      values -
        int - 1
        int - 2
    if 10:5
      and -
        ge -
          index 10:13
            name 10:9 list
            int - 0
          int - 1
        ne -
          name 10:25 text
          null -
      block 10:39
        expr 10:41
          call-method 10:45 twice
            name 10:41 box
      return 10:61
        int - 1
END
    # What the code does. The struct value in a field is a part of it, and an unused type is not there
    cat >facts.dorothy <<'END'
import "stdio.h";
struct Point { var x: int; }
impl Point { func clear() { this.x = 0; } }
class Box { var at: Point; var items: Array<Box?>; constructor() { this.at = Point(x=1); this.items = []; } }
impl Box {
    func move() {
        this.at.x = 2;
        this.at.clear();
        this.items.push(null);
        this.move();
        return 0;
        puts("");
    }
}
func main() -> int {
    let n = 1; let p = &n;
    let box: Box = Box();
    return 0;
}
example "a box" { let box: Box = Box(); expect box.items.length == 0; }
END
    prints 'what the code does' --no-spec --emit-code-facts facts.dorothy <<'END'
call-method Box.move facts.dorothy:10:9 Box.move this
call-method Box.move facts.dorothy:8:9 Point.clear
change-field Box.move facts.dorothy:8:9 Box.at this Point.clear
impure Box.constructor facts.dorothy:4:68 changes a field or an array
impure Box.constructor facts.dorothy:4:68 creates an object
impure Box.constructor facts.dorothy:4:90 changes a field or an array
impure Box.move facts.dorothy:7:9 changes a field or an array
impure Box.move facts.dorothy:9:9 changes a field or an array
impure Point.clear facts.dorothy:3:29 changes a field or an array
impure example "a box" facts.dorothy:20:19 creates an object
impure main facts.dorothy:16:16 uses a pointer
impure main facts.dorothy:17:5 creates an object
use-field Box.constructor facts.dorothy:4:68 Box.at
use-field Box.constructor facts.dorothy:4:68 Point.x
use-field Box.constructor facts.dorothy:4:90 Box.items
use-field Box.move facts.dorothy:7:9 Box.at
use-field Box.move facts.dorothy:7:9 Point.x
use-field Box.move facts.dorothy:8:9 Box.at
use-field Box.move facts.dorothy:9:9 Box.items
use-field Point.clear facts.dorothy:3:29 Point.x
use-field example "a box" facts.dorothy:20:41 Box.items
use-type Box.constructor facts.dorothy:4:68 Box
use-type Box.constructor facts.dorothy:4:68 Point
use-type Box.constructor facts.dorothy:4:7 Box
use-type Box.constructor facts.dorothy:4:7 Point
use-type Box.constructor facts.dorothy:4:90 Box
use-type Box.move facts.dorothy:7:9 Box
use-type Box.move facts.dorothy:7:9 Point
use-type Box.move facts.dorothy:8:9 Box
use-type Box.move facts.dorothy:9:9 Box
use-type Point.clear facts.dorothy:3:29 Point
use-type example "a box" facts.dorothy:20:19 Box
use-type example "a box" facts.dorothy:20:41 Box
use-type main facts.dorothy:17:5 Box
write-field Box.constructor facts.dorothy:4:68 Box.at this
write-field Box.constructor facts.dorothy:4:90 Box.items this
write-field Box.move facts.dorothy:7:9 Box.at this
write-field Box.move facts.dorothy:7:9 Point.x nested
write-field Box.move facts.dorothy:9:9 Box.items this
write-field Point.clear facts.dorothy:3:29 Point.x this
END
    # An error leaves no output but the message
    printf 'func main() -> int { return 1; }\n#\n' >lexer.dorothy
    printf 'func main() -> int { return 1 }\n' >syntax.dorothy
    for option in --emit-tokens --emit-ast; do
        prints "$option of an unknown character" $option lexer.dorothy <<'END'
error: lexer.dorothy:2:1: undefined token: #
END
        prints "$option of a missing file" $option missing.dorothy <<'END'
error: file not found: missing.dorothy
END
    done
    prints 'the syntax tree of a wrong program' --emit-ast syntax.dorothy <<'END'
error: syntax.dorothy:1:31: expected ';'
END
    # The functions of a C header. clang reads it.
    cat >own.h <<'END'
typedef unsigned long long big;
typedef struct shape big_shape;
enum color { RED };
int variadic(const char *text, ...);
big count(void);
const big *address(big a, struct big *b);
long double real(float a, double b, _Bool c, short d, unsigned char e, signed char f);
void callback(int (*call)(int, big), enum color g);
unsigned int old();
int _private(int a);
double variadic_again(double a), count_real(big a);
long size(unsigned long a);
END
    # Functions with pointers to functions as the result, as a parameter, or both
    cat >pointers.h <<'END'
typedef void (*handler)(int);
typedef void function(int);
typedef unsigned int number;
struct pair;
void (*set(int a, void (*b)(int)))(int);
handler set_typedef(int a, handler b);
function *set_function(int a, function b);
void (* _Nullable set_nullable(int a, void (* _Nullable b)(int)))(int);
void (* _Nonnull const set_const(const char * _Nonnull a, int (* const b)(const void *, const void *)))(int);
__attribute__((noreturn)) void (*set_last(double a))(int);
unsigned long long (*get_unsigned(void))(void);
unsigned int (*get_old())(unsigned int);
int (*get_variadic(const char *a, ...))(const char *, ...);
int (*(*get_getter(char a, double b))(long long))(int, int);
double (*get_row(short a))[4];
const char *(*get_text(void (*(*a)(int))(int), float b))(void);
struct pair *(*get_pair(struct pair *a))(void);
void sort(void *a, number b, int (*c)(const void *, const void *));
int each(int (*a)(int (*)(int), ...), void (*(*b)(int))(char), ...);
number plain(const int a[], volatile short b);
END
    prints 'the functions of a header' --emit-c-functions -t win ./own.h <<'END'
address ptr i64 ptr
callback void ptr i32
count unsigned i64
count_real double i64
old unsigned i32
real x86_fp80 float double i1 i16 i8 i8
size i32 i32
variadic i32 ptr ...
variadic_again double double
END
    prints 'functions that return pointers to functions' --emit-c-functions ./pointers.h <<'END'
each i32 ptr ptr ...
get_getter ptr i8 double
get_old ptr
get_pair ptr ptr
get_row ptr i16
get_text ptr ptr float
get_unsigned ptr
get_variadic ptr ptr ...
plain unsigned i32 ptr i16
set ptr i32 ptr
set_const ptr ptr ptr
set_function ptr i32 ptr
set_last ptr double
set_nullable ptr i32 ptr
set_typedef ptr i32 ptr
sort void ptr i32 ptr
END
    # Blocks, which macOS has in its headers
    echo 'void (^take(void (^a)(void), int b))(int); int each(int (^a)(int));' >blocks.h
    "$dorothy" --emit-c-functions -t macos ./blocks.h >"$tmp/log"
    shows 'take ptr ptr i32'
    shows 'each i32 ptr'
    "$dorothy" --emit-c-functions -t macos ./own.h >"$tmp/log"
    shows 'size i64 i64'
    shows 'real double float double i1 i16 i8 i8'
    # The conditions of a program, and their answers
    cat >near.dorothy <<'END'
import "near.spec.dorothy";
func near(values: Array<int>, at: int) -> int {
    if (at < 0 || at >= values.length) { return 0; }
    return 10 / values[at];
}
func main() -> int { return near([5], 0); }
END
    echo 'spec func near(values: Array<int>, at: int) -> int;' >near.spec.dorothy
    "$dorothy" --emit-conditions near.dorothy 2>/dev/null | tr -d '\r' >log
    for line in 'condition "near.dorothy:4:15" "near" "10 / values[at]"' 'le 1,1:1,2:-1' 'read 1 0,0:1 0,1:1 0,3:1' \
                'atom -2147483648 2147483647 - - "the value of '"'values[at]'"' is not known"' 'against-le 0,3:1'; do
        shows "$line"
    done
    cat >conditions.txt <<'END'
condition
atom 0 9 - -
atom -5 - 0 100 "the \22tag\22"
product 0 1
le 3,0:-1
against-le 1,2:1

condition "a.dorothy:1:2" "f" "a + 1"
atom - - -9 9
range -5 5 1,0:1
shown 0
condition
atom 0 9 - -
atom 0 9 - -
atom - - - -
atom - - - -
read 0 1 0,0:1 0,2:1
universal 1 usable 2
 outer 1
 bound 2 0 0,1:1
 case
  le 0,2:-1
  le 1,1:-1,2:1
  le 0,3:1
  read 0 1 0,2:1 0,3:1
le 1,0:1,1:-1
against-le 0,2:1
rows
le 1,0:2
ne 1,0:1
rows
le 1,0:1
le 1,0:-1
END
    prints 'the answers to conditions' --prove-conditions conditions.txt <<'END'
1 unproved 438
  involved 0 1 2
  reason "it multiplies two values that are not constant"
  concluded unproved "the \22tag\22"
2 violated 2
  example 0:5
  involved 0
3 proved 170
4 possible 5
  example 0:-2
5 impossible 4
END
    printf 'condition\nle 1,0\n' >wrong.txt
    prints 'a condition that is wrong' --prove-conditions wrong.txt <<'END'
error: not a line of a condition: le 1,0
END
    cd "$root" || exit 1

    "$dorothy" --help >"$tmp/log"
    if grep -q -e '--emit-tokens' -e '--emit-ast' -e '--emit-code-facts' -e '--emit-c-functions' -e '-conditions' -e '-smt' -e '-z3' "$tmp/log"; then fail 'the help shows an option for development'; else pass; fi

    # Each program of the repository has tokens and a tree
    find example frameworks selfhost/*.dorothy -type f -name '*.dorothy' >"$tmp/files"
    while read -r file; do
        for option in --emit-tokens --emit-ast; do
            case $option$file in --emit-ast*.spec.dorothy) continue ;; esac
            if "$dorothy" $option "$file" >"$tmp/out" 2>"$tmp/log" </dev/null && [ -s "$tmp/out" ]; then pass; else
                fail "$option $file" "$tmp/log"
            fi
        done
    done <"$tmp/files"

    compares 0 "$dorothy" "$dorothy" selfhost example/hello.dorothy example/trait_demo.dorothy
    compiler other <<END
"$dorothy" "\$@" >"\$0.out" || exit
sed 's/^\\( *\\)gt -/\\1ge -/' "\$0.out"
END
    compares 1 --stage ast "$dorothy" "$tmp/other" example/trait_demo.dorothy
    shows 'DIFFERENT: ast example/trait_demo.dorothy'
    shows '    reference:         gt -'
    shows '    other:             ge -'

    # The Dorothy version of the C headers
    case $(uname) in MINGW* | MSYS* | CYGWIN*) main=main_windows math= ;; *) main=main math=-lm ;; esac
    if "$dorothy" --no-verify --emit-llvm selfhost/$main.dorothy >"$tmp/main.ll" 2>"$tmp/log" &&
        clang -O1 -Wno-override-module -o "$tmp/main.exe" "$tmp/main.ll" $math 2>"$tmp/log"; then
        compares 0 --stage c-functions "$dorothy" "$tmp/main.exe" selfhost frameworks/glinda
        cd "$tmp" || exit 1
        for target in linux win macos; do
            for header in own pointers blocks; do
                [ $header$target != blockslinux ] && [ $header$target != blockswin ] || continue
                "$dorothy" --emit-c-functions -t $target ./$header.h >"$tmp/want"
                "$tmp/main.exe" --emit-c-functions -t $target ./$header.h >"$tmp/log"
                if [ -s "$tmp/want" ] && cmp -s "$tmp/want" "$tmp/log"; then pass; else fail "the Dorothy version reads $header.h for $target" "$tmp/log"; fi
            done
        done
        cd "$root" || exit 1

        # The mistakes in the call, which both versions describe in the same way. The words have no spaces.
        for call in '' '--emit-llvm' 'a.dorothy b.dorothy' '--emit-llvm --unknown a.dorothy' '-t' '-t other a.dorothy' \
            check lint graph 'check --no-verify a.dorothy' 'lint --strict a.dorothy' 'graph --json a.dorothy' 'graph --flow' \
            'check a.dorothy b.dorothy' 'check -t win a.dorothy' 'graph --flow f --focus g a.dorothy' '--json a.dorothy'; do
            "$dorothy" $call >"$tmp/want" 2>&1 </dev/null
            "$tmp/main.exe" $call >"$tmp/log" 2>&1 </dev/null
            code=$?
            if [ $code -eq 1 ] && cmp -s "$tmp/want" "$tmp/log"; then pass; else fail "the Dorothy version called with '$call' (exit code $code)" "$tmp/log"; fi
        done
        # The help is the same, except that the Dorothy version has no VM.
        "$dorothy" --help | tr -d '\r' | sed 's/Run <file> on the built-in VM/Build <file>, and run it/' >"$tmp/want"
        "$tmp/main.exe" --help 2>&1 | tr -d '\r' >"$tmp/log"
        if [ -s "$tmp/want" ] && cmp -s "$tmp/want" "$tmp/log"; then pass; else fail 'the help of the Dorothy version' "$tmp/log"; fi
    else
        fail "building selfhost/$main.dorothy" "$tmp/log"
    fi

    # The Dorothy version of the prover
    case $(uname) in MINGW* | MSYS* | CYGWIN*) main=prover_main_windows math= ;; *) main=prover_main math=-lm ;; esac
    if "$dorothy" --no-verify --emit-llvm selfhost/$main.dorothy >"$tmp/prover.ll" 2>"$tmp/log" &&
        clang -O2 -Wno-override-module -o "$tmp/prover.exe" "$tmp/prover.ll" $math 2>"$tmp/log"; then
        # tests/z3_process_test.sh compares the answers of Z3.
        compares 0 --stage proofs --stage smt "$dorothy" "$tmp/prover.exe" frameworks/glinda example/spec_demo selfhost/string_map.dorothy "$tmp/conditions.txt"
        "$tmp/prover.exe" --prove-conditions "$tmp/wrong.txt" >"$tmp/log" 2>&1
        tr -d '\r' <"$tmp/log" >"$tmp/out"
        mv "$tmp/out" "$tmp/log"
        shows 'error: not a line of a condition: le 1,0'
    else
        fail "building selfhost/$main.dorothy" "$tmp/log"
    fi
fi

echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ]
