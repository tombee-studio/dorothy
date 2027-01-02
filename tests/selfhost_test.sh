#!/bin/sh
# Checks the compiler written in Dorothy (selfhost/) with the one in C++: first its modules against
# their specs, then its output. Needs clang. Run from the repository root:
#   sh tests/selfhost_test.sh dist/dorothy
dorothy=$1
[ -n "$dorothy" ] || { echo "Usage: sh tests/selfhost_test.sh <dorothy>" >&2; exit 2; }
. tests/shard.sh
if ! in_this_shard 2 && ! in_this_shard 4; then only_in_shard 1; fi
unset GTEST_TOTAL_SHARDS # the scripts that this one calls run as a whole
mkdir -p dist
# Not an absolute path, because the C++ version shows a file below the current folder without it.
tmp=$(mktemp -d dist/selfhost.XXXXXX) || exit 1
trap 'rm -rf "$tmp"' EXIT
failed=0

# The files that only one system can use. See selfhost/paths.dorothy and processes.dorothy.
case $(uname -s) in
    MINGW* | MSYS* | CYGWIN*) entry=main_windows math= others='[a-z]*_posix|prover_main' ;;
    *) entry=main math=-lm others='[a-z_]*_windows' ;;
esac

# The parts of this test that take long run at the same time, but never more than two of them.

# ===== The specs =====

# A check also covers what the file imports, so this takes only the files that no other one
# imports. The main files only join the modules, so they would only check everything again.
checks() {
    result=0
    modules=$(ls selfhost/*.dorothy | grep -v -E "/(main|main_windows|$others)[.](spec[.])?dorothy\$")
    for module in $modules; do
        case $module in *.spec.dorothy) continue ;; esac
        if grep -q "^import \"${module#selfhost/}\"" $modules; then continue; fi
        if "$dorothy" check "$module" >"$tmp/check" 2>&1; then
            echo "check $module: $(tail -n 1 "$tmp/check")"
        else
            result=1
            echo "FAILED: dorothy check $module"
            cat "$tmp/check"
        fi
    done
    return $result
}
checks=
if in_this_shard 2; then
    checks >"$tmp/checks.log" 2>&1 &
    checks=$!
fi
# show_checks: waits for them. Without them in this job, it does nothing.
show_checks() {
    [ -n "$checks" ] || return 0
    wait "$checks" || failed=1
    checks=
    cat "$tmp/checks.log"
}
finish() {
    show_checks
    [ "$failed" -ne 0 ] || echo "OK"
    exit "$failed"
}
if ! in_this_shard 1 && ! in_this_shard 4; then finish; fi

# ===== The output =====

"$dorothy" --no-verify --emit-llvm "selfhost/$entry.dorothy" >"$tmp/main.ll" 2>"$tmp/log" &&
    clang -O2 -Wno-override-module "$tmp/main.ll" -o "$tmp/dorothy.exe" $math 2>"$tmp/log" ||
    { echo "FAILED: building selfhost/$entry.dorothy"; cat "$tmp/log"; wait; exit 1; }

# program <name> <text>: a program that is not a good file to keep in the repository.
# The text is a format of printf.
mkdir -p "$tmp/characters" "$tmp/programs/lib/example" "$tmp/types"
folder=$tmp/characters
program() { printf "$2" >"$folder/$1.dorothy"; }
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
folder=$tmp/programs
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
program tree_body_declaration 'func f() { if (a) var b: int; else let c = 1; while (d) var e: int; for (g; h; i) let j: int[1] = {1}; }'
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

# Classes, structs and traits.
program tree_class 'class A { weak var a: A?; constructor(let b: int, c: A) { this.a = c; } var d: any T; } trait T { } class B { }'
program tree_struct 'func f(s: S) -> S { return S(a=1); } struct S { var a: int; constructor() { } var b: S[]; } impl S { func z() { } func b(x: int) { } }'
program tree_trait 'trait T { func c(x: T2) -> any T; func b() { this.c(1); } } class T2 { } impl T for T2 { func c(y: T2) -> any T { } }'
program tree_slots 'trait U { func u(); func a() { } } class A { } class B { } trait T { func t() { } } impl B { func m() { } } impl U for B { func u() { } } impl B { func l() { } } impl T for A { } impl T for B { }'
program tree_struct_trait 'impl T for S { func b() { } } struct S { } trait T { func a() { } func b(); } func f() { }'
program tree_default_value_after_type 'trait T { func m(x: int) { let p: pointer<char>=x; } } class A { } class B { } impl T for A { } impl T for B { }'
program tree_generic 'class A { var a: T; var b: A<int, T>; } func f(x: Z) { }'
program error_struct_name 'struct 1 { }'
program error_struct_open 'struct S var'
program error_struct_end 'struct S { var a: int;'
program error_struct_twice 'struct S { } class S { }'
program error_struct_field_twice 'struct S { var a: int; var a: int; }'
program error_struct_constructor_twice 'struct S { constructor() { } constructor() { } }'
program error_struct_constructor_parameter 'struct A { } struct S { constructor(a: A) { } }'
program error_struct_constructor_body 'struct S { constructor(); }'
program error_struct_member 'struct S { 1 }'
program error_struct_method 'struct S { func m() { } }'
program error_class_name 'class { }'
program error_class_open 'class A var'
program error_class_end 'class A { var a: int;'
program error_class_twice 'class A { } class A { }'
program error_class_after_struct 'struct A { } func f() { return A(1 2); } class A { }'
program error_class_parent 'class A { } class B: A { }'
program error_class_weak 'class A { weak a: A?; }'
program error_class_weak_any 'trait T { } class A { weak var a: any T?; }'
program error_class_weak_type 'class A { weak var a: A; }'
program error_class_constructor_twice 'class A { constructor() { } constructor() { } }'
program error_class_constructor_word 'class A { func constructor() { } }'
program error_class_constructor_name 'class A { func A() { } }'
program error_class_constructor_body 'class A { constructor() }'
program error_class_method 'class A { func m() { } }'
program error_class_member 'class A { ; }'
program error_field_name 'class A { var 1: int; }'
program error_field_colon 'class A { var a; }'
program error_field_end 'class A { var a: int }'
program error_field_type 'class A { var a: Unknown; }'
program error_trait_name 'trait 1 { }'
program error_trait_twice 'trait T { } trait T { }'
program error_trait_and_class 'class T { } trait T { }'
program error_trait_parent 'trait T: U { }'
program error_trait_open 'trait T;'
program error_trait_member 'trait T { var a: int; }'
program error_trait_end 'trait T { func m();'
program error_trait_method_name 'trait T { func 1(); }'
program error_trait_method_end 'trait T { func m() }'
program error_trait_method_open 'trait T { func m() {'
program error_trait_method_twice 'trait T { func m(); func m() { } }'
program error_trait_method_body 'trait T { func m() { x = 1 2; } }'
program error_trait_this 'trait T { func m() { return this; } }'
program error_trait_this_field 'trait T { func m() { this.a; } }'
program error_trait_this_method 'trait T { func m() { this.a(); } func b(); }'
program error_trait_without_any 'trait T { } func f(a: T) { }'
program error_any_class 'class A { } func f(a: any A) { }'
program error_impl_name 'impl 1 { }'
program error_impl_type_name 'impl T for 1 { }'
program error_impl_open 'impl A;'
program error_impl_member 'impl A { var a: int; }'
program error_impl_without_body 'class A { } impl A { func m(); }'
program error_impl_end 'impl A { func m() { }'
program error_impl_method_end 'impl A { func m() { '
program error_impl_method_body 'class A { } impl A { func m() { } func n() { x = 1 2; } }'
program error_impl_method_number 'class A { } impl A { func m() { let p: pointer<char>=(1 2; } }'
program error_impl_method_position 'class A { } impl A { func m(a: int) { let p: pointer<char>=q; ) } }'
program error_impl_method_last 'class A { } impl A { func m() { return 1 } } func f() { }'
program error_impl_type 'impl A { }'
program error_impl_type_trait 'trait T { } impl T { }'
program error_impl_trait 'class A { } impl T for A { }'
program error_impl_trait_class 'class A { } class B { } impl B for A { }'
program error_impl_twice 'class A { } trait T { } impl T for A { } impl T for A { }'
program error_impl_extra 'class A { } trait T { } impl T for A { func m() { } }'
program error_impl_signature 'class A { } trait T { func m(a: pointer<int>, b: Array<A?>, c: any T?, d: Array) -> A?; } impl T for A { func m(a: pointer<int>?, b: A, c: any T, d: double) { } }'
program error_impl_result 'class A { } trait T { func m() -> int; } impl T for A { func m() { } }'
program error_impl_parameters 'class A { } trait T { func m(a: int); } impl T for A { func m(a: int, b: int) { } }'
program error_impl_missing 'class A { } trait T { func a(x: A); func b() { } func c() -> string; } impl T for A { }'
program error_impl_method_twice 'class A { } impl A { func m() { } } impl A { func m() { } }'
program error_impl_default_twice 'class A { } trait T { func m() { } } impl A { func m() { } } impl T for A { }'
program error_impl_constructor 'class A { } impl A { func A() { } }'
program error_impl_struct_parameter 'struct S { } impl S { func m(a: S) { } }'
program error_impl_struct_result 'struct S { } impl S { func m() -> S { } }'
program error_spec_outside 'spec class A { }'
program error_stereotype_outside 'stereotype A { }'
program error_flow_outside 'spec flow F { }'
program error_example_name 'example 1 { }'
program error_example_end 'example "a" { '
program tree_example 'example "a" { expect 1 == 1; } func f() { }'

# A design and a program that imports it.
design() {
    program "$1.spec" "$2"
    program "$1" "import \"$1.spec.dorothy\"; $3"
}
design tree_spec 'spec class A { func m(); } stereotype E { } example "a" { } spec func f(); spec trait B { }' 'func f(a: A, b: B) { }'
design tree_spec_impl 'spec class A { }' 'impl A { func m() { + } }'
design tree_spec_replaced 'spec class A { } spec struct B { } class A { } struct C { }' 'trait B { } func f(a: A, b: any B) { } impl A { func m() { } }'
design tree_flow 'spec flow F { A -> B; terminal B; initial initial; initial -> A; }' 'class C { var a: F; } func f(a: F[]) -> F { return F.initial == F . A; }'
design error_spec_impl 'impl A { }'
design error_spec_function 'func f() { }'
design error_spec_end 'spec class A { '
design error_flow_name 'spec flow 1 { }'
design error_flow_open 'spec flow F'
design error_flow_item 'spec flow F { ; }'
design error_flow_state 'spec flow F { initial 1; }'
design error_flow_initial_end 'spec flow F { initial A B; }'
design error_flow_transition 'spec flow F { A B; }'
design error_flow_next 'spec flow F { A -> ; }'
design error_flow_end 'spec flow F { A -> B }'
design error_flow_initial_twice 'spec flow F { initial A; initial A; }'
design error_flow_terminal_twice 'spec flow F { terminal A; terminal A; }'
design error_flow_transition_twice 'spec flow F { A -> B; A -> C; A -> B; }'
design error_flow_twice 'spec flow F { A -> B; } spec flow F { A -> B; }'
design error_flow_class 'spec class F { } spec flow F { A -> B; }'
design error_flow_redefined 'spec flow F { A -> B; }' 'class F { }'
design error_flow_null 'spec flow F { A -> B; }' 'func f(a: F?) { }'
design error_flow_unknown 'spec flow F { A -> B; }' 'func f() { F.C; }'
design error_flow_state_name 'spec flow F { A -> B; }' 'func f() { F.1; }'

# Files in other folders, which are looked for in the folder of the file and in the current one.
root=$(pwd -W 2>/dev/null || pwd)
program lib/first 'import "second.dorothy"; import "../lib/first.dorothy"; func first() { }'
program lib/second 'import "./first.dorothy"; import "../import_folders.dorothy"; class Second { }'
program lib/wrong 'import "second.dorothy"; func wrong( { }'
program lib/example/primes 'func near() { }'
program lib/near 'import "example/primes.dorothy";'
program lib/lost '\n  import "lost/first.dorothy";'
program import_folders 'import "lib/first.dorothy"; import "./lib/../lib//second.dorothy"; func f(a: Second) { }'
program import_current_folder 'import "example/primes.dorothy"; import "./example/../example/primes.dorothy";'
program import_near 'import "lib/near.dorothy"; import "example/primes.dorothy";'
program import_absolute "import \"$root/$tmp/programs/lib/first.dorothy\"; import \"lib/first.dorothy\";"
program import_wrong 'import "lib/wrong.dorothy";'
program import_lost 'import "lib/lost.dorothy";'
program import_lost_absolute 'import "/no folder/first.dorothy";'
program import_twice_function 'import "lib/first.dorothy"; func first() { }'

# Names and types, as far as the tests of the language do not have them. Each has a mistake that
# the version in Dorothy must find: 'not supported yet' counts as a failure here.
folder=$tmp/types
types_main() { program "$1" "$3func main() -> int { $2 return 0; }"; }
types_main names_together 'let k = 1; k = 2; b = c; break; continue; f(d); a();'
types_main names_duplicate 'var a = 1; var a = 2; b = a;'
types_main names_after_block 'if (1) { var a = 1; } else { a = 2; } { var b = 1; } c = b;'
types_main names_hidden 'var x = 1; if (x) { let x = "a"; if (1) { var x = 2.5; x = 3; } } if (x) let x = [1]; let y: string = x;'
types_main names_loop 'for (i = 0; i < 1; i = i + 1) { var j = i; } return j + k;'
types_main assign_element 'let a: int[2] = {1, 2}; *(a + 1) = 3;'
types_main assign_address 'let n = 1; *&n = 2;'
types_main assign_number 'var n = 1; 1 = n;'
types_main assign_sum 'var n = 1; n + 1 = n;'
types_main assign_length 'var a = [1]; a.length = 3;'
types_main this_condition 'if (this) { }'
types_main this_argument 'printf("%d", this);' 'import "stdio.h"; '
types_main address_of_sum 'var n = 1; var p = &n; p = &(n + 1);'
types_main null_operand 'let a = *null;'
types_main null_logical 'if (!null) { }'
types_main null_untyped 'let a = null;'
types_main null_number 'let a: int = null;'
types_main null_sum 'let a = null + 1;'
types_main compare_arrays 'let a = [1]; let b = ["a"]; if (a == b) { }'
types_main compare_array_number 'let a = [1]; if (a == 1) { }'
types_main compare_array_order 'let a = [1]; if (a < a) { }'
types_main compare_string_number 'let a = "a"; if (a == 1) { }'
types_main compare_pointer_real 'let n = 1; let p = &n; if (p < 1.5) { }'
types_main condition_string 'if ("a") { }'
types_main condition_loop 'while ("a") { }'
types_main condition_array 'let a = [1]; if (a && 1) { }'
types_main string_number 'let a = "a" + 1;'
types_main string_character "let a = \"a\" + 'b';"
types_main string_minus 'let a = "a" - "b";'
types_main string_buffer 'var b: char[4]; let a: string = b;'
types_main string_as_number 'let a: int = "a";'
types_main string_index 'let a = "a"["b"];'
types_main real_index 'let a = [1]; let b = a[1.5];'
types_main real_to_pointer 'let a: pointer<int> = 1.5;'
types_main negative_string 'let a = -"a";'
types_main range_int 'let a: int = 2147483648;'
types_main range_int_computed 'let a: int = 2147483647 + 1;'
types_main range_int_negative 'let a: int = -2147483647 - 2;'
types_main range_char 'let a: char = 256;'
types_main range_long 'let a: long = 9223372036854775807 + 1;'
types_main range_long_product 'let a = 9223372036854775807 * 9223372036854775807 * 3;'
types_main range_element 'var a: int[2]; a[0] = 3000000000;'
types_main range_initial 'let a: char[2] = {1, 300};'
types_main range_array 'let a: int[] = [1, 3000000000];'
types_main fixed_empty 'var a: int[0];'
types_main fixed_values 'let a: int[1] = {1, 2};'
types_main fixed_more_values 'let a: int[2] = {1, 2, 3};'
types_main fixed_strings 'var a: string[2];'
types_main fixed_assigned 'var a: int[2]; var b: int[2]; a = b;'
types_main fixed_type 'let a: int[2] = {1, "a"};'
types_main array_mixed 'let a = [1, "a"];'
types_main array_element_type 'let a: int[] = ["a"];'
types_main array_of_arrays 'let a: int[][] = [[1], ["a"]];'
types_main array_push_type 'let a = [1]; a.push("a");'
types_main array_push_nothing 'let a = [1]; a.push();'
types_main array_size_argument 'let a = [1]; a.size(1);'
types_main array_method 'let a = [1]; a.pop();'
types_main array_field 'let a = [1]; let b = a.size;'
types_main array_constant 'let a = [1]; a[0] = 2;'
types_main pointer_sum 'let n = 1; let p = &n; let q = p + p;'
types_main pointer_real 'let n = 1; let p = &n; let q = p + 1.5;'
types_main pointer_types 'let n = 1; let x = 1.5; let p = &n; let q = &x; let d = p - q;'
types_main pointer_field 'let n = 1; let p = &n; p.x = 1;'
types_main c_unknown 'getchars();' 'import "stdio.h"; '
types_main c_too_few 'strlen();' 'import "string.h"; '
types_main c_too_many 'strlen("a", "b");' 'import "string.h"; '
types_main c_variadic 'snprintf(null, 0);' 'import "stdio.h"; '
types_main c_number_as_text 'strlen(5);' 'import "string.h"; '
types_main c_text_as_number 'abs("a");' 'import "stdlib.h"; '
types_main c_result 'let a: string = strlen("a");' 'import "string.h"; '
types_main number_call 'let a = 1; a.size();'
types_main number_field 'let a = 1; let b = a.x;'

# The same with functions and types, which need a spec.
point='struct P { var x: int; } '
design call_count 'spec func f(a: int);' 'func f(a: int) { } func main() -> int { f(); return 0; }'
design call_type 'spec func f(a: int);' 'func f(a: int) { } func main() -> int { f("a"); return 0; }'
design call_struct 'spec struct P { } spec func f(a: int);' "$point"'func f(a: int) { } func main() -> int { f(P(x=1)); return 0; }'
design call_order 'spec func f(a: int);' 'func f(a: int) { } func main() -> int { f("a", undefined); return 0; }'
design return_type 'spec func f() -> string;' 'func f() -> string { return 1; } func main() -> int { return 0; }'
design return_range 'spec func f() -> int;' 'func f() -> int { return 3000000000; } func main() -> int { return 0; }'
design struct_pointer_sum 'spec struct P { }' "$point"'func main() -> int { var p = P(x=1); let q = &p + 1; return 0; }'
design struct_condition 'spec struct P { }' "$point"'func main() -> int { var p = P(x=1); if (p) { } return 0; }'
design struct_label 'spec struct P { }' "$point"'func main() -> int { let p = P(y=1); return 0; }'
design struct_field 'spec struct P { }' "$point"'func main() -> int { let p = P(x=1); return p.y; }'
design struct_compare 'spec struct P { }' "$point"'func main() -> int { let p = P(x=1); let q = P(x=1); return p == q; }'
design struct_recursive 'spec struct P { } spec class A { }' 'struct P { var p: P; } class A { var p: P; constructor() { } } func main() -> int { return 0; }'
design class_arguments 'spec class A { }' 'class A { } func main() -> int { A(1); return 0; }'
design class_field 'spec class A { }' 'class A { } func main() -> int { return A().x; }'
design class_method 'spec class A { }' 'class A { } func main() -> int { return A().m(); }'
design class_compare 'spec class A { } spec class B { }' 'class A { } class B { } func main() -> int { return A() == B(); }'
design class_operator 'spec class A { }' 'class A { } func main() -> int { return A() + 1; }'
design class_exposes_this 'spec class A { } spec func f(a: A);' 'class A { constructor() { f(this); } } func f(a: A) { } func main() -> int { return 0; }'
design class_as 'spec class A { }' 'class A { } func main() -> int { let a = 1 as A; return 0; }'
design trait_type 'spec trait T { } spec class A { }' 'trait T { } class A { } func main() -> int { let t: any T = A(); return 0; }'
design trait_array 'spec trait T { } spec class A { }' 'trait T { } class A { } impl T for A { } func main() -> int { let a: A[] = [A()]; let t: Array<any T> = a; return 0; }'
design trait_c_argument 'spec trait T { } spec class A { }' 'import "string.h"; trait T { } class A { } impl T for A { } func main() -> int { let t: any T = A(); strlen(t); return 0; }'
design method_order 'spec class A { func b(); func a(); }' 'class A { } impl A { func b() { let x: int = "b"; } func a() { let x: int = "a"; } } func main() -> int { return "m"; }'

# What is null, and which fields a constructor has set. Each has a mistake here, too.
nodes='struct Q { var deep: N?; var k: int; } struct P { var ref: N; var maybe: N?; var q: Q; constructor(a: N) { this.ref = a; this.q = Q(); } } class N { var next: N?; var own: N; var items: Array<N?>; var p: P; var k: int; constructor(a: N) { this.own = a; this.items = []; this.p = P(a); this.k = 0; } } impl N { func go() -> N? { return this.next; } func num() -> int { return this.k; } } impl P { func zip() -> int { return 1; } } func make() -> N? { return null; } func num(a: N) -> int { return 1; } func zero() -> int { return 0; } '
null_in() { design "null_$1" 'spec class N { } spec struct P { } spec struct Q { } spec func make() -> N?; spec func num(a: N) -> int; spec func zero() -> int; spec func f(a: N, b: N?, c: N?, i: int) -> int;' "$nodes""func f(a: N, b: N?, c: N?, i: int) -> int { $2 return 0; } func main() -> int { return 0; }"; }
null_in field 'b.k;'
null_in method 'b.go();'
null_in argument 'num(b);'
null_in result 'return b.k;'
null_in target 'b.k = 1;'
null_in element 'a.items[0].k;'
null_in element_guarded 'if (a.items[0] != null) { a.items[0].k; }'
null_in and 'if (b != null && b.k) { b.k; } b.k;'
null_in and_left 'if (b.k && b != null) { }'
null_in or 'if (b == null || b.k) { b.k; }'
null_in or_else 'if (b == null || c == null) { } else { b.k; c.k; } c.k;'
null_in implies 'if (b != null ==> b.k) { b.k; }'
null_in not 'if (!(b != null)) { b.k; }'
null_in not_else 'if (!(b == null)) { b.k; } else { b.k; }'
null_in return 'if (b == null) { return 0; } b.k; c.k;'
null_in both_branches 'if (i) { b = a; } else { b = a.own; } b.k; if (i) { b = a; } else { b = c; } b.k;'
null_in join 'if (i) { b = a; } b.k;'
null_in assigned 'if (b != null) { b.k; b = c; b.k; }'
null_in assigned_in_condition 'if (b != null && (b = c) == a) { b.k; }'
null_in assigned_value '(b = a).k; b.k; (b = c).k;'
null_in loop 'b = a; while (i) { b.k; b = b.next; }'
null_in loop_after 'while (b != null) { b.k; b = b.next; } b.k;'
null_in loop_twice 'b = a; c = a; while (i) { b.k; b = c; c = null; }'
null_in for_next 'b = a; for (i = 0; i < 3; b = null) { b.k; }'
null_in field_path 'if (a.next != null) { a.next.k; num(a); a.next.k; }'
null_in field_path_call 'if (a.next != null) { a.next.num(); a.next.k; }'
null_in field_path_assigned 'if (a.next != null) { a.own.next = null; a.next.k; }'
null_in field_path_variable 'if (b != null && b.next != null) { b = a; b.next.k; }'
null_in field_path_struct 'if (a.p.q.deep != null) { a.p.q.deep.k; a.p.zip(); a.p.q.deep.k; }'
null_in field_path_push 'if (a.next != null) { a.items.push(null); a.next.k; }'
null_in shadow 'if (b != null) { { var b: N? = c; b.k; } }'
null_in shadow_after 'if (b != null) { { var b: N? = c; if (b == null) { } } b.k; } b.k;'
null_in untyped 'var x = b; x.k;'
null_in untyped_loop 'var x = a; while (i) { x.k; x = x.next; }'
null_in array_elements 'var x: Array<N> = [a, b];'
null_in array_push 'var x: Array<N> = [a]; x.push(b);'
null_in array_types 'var x: Array<N> = a.items;'
null_in changed_index 'if (a.next != null) { a.next.own.items[zero()] = null; }'
null_in after_return 'if (i) { return 0; b.k; } c.k; return 1;'
null_in nested 'make().next.k;'
made_in() { design "made_$1" 'spec class N { } spec struct P { } spec struct Q { } spec func make() -> N?; spec func num(a: N) -> int; spec func zero() -> int; spec class K { }' "$nodes""class K { var own: N; var p: P; var v: N?; constructor(a: N, i: int) { $2 } } func main() -> int { return 0; }"; }
made_in nothing ''
made_in one_field 'this.own = a;'
made_in one_branch 'this.p = P(a); if (i) { this.own = a; }'
made_in returned 'this.p = P(a); if (i) { return 0; } this.own = a;'
made_in loop 'this.p = P(a); while (i) { this.own = a; }'
made_in struct_part 'this.own = a; this.p.ref = a; this.p.ref.k; this.p.q.deep.k;'
made_in struct_missing 'this.own = a; this.p.maybe = a;'
made_in struct_copied 'this.own = a; let p = this.p;'
made_in read_early 'this.own.k; this.own = a;'
made_in null_value 'this.p = P(a); this.own = this.v;'
made_in nullable_field 'this.own = a; this.p = P(a); this.v = a; this.v.k; this.v = null; this.v.k;'
made_in method 'this.own = a; this.p = P(a); this.m();'

# Two mistakes in different steps, so that the order of the steps matters. See chapter 5.12 of
# docs/spec/selfhost.md.
order() { design "order_$1" "spec class A { var n: int; $2 } $3" "class A { var n: int; constructor() { this.n = 1; } } impl A { func m() { } } func main() -> int { $4 return 0; }"; }
order clause_declaration 'func m() { requires ; } func x();' '' ''
order clause_name 'func m() { requires zz > 1; }' '' 'a;'
order declarations 'func y(); func m(a: int);' 'spec class A { } spec func f(); spec class B { }' 'a;'
order example_declaration 'func x();' 'example "a" { } example "a" { expect 1; }' ''
order example_name '' 'example "a" { expect b; }' 'a;'
order example_type '' 'example "a" { expect null; }' 'let a: int = "a";'
order invariant_name 'invariant this.m() > 0;' '' 'a;'
order invariant_type 'invariant this.m() > 0;' '' 'let a: int = "a";'
order type_code 'uses only B;' '' 'let a: int = "a";'
order code 'uses only B; writes A.x; exposes only none;' 'spec func f() { uses only C; }' 'A().m(); A().n = 2;'
order code_twice 'invariant this.n > 0;' 'stereotype S { used only by T; }' 'A().n = 2; A().n = 3; A().m();'

# What the language tests leave out of the checks at run time, and of the check of cases.
clause() { design "contract_$1" "spec func f($2) -> $3 { $4 }" "func f($2) -> $3 { return $5; } func main() -> int { return 0; }"; }
clause value_null 'a: string?' int 'requires a != null; ensures a == null ==> result == 1; ensures a == "b";' 1
clause value_twice 'a: int, b: double, c: char' double 'ensures a > a && b < result && c != a;' b
clause value_index 'a: int[], i: int' int 'requires i < a.length; ensures a[i] == result;' 1
clause quantifiers 'a: int[], n: int' int 'requires forall i in 0..n : exists j in i..a.length : a[j] > i; ensures forall i in 0..2 : forall j in i..n : i * j < result;' n
clause old 'a: int, b: string' string 'ensures old(a) == a && old(b + "c") == old(b); ensures result == old(b);' b
clause type_string 'a: string' int 'requires a;' 1
clause type_real 'a: double' int 'requires a * 2;' 1
clause type_range 'a: double' int 'requires forall i in 0..a : i > 1;' 1
clause type_body 'a: string' int 'requires forall i in 0..1 : a;' 1
clause old_array 'a: int[]' int 'ensures old(a).length == 1;' 1
clause cases_gap 'a: int, b: string' string 'ensures a < 0 ==> result == "a"; ensures a > 0 && b != "x" ==> result == "b"; ensures a == 0 ==> result == b;' b
clause cases_conflict 'a: long, b: char' long 'requires a + b > 2; ensures a > 1 ==> result == 2 * a; ensures b >= 1 ==> result == a + b; ensures result != a;' a
clause cases_together 'a: int, b: int' int 'ensures a > 0 ==> result > b; ensures a > 1 ==> result < b + 2; ensures a > 2 ==> result != b + 1;' a
clause cases_division 'a: int' int 'ensures a / 3 == 1 ==> result == a %% 3; ensures a / 3 != 1 ==> result == 7; ensures a == 4 ==> result == 2;' a
clause cases_real 'a: double' double 'ensures a < 0.5 ==> result == 1.0; ensures a >= 0.5 ==> result == 2.0; ensures a * a > 1.0 ==> result == 1.0;' a
clause cases_impossible 'a: int' int 'ensures result < a && result > a;' a
design contract_struct 'spec struct P { var n: int; invariant this.n > 0; constructor(n: int) { requires n > 0; ensures this.n == n; } func next(by: int) -> int { writes { this.n } requires by > 0; ensures this.n == old(this.n) + by; ensures result == old(this.n); } } spec func f(p: P) -> P { requires p.n < 9; ensures result.n == old(p.n); }' \
    'struct P { var n: int; constructor(n: int) { this.n = n; } } impl P { func next(by: int) -> int { let n: int = this.n; this.n = n + by; return n; } } func f(p: P) -> P { return p; } func main() -> int { var p: P = P(2); p.next(1); let q: P = f(p); return q.n; }'
# A parameter with a struct is never null, so the case does not exist. Only the type is wrong.
design case_null_struct 'spec struct P { var n: int; } spec func f(p: P?) -> int { requires p == null; ensures result == 1; ensures result == 2; }' \
    'struct P { var n: int; } func f(p: P?) -> int { return 1; }'
# The methods of a class call each other without the vtable and without the invariants.
design contract_class 'spec trait Sized { func size(by: int) -> int { requires by > 0; ensures result >= by; } } spec class Box { var n: int; var name: string; weak var owner: Box?; invariant this.n > 0; constructor(n: int) { requires n > 0; ensures this.n == n; } func next(by: int) -> int { writes { this.n } requires by > 0; ensures this.n == old(this.n) + by; ensures result == old(this.n); } func twice(by: int) -> Box { writes { this.n } ensures result.n > by; } func plain(); func down(k: int) -> int { requires k >= 0; ensures result == 0; } } spec impl Sized for Box { func size(by: int) -> int { ensures result == this.n + by; } } spec class Empty { var n: int; invariant this.n == 0; } spec func f(b: Box) -> Box { requires b.n < 9; ensures result.n == old(b.n); } spec func g(s: any Sized) -> int { ensures result > 2; }' \
    'trait Sized { func size(by: int) -> int; } class Empty { var n: int; } class Box { var n: int; var name: string; weak var owner: Box?; constructor(n: int) { this.n = n; this.name = "b"; } } impl Box { func next(by: int) -> int { let n: int = this.n; this.n = n + by; return n; } func twice(by: int) -> Box { this.next(by); this.next(by); this.plain(); return this; } func plain() { this.down(1); } func down(k: int) -> int { if (k == 0) { return 0; } return this.down(k - 1); } } impl Sized for Box { func size(by: int) -> int { return this.n + by; } } func f(b: Box) -> Box { return b; } func g(s: any Sized) -> int { return s.size(1); } func main() -> int { let e: Empty = Empty(); let b: Box = Box(2); b.next(1); let c: Box = f(b.twice(2)); return c.size(1) + g(c) + Box(1).next(3) + e.n; }'

# The same file by other paths, and one that is not below the current folder.
outside=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp" "$outside"' EXIT
printf 'import "lib/first.dorothy"; import "example/primes.dorothy"; func f() { + }' >"$outside/outside.dorothy"
mkdir "$outside/lib" && printf 'func first() { }' >"$outside/lib/first.dorothy"

# compare <stage> <folder>...: these programs and those of the repository, and some by other paths.
compare() {
    stage=$1
    shift
    sh selfhost/compare.sh --stage "$stage" "$dorothy" "$tmp/dorothy.exe" example frameworks selfhost "$@" \
        "$root/$tmp/programs/import_folders.dorothy" "./$tmp/programs/lib/../import_wrong.dorothy" \
        "$outside/outside.dorothy" "$outside/lib/first.dorothy"
}

# The tests of the language, as far as this version goes: all of them, also in a job of the CI. They
# take about as long as the rest of this part. The stage 'run' also covers the syntax, but not in the
# programs for the verifier.
language() {
    sh tests/language_test.sh --stage syntax --jobs 1 "$tmp/dorothy.exe" $(grep -l '^--- verify' tests/language/*.txt) || return 1
    sh tests/language_test.sh --stage run --jobs 1 "$tmp/dorothy.exe"
}
if in_this_shard 1; then
    language >"$tmp/language.log" 2>&1 &
    language=$!
    show_checks # before there is a third one at the same time
    # This also compares the errors.
    compare ir || failed=1
    # What the check finds out about the programs of the repository, where almost none has a mistake.
    sh selfhost/compare.sh --stage code-facts "$dorothy" "$tmp/dorothy.exe" || failed=1
    sh selfhost/compare.sh --stage errors "$dorothy" "$tmp/dorothy.exe" "$tmp/types" || failed=1
    compare tokens "$tmp/characters" || failed=1
    compare ast "$tmp/characters" "$tmp/programs" || failed=1
    for stage in tokens ast; do
        "$dorothy" --emit-$stage "$tmp/missing.dorothy" >"$tmp/want" 2>&1
        "$tmp/dorothy.exe" --emit-$stage "$tmp/missing.dorothy" >"$tmp/log" 2>&1
        code=$?
        if [ "$code" -ne 1 ] || ! cmp -s "$tmp/want" "$tmp/log"; then
            failed=1
            echo "FAILED: --emit-$stage with a file that does not exist (exit code $code)"
            cat "$tmp/want" "$tmp/log"
        fi
    done
    wait "$language" || failed=1
    cat "$tmp/language.log"
fi
in_this_shard 4 || finish

# ===== Designs, contracts and commands =====

# Most of the other tests of the language. The other files of a program are not programs. This also
# compares the errors.
sh tests/language_test.sh --stage syntax --jobs 1 --keep "$tmp/designs" "$tmp/dorothy.exe" \
    tests/language/spec.txt tests/language/spec_settings.txt tests/language/contract*.txt \
    tests/language/flow.txt tests/language/relation.txt || failed=1
sh selfhost/compare.sh --stage contracts "$dorothy" "$tmp/dorothy.exe" \
    example/class_demo.dorothy example/trait_demo.dorothy example/spec_demo "$tmp"/designs/*/main.dorothy "$tmp/types" || failed=1
# The commands and the options. `dorothy check` cannot follow recursive functions yet, which
# counts as unsupported (3). See #324.
sh tests/language_test.sh --stage commands --jobs 1 "$tmp/dorothy.exe"
[ $? -eq 3 ] || failed=1
sh tests/cli_test.sh "$tmp/dorothy.exe" || failed=1
# What the verifier asks the prover, how much it proves, and what a build makes of that. Recursive
# functions are missing (3). See #324. Z3 would make the result depend on what is installed.
# Not all stages have all programs, because it takes long on Windows to start that many processes.
sh tests/language_test.sh --stage syntax --jobs 1 --keep "$tmp/contracts" "$tmp/dorothy.exe" \
    tests/language/contract_call.txt tests/language/contract_array.txt tests/language/contract_pointer.txt \
    tests/language/contract_real.txt tests/language/contract_overflow.txt tests/language/contract_quantifier.txt \
    tests/language/contract_loop.txt tests/language/contract_termination.txt || failed=1
DOROTHY_Z3=off sh selfhost/compare.sh --stage conditions --stage summary \
    "$dorothy" "$tmp/dorothy.exe" example "$tmp"/contracts/*/main.dorothy
[ $? -eq 3 ] || failed=1
case $entry in main_windows) built=$tmp/contracts ;; *) built=$tmp/designs ;; esac
DOROTHY_Z3=off sh selfhost/compare.sh --stage verify "$dorothy" "$tmp/dorothy.exe" \
    example "$built"/*/main.dorothy "$tmp/types"
[ $? -eq 3 ] || failed=1
finish
