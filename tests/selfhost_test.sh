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

# program <name> <text>: a program for the tokens that is not a good file to keep in the repository.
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

sh selfhost/compare.sh --stage tokens "$dorothy" "$tmp/dorothy.exe" example frameworks selfhost "$tmp/programs" || failed=1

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
