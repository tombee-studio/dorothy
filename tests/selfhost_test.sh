#!/bin/sh
# Checks the compiler written in Dorothy (selfhost/) with the one in C++: first its modules against
# their specs, then its output. Needs clang. Run from the repository root:
#   sh tests/selfhost_test.sh dist/dorothy
dorothy=$1
[ -n "$dorothy" ] || { echo "Usage: sh tests/selfhost_test.sh <dorothy>" >&2; exit 2; }
mkdir -p dist
# Not an absolute path, because the C++ version shows a file below the current folder without it.
tmp=$(mktemp -d dist/selfhost.XXXXXX) || exit 1
trap 'rm -rf "$tmp"' EXIT
failed=0

# ===== The specs =====

# A check also covers what the file imports, so this takes only the files that no other one imports.
for module in selfhost/*.dorothy; do
    case $module in *.spec.dorothy) continue ;; esac
    if grep -q "^import \"${module#selfhost/}\"" selfhost/*.dorothy; then continue; fi
    if "$dorothy" check "$module" >"$tmp/log" 2>&1; then
        echo "check $module: $(tail -n 1 "$tmp/log")"
    else
        failed=1
        echo "FAILED: dorothy check $module"
        cat "$tmp/log"
    fi
done

# ===== The output =====

"$dorothy" --no-verify --emit-llvm selfhost/main.dorothy >"$tmp/main.ll" 2>"$tmp/log" &&
    clang -O2 -Wno-override-module "$tmp/main.ll" -o "$tmp/dorothy.exe" 2>"$tmp/log" ||
    { echo "FAILED: building selfhost/main.dorothy"; cat "$tmp/log"; exit 1; }

# program <name> <text>: a program that is not a good file to keep in the repository.
# The text is a format of printf.
mkdir "$tmp/programs"
program() { printf "$2" >"$tmp/programs/$1.dorothy"; }
program byte_zero 'a \000 b'
program byte_zero_in_name 'ab\000cd'
program byte_zero_in_comment '// a\000b\nx'
program byte_zero_in_block_comment 'x /* \000 */ y'
program byte_zero_in_string '"a\000b" "\000" "\\00\000\\0"'
program byte_zero_in_character "'\\000'"
program byte_255_in_character "'\\377' 1"
program byte_128 'a\n \200'
program carriage_return 'a\rb\r\n"c\rd\r\n"\r'
program line_break_in_character "'\\n' a"
program line_break_in_string '"a\n\nb" c'
program no_line_break_at_the_end 'a // b'
program quote_as_character "'''"
program character_without_end "a '"
program character_too_long "'ab'"
program character_empty "''"
program string_ends_with_backslash '"abc\\'
program block_comment_without_end 'x /* a *'
program block_comment_with_stars '/***/ a /**/ b /* /* */ c'
program real_long "0.$(printf '%0300d' 1) 3.$(printf '%0300d' 7)"
program operators '= == ! != < <= > >= & && || - -> . .. + * / %% , ; : ? ( ) { } [ ] => ==> === !== ..= 1..2 1.5.2 x.y'
program vertical_bar 'a | b'

# The same for the syntax tree: every form, and every message about the syntax.
program tree_empty ''
program tree_operators 'func f() { return a = b = c ==> d ==> e || f && g == h != i < j; x - -1 - 2 * !a %% *b / &c; }'
program tree_comparisons 'func f() { a <= b; a >= b; a > b; (a == b) == c; }'
program tree_postfix 'func f() { a.b.c(1, d[2])[3].e(); this.x[1][2] = "a\\00b"; (a).b; 1[2]; }'
program tree_arrays 'func f() { x = []; x = [1]; x = [1, 2,]; x = [[1], "a", 2.5, null, pointer.null]; }'
program tree_types 'func f(a: Array, b: Array<int?>?, let c: pointer<pointer<char>>, var d: T[][], e: string?[]) -> long? { }'
program tree_result_after_colon 'func f(): double { } func main() -> int { }'
program tree_imports 'import puts; import "stdio.h"; import "a\\00\\22.h"; func f() { }'
program tree_statements 'func f() { ; }'
program tree_if 'func f() { if (a) b; else if (c) { } else while (d) for (e; f; g) { { } } }'
program tree_fixed_arrays 'func f() { var a: int[3]; let b: int[2] = {1, 2,}; }'
program tree_fixed_array_values 'func f() { let b: double[2] = {1.5, -2}; let c: int[9] = {}; let d: char[9] = "\\FFz\\00"; let e: int[9] = "\\FF"; }'
program tree_declarations 'func f() { var a; }'
program tree_untyped 'func f() { let a = "a"; let b = ("a"); let c = [1]; var d = []; let e = 1; let g = "a" + b; let h = "a"; }'
program tree_typed 'func f() { var a: int; var b: Array<int>; var c: Array<int>?; var d: string = "a"; var e: int = null; var g: T = f(); }'
program tree_value_after_type 'func f() { let p: pointer<char>=q; let r: Array<Array<int>>=s; ) }'
program error_statement 'func f() { let a: int = 1; + }'
program error_operand_left 'func f() { * ; }'
program error_operand_right 'func f() { a || ; }'
program error_operand_implies 'func f() { ==> a; }'
program error_operand_assign 'func f() { a = ; }'
program error_index 'func f() { a[]; }'
program error_index_end 'func f() { a[1; }'
program error_member 'func f() { a.1; }'
program error_member_without_object 'func f() { .a; }'
program error_parentheses 'func f() { (); }'
program error_parentheses_end 'func f() { (a; }'
program error_arguments 'func f() { g(a, ); }'
program error_arguments_end 'func f() { g(a b); }'
program error_array 'func f() { x = [1 2]; }'
program error_array_value 'func f() { x = [1, +]; }'
program error_pointer 'func f() { x = pointer; }'
program error_as 'func f() { x = a as b; }'
program error_condition 'func f() { if () { } }'
program error_while 'func f() { while (a { } }'
program error_for 'func f() { for (a; b;) { } }'
program error_for_semicolon 'func f() { for (a b; c) { } }'
program error_for_body 'func f() { for (a; b; c) }'
program error_declaration_name 'func f() { var 1: int; }'
program error_declaration_type 'func f() { var a: 1; }'
program error_declaration_value 'func f() { var a: int = ; }'
program error_declaration_untyped_value 'func f() { var a = ; }'
program error_declaration_array_value 'func f() { var a: Array<int> = ; }'
program error_declaration_end 'func f() { var a: int = 1 }'
program error_declaration_constant 'func f() { let a: int; }'
program error_declaration_constant_array 'func f() { let a: Array<int>; }'
program error_declaration_constant_fixed 'func f() { let a: int[2]; }'
program error_declaration_null 'func f() { var a: Array<int> = null; }'
program error_declaration_class 'func f() { var a: T; }'
program error_declaration_class_null 'func f() { var a: T = null; }'
program error_declaration_class_constant 'func f() { let a: T; }'
program error_declaration_class_value 'func f() { var a: T = ; }'
program error_fixed_array_size 'func f() { var a: int[2147483648]; }'
program error_fixed_array_bracket 'func f() { var a: int[2; }'
program error_fixed_array_value 'func f() { var a: int[2] = 1; }'
program error_fixed_array_end 'func f() { var a: int[2] = {1; }'
program error_type_arguments 'func f(a: Array<int;) { }'
program error_type_any 'func f(a: any Shape) { }'
program error_parameter_name 'func f(let 1) { }'
program error_parameter_colon 'func f(a) { }'
program error_parameters 'func f(a: int b) { }'
program error_function_name 'func 1() { }'
program error_function_open 'func f { }'
program error_top_level 'x = 1;'
program error_top_level_text '"spec" a;'
program error_import 'import 1;'
program error_import_end 'import puts'
program error_import_header_end 'import "stdio.h" 1'
program error_import_file_end 'import "a.spec.dorothy" 1'
program error_main_pointer 'func main() -> pointer<int> { }'
program error_main_pointer_body 'func main() -> pointer<int> { + }'
program error_main_twice 'func main() -> int { } func main() -> int { }'
program error_removed_word 'func f() { super.a(); }'

sh selfhost/compare.sh --stage tokens "$dorothy" "$tmp/dorothy.exe" example frameworks selfhost "$tmp/programs" || failed=1

# The syntax tree of every program that does not need a later step (#311).
set --
for program in $(find example frameworks selfhost "$tmp/programs" -type f -name '*.dorothy' ! -name '*.spec.dorothy' | sort); do
    "$tmp/dorothy.exe" --emit-ast "$program" >/dev/null 2>"$tmp/log"
    grep -q 'is not supported yet$' "$tmp/log" || set -- "$@" "$program"
done
sh selfhost/compare.sh --stage ast "$dorothy" "$tmp/dorothy.exe" "$@" || failed=1

# The tests of the language, as far as this version goes: 3 means that something is not supported yet.
# A program in trait.txt uses a class before its declaration (#311).
set --
for file in tests/language/*.txt; do
    [ "$file" = tests/language/trait.txt ] || set -- "$@" "$file"
done
sh tests/language_test.sh --stage syntax "$tmp/dorothy.exe" "$@"
case $? in 0 | 3) ;; *) failed=1 ;; esac

"$dorothy" --emit-tokens "$tmp/missing.dorothy" >"$tmp/want" 2>&1
"$tmp/dorothy.exe" --emit-tokens "$tmp/missing.dorothy" >"$tmp/log" 2>&1
code=$?
if [ "$code" -ne 1 ] || ! cmp -s "$tmp/want" "$tmp/log"; then
    failed=1
    echo "FAILED: a file that does not exist (exit code $code)"
    cat "$tmp/want" "$tmp/log"
fi

[ "$failed" -ne 0 ] || echo "OK"
exit "$failed"
