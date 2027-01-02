#!/bin/sh
# Runs the programs in tests/language/ with a compiler, and compares what they do with what
# is written there. The compiler can be the one in C++ or the one in Dorothy. From the
# repository root:
#   sh tests/language_test.sh dist/dorothy
# docs/spec/language-tests.md describes the files and the stages.
export LC_ALL=C
export DOROTHY_Z3=off # the result must not depend on whether there is a Z3

usage() {
    cat <<'END'
Usage: sh tests/language_test.sh [options] <dorothy> [<file>]...

Without a file, the tests are all in tests/language.

Options:
  --stage <stage>   How far to go; repeat it for more (default: syntax, run, verify and commands)
                      syntax    read each program, without checking types
                      errors    compile each program to LLVM IR, and compare the errors
                      run       the same, and also build and run the programs; needs clang
                      verify    only the tests that prove contracts, in the same way as 'run'
                      commands  only the tests of other commands, such as 'dorothy check'
  --missing <regex> Count a program as unsupported if it should give an error that matches this
                    extended regular expression and the compiler reports none
  --jobs <number>   How many processes to use at the same time (default: 2)
  --keep <folder>   Keep the programs and all output in this folder, which must be new
  --help            Show this help

With GTEST_TOTAL_SHARDS and GTEST_SHARD_INDEX, as for GoogleTest, only that part of the
programs is used.

A compiler that cannot do something yet ends with an error '... is not supported yet'. Such a
program counts as 'unsupported', and not as passed. If it has a mistake that the compiler should
find, the program is shown.

Exit code: 0 when everything passed, 1 when something failed, 2 for a mistake in the call or
in a file, 3 when nothing failed but something is unsupported
END
}

fail() {
    echo "language_test.sh: $*" >&2
    exit 2
}

stages=
missing=
jobs=2
keep=
while [ $# -gt 0 ]; do
    case $1 in
        --stage)
            case ${2-} in
                syntax | errors | run | verify | commands) stages="$stages $2" ;;
                *) fail "--stage needs syntax, errors, run, verify or commands" ;;
            esac
            shift 2 ;;
        --missing)
            [ -n "${2-}" ] || fail "--missing needs a regular expression"
            missing=$2
            shift 2 ;;
        --jobs)
            case ${2-} in '' | *[!0-9]* | 0*) fail "--jobs needs a number" ;; esac
            jobs=$2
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
[ $# -ge 1 ] || fail "a compiler is needed; see --help"
dorothy=$(command -v "$1") || fail "cannot run '$1'"
case $dorothy in
    /* | ?:*) ;;
    *) dorothy=$PWD/$dorothy ;; # each program is compiled in its own folder
esac
shift
[ $# -gt 0 ] || set -- tests/language/*.txt
for file in "$@"; do [ -f "$file" ] || fail "no such file: '$file'"; done
[ -n "$stages" ] || stages='syntax run verify commands'

if [ -n "$keep" ]; then
    mkdir "$keep" || exit 2
    work=$(cd "$keep" && pwd)
else
    work=$(mktemp -d) || exit 2
    trap 'rm -rf "$work"' EXIT
    trap 'exit 2' HUP INT TERM
fi
tab='	'
mkdir "$work/.git" # a program without settings must not find those of a folder above

# ===== Read the files =====

# Writes each program to $work/<number>/main.dorothy, next to what is expected of it, and one
# line for it to $work/plan: number, place, kind, exit code, flags, name.
# The kind is 'run', 'command', or the stage of its error: 'syntax' or 'errors'.
awk -v work="$work" '
function fail(message) {
    print "language_test.sh: " FILENAME ":" FNR ": " message >"/dev/stderr"
    failed = 1
    exit 2
}

# The text with the values of the parameters. `@` comes first, because its value can use the others.
function fill(text,    out, key) {
    if (!params || index(text, "@") == 0) return text
    if ("" in value) {
        out = ""
        while (match(text, /@([^A-Z0-9]|$)/)) {
            out = out substr(text, 1, RSTART - 1) value[""]
            text = substr(text, RSTART + 1)
        }
        text = out text
    }
    if ("T" in value) {
        out = ""
        while (match(text, /@[0-9]+/)) {
            out = out substr(text, 1, RSTART - 1) substr(text, RSTART + 1, RLENGTH - 1) \
                  (value["T"] == "float" || value["T"] == "double" ? ".0" : "")
            text = substr(text, RSTART + RLENGTH)
        }
        text = out text
    }
    out = ""
    while (match(text, /@[A-Z]+/)) {
        key = substr(text, RSTART + 1, RLENGTH - 1)
        if (!(key in value)) fail("\"" name "\" has no values for @" key " in: " text)
        out = out substr(text, 1, RSTART - 1) value[key]
        text = substr(text, RSTART + RLENGTH)
    }
    return out text
}

# Blank lines at the end of a part only separate it from the next one.
function trim(text) {
    sub(/\n[ \t\n]*$/, "\n", text)
    return text == "\n" ? "" : text
}

function add(text) {
    content[++contents] = text
    return contents
}

function add_file(path, text) {
    written[++files] = path
    text_of[files] = add(text)
}

# One program, with a value for each parameter. `line` is where its last value is written.
function program(line,    i, n, label, folder, options) {
    n = ++programs
    folder = work "/" n
    folders[++folder_count] = folder
    label = name
    for (i = 1; i <= params; i++)
        if (param[i] in value) label = label (label == name ? " [" : ", ") "@" param[i] " = " value[param[i]]
    if (params) label = label "]"
    for (i = 1; i <= shared; i++) add_file(folder "/" shared_name[i], shared_text[i])
    for (i = 1; i <= own; i++) {
        add_file(folder "/" own_name[i], fill(trim(own_text[i])))
        if (own_name[i] ~ /\//) {
            folders[++folder_count] = folder "/" own_name[i]
            sub(/\/[^\/]*$/, "", folders[folder_count])
        }
    }
    add_file(folder "/main.dorothy", fill(trim(source)))
    # `@` starts a name in the IR.
    for (i = 1; i <= results; i++)
        add_file(folder "/want." result_name[i], result_name[i] ~ /ir$/ ? trim(result_text[i]) : fill(trim(result_text[i])))
    if (command != "") add_file(folder "/command", fill(command) "\n")
    options = flags
    if (mode != "") options = options (options == "" ? "" : ",") mode
    if (mode == "verify" && !run) options = options ",not run"
    plan = plan n "\t" place ":" line "\t" (command != "" ? "command" : error_stage == "" ? "run" : error_stage) "\t" \
           exit_code + 0 "\t" (options == "" ? "-" : options) "\t" label "\n"
}

# Whether the program contains the parameter.
function contains(key,    i, text) {
    text = source
    for (i = 1; i <= own; i++) text = text own_text[i]
    if ("" in value) text = text value[""]
    if (key == "T") return text ~ /@(T([^A-Z]|$)|[0-9])/
    return text ~ ("@" key "([^A-Z0-9]|$)")
}

# Every combination of the values waits for what is expected.
function combine(i,    j, line) {
    if (i > params) {
        waiting_count++
        line = first_line
        for (j = 1; j <= params; j++) {
            if (!(param[j] in value)) continue
            waiting_value[waiting_count, param[j]] = value[param[j]]
            if (value_line[param[j]] > line) line = value_line[param[j]]
        }
        waiting_line[waiting_count] = line
        return
    }
    if (!contains(param[i])) { delete value[param[i]]; combine(i + 1); return }
    used[param[i]]
    for (j = 1; j <= choices[param[i]]; j++) {
        value[param[i]] = choice[param[i], j]
        value_line[param[i]] = choice_line[param[i], j]
        combine(i + 1)
    }
}

# What the lines before this one say is complete.
function flush(    i, j) {
    if (name == "") return
    run = exit_code != "" || "output" in expected
    if (error_stage != "" && (run || flags != "" || results != 1))
        fail("a program with an error is not run, so nothing else can be expected of \"" name "\"")
    if (flags ~ /not run/ && (run || flags ~ /,/))
        fail("nothing can be expected of \"" name "\", which is not run")
    if (command != "" && (error_stage != "" || flags != "" || mode != "" || results > ("output" in expected)))
        fail("only the output and the exit code of a command can be expected in \"" name "\"")
    if ("design" in expected) {
        if (run || results > 1 || command error_stage flags mode != "") fail("nothing else can be expected of the design \"" name "\"")
        command = "check"
        flags = "design"
    }
    if (accepted && (mode != "verify" || run || results || flags != ""))
        fail("\"--- accepted\" is for a program that is only verified, and nothing else can be expected of it")
    if (mode == "verify" && !run && flags != "")
        fail("\"" name "\" runs only with \"--- exit\" or \"--- output\"")
    combine(1)
    for (i = 1; i <= waiting_count; i++) {
        split("", value)
        for (j = 1; j <= params; j++)
            if ((i, param[j]) in waiting_value) value[param[j]] = waiting_value[i, param[j]]
        program(waiting_line[i])
    }
    waiting_count = results = accepted = waiting = 0
    split("", waiting_value)
    split("", expected)
    split("", fresh)
    exit_code = error_stage = flags = command = ""
    started = 1
}

function start_case(    i) {
    flush()
    for (i = 1; i <= params; i++) if (!(param[i] in used)) fail("\"" name "\" does not use @" param[i])
    name = mode = source = ""
    own = params = started = 0
    split("", used)
    split("", choices)
    split("", value)
}

function result(kind) {
    waiting = 0
    if (kind in expected) fail("the same thing is expected twice")
    expected[kind]
    result_name[++results] = kind
    result_text[results] = ""
    target = "result"
}

FNR == 1 { start_case(); shared = 0; target = "" }
{ sub(/\r$/, "") }
/^###/ { next }

/^===/ {
    start_case()
    target = ""
    if ($0 ~ /^=== file [^ ]+$/) {
        shared_name[++shared] = substr($0, 10)
        shared_text[shared] = ""
        target = "shared"
    } else if ($0 ~ /^=== [^ ]/) {
        name = substr($0, 5)
        if ((FILENAME, name) in names) fail("this file already has a test \"" name "\"")
        names[FILENAME, name]
        place = FILENAME
        first_line = FNR
        waiting = 1 # for something that is expected
        target = "source"
    } else fail("expected \"=== <name>\" or \"=== file <name>\"")
    next
}

/^---/ {
    if (name == "") fail("expected \"=== <name>\" before this line")
    target = ""
    if ($0 ~ /^--- @/) {
        if (!waiting) { flush(); waiting = 1 }
        match($0, /^--- @[A-Z]*/)
        key = substr($0, 6, RLENGTH - 5)
        rest = substr($0, RLENGTH + 1)
        whole = key != "" && rest ~ /^:( |$)/ # the rest of the line is one value
        rest = whole ? substr(rest, 3) : rest
        if (!whole && !sub(/^ /, "", rest) || !whole && rest == "") fail("expected a value after \"@" key "\"")
        # After the values of `@`, this starts the next ones.
        if (whole && (key in fresh || "" in fresh)) { combine(1); split("", fresh) }
        if (!(key in choices)) {
            # `@` comes first, because the other parameters can be used only in its values.
            param[++params] = key
            if (key == "") { param[params] = param[1]; param[1] = "" }
        }
        if (!(key in fresh)) choices[key] = 0
        fresh[key]
        count = 1
        words[1] = rest
        if (key != "" && !whole) count = split(rest, words, " ")
        for (i = 1; i <= count; i++) {
            choice[key, ++choices[key]] = words[i]
            choice_line[key, choices[key]] = FNR
        }
    } else if ($0 ~ /^--- file [^ ]+$/) {
        own_name[++own] = substr($0, 10)
        own_text[own] = ""
        target = "own"
    } else if ($0 ~ /^--- exit [0-9]+$/) { exit_code = substr($0, 10) + 0; waiting = 0 }
    else if ($0 ~ /^--- command [^ ]/) {
        if (!waiting) { flush(); waiting = 1 }
        command = substr($0, 13)
    }
    else if ($0 == "--- output") result("output")
    else if ($0 == "--- error") { result("error"); error_stage = "errors" }
    else if ($0 == "--- syntax error") { result("error"); error_stage = "syntax" }
    else if ($0 == "--- ir") result("ir")
    else if ($0 == "--- not in ir") result("not-ir")
    else if ($0 == "--- warning") result("warning")
    else if ($0 == "--- design") result("design")
    else if ($0 == "--- accepted") { accepted = 1; waiting = 0 }
    else if ($0 ~ /^--- (verify|contracts)$/) {
        if (started || mode != "" || !waiting) fail("\"" $0 "\" is about the whole test, and comes before what is expected")
        mode = substr($0, 5)
    }
    else if ($0 ~ /^--- (not run|vm|memory)$/) { flags = flags (flags == "" ? "" : ",") substr($0, 5); waiting = 0 }
    else fail("unknown line \"" $0 "\"")
    next
}

target == "source" { source = source $0 "\n"; next }
target == "own" { own_text[own] = own_text[own] $0 "\n"; next }
target == "shared" { shared_text[shared] = shared_text[shared] $0 "\n"; next }
target == "result" { result_text[results] = result_text[results] $0 "\n"; next }
/[^ \t]/ { fail("this line belongs to nothing") }

END {
    if (failed) exit 2
    start_case()
    make = "xargs mkdir -p"
    for (i = 1; i <= folder_count; i++) print "\"" folders[i] "\"" | make
    if (close(make) != 0) exit 2
    for (i = 1; i <= files; i++) {
        printf "%s", content[text_of[i]] >written[i]
        close(written[i])
    }
    printf "%s", plan >(work "/plan")
}' "$@" || exit 2
[ -s "$work/plan" ] || fail "no tests in the files"

# GoogleTest reads the same variables, so that each job of the CI runs a different part.
if [ -n "${GTEST_TOTAL_SHARDS-}" ]; then
    mv "$work/plan" "$work/whole-plan"
    awk -v parts="$GTEST_TOTAL_SHARDS" -v part="${GTEST_SHARD_INDEX:-0}" 'NR % parts == part' "$work/whole-plan" >"$work/plan"
fi

# ===== Compile =====

# in_parallel <function>: runs the function once for each job, with the number of the job.
in_parallel() {
    job=0
    pids=
    while [ "$job" -lt "$jobs" ]; do
        "$1" "$job" &
        pids="$pids $!"
        job=$((job + 1))
    done
    for pid in $pids; do wait "$pid" || exit 2; done
}

# options_of <stage> <flags>: the options for a program, without `--emit-llvm` for the VM. Most
# programs have no contracts, and their errors and IR do not depend on the verifier.
options_of() {
    case $1,$2, in
        syntax,*) echo --emit-ast ;;
        *,verify,*) echo --no-spec ;;
        *,contracts,*) echo --no-spec --no-verify ;;
        *) echo --no-spec --no-verify --no-contracts ;;
    esac
}

# belongs <kind> <flags>: whether the stage has something to do for a program.
belongs() {
    case $1,$2, in
        command,*) [ "$stage" = commands ] ;;
        *,verify,*) [ "$stage" = verify ] || [ "$stage" = syntax ] ;;
        *) [ "$stage" != verify ] && [ "$stage" != commands ] ;;
    esac
}

# capture <file> <command>...: the standard output, and then the standard error.
capture() {
    file=$1
    shift
    "$@" >"$file" 2>"$file.err" </dev/null
    captured=$?
    cat "$file.err" >>"$file"
    return "$captured"
}

compile() {
    turn=0
    while IFS=$tab read -r number place kind exit_code flags name; do
        turn=$((turn + 1))
        [ $((turn % jobs)) -eq "$1" ] && belongs "$kind" "$flags" || continue
        cd "$work/$number" || exit 2
        case $stage in
            commands)
                read -r options <command
                capture got-command "$dorothy" $options main.dorothy ;;
            syntax) "$dorothy" $(options_of syntax) main.dorothy >syntax.out 2>syntax.err </dev/null ;;
            *) "$dorothy" $(options_of "$stage" "$flags") --emit-llvm main.dorothy >"$stage.out" 2>"$stage.err" </dev/null ;;
        esac
        echo "$number $?"
    done <"$work/plan" >"$work/codes.$stage.$1"
}

# ===== Build and run =====

# Takes the numbers of some programs, and prints one module of LLVM IR with all of them. Its
# main() runs the program with the number in the first argument. That takes one run of clang
# instead of one for each program. The names of a program get its number, except that equal
# copies of the runtime become one.
merge() {
    awk -v work="$work" -v stage="$stage" -v memory="$1" '
    function name_at(line, at) {
        match(substr(line, at + 1), /^[A-Za-z0-9$._-]+/)
        return substr(line, at + 1, RLENGTH)
    }
    function is_runtime(name) { return name ~ /^(_dorothy_|struct\._dorothy_|\.str\.(empty|npe|bounds_err|division_err)$)/ }

    # Renames what the module defines. A text constant comes last in its line, and stays.
    function rename(line,    out, end, token) {
        end = ""
        if (match(line, / c"/)) { end = substr(line, RSTART); line = substr(line, 1, RSTART - 1) }
        out = ""
        while (match(line, /[@%][A-Za-z$._][A-Za-z0-9$._-]*/)) {
            token = substr(line, RSTART, RLENGTH)
            out = out substr(line, 1, RSTART - 1)
            if (token in defined) out = out substr(token, 1, 1) (is_runtime(substr(token, 2)) ? shared_prefix : prefix) substr(token, 2)
            else out = out token
            line = substr(line, RSTART + RLENGTH)
        }
        return out line end
    }

    {
        number = $1
        file = work "/" number "/" stage ".out"
        lines = 0
        split("", defined)
        while ((getline line <file) > 0) {
            sub(/\r$/, "", line)
            text[++lines] = line
            if (line ~ /^define /) defined["@" name_at(line, index(line, "@"))]
            else if (line ~ /^[@%]/) defined[substr(line, 1, 1) name_at(line, 1)]
        }
        close(file)

        # The runtime of this program, and whether another program has the same.
        runtime = ""
        inside = 0
        for (i = 1; i <= lines; i++) {
            line = text[i]
            if (line ~ /^define /) inside = is_runtime(name_at(line, index(line, "@")))
            part[i] = inside || (line ~ /^[@%]/ && is_runtime(name_at(line, 1)))
            if (line == "}") inside = 0
            if (part[i]) runtime = runtime line "\n"
        }
        prefix = "p" number "."
        new = !(runtime in runtimes)
        if (new) runtimes[runtime] = "r" number "."
        shared_prefix = runtimes[runtime]

        for (i = 1; i <= lines; i++) {
            line = text[i]
            if (line == "" || (part[i] && !new)) continue
            if (line ~ /^declare /) {
                name = name_at(line, index(line, "@"))
                if (name in declared) continue
                declared[name]
            } else if (line ~ /^define .*@main\(/) main[number] = line
            print_line(rename(line))
        }
        order[++count] = number
    }

    # For a memory test, the program counts its blocks and runs under AddressSanitizer.
    function print_line(line) {
        if (memory && line ~ /@(malloc|realloc|free)\(/) {
            sub(/@malloc\(/, "@counted_malloc(", line)
            sub(/@realloc\(/, "@counted_realloc(", line)
            sub(/@free\(/, "@counted_free(", line)
        }
        if (memory == "sanitize" && line ~ /^define /) sub(/ \{$/, " sanitize_address {", line)
        print line
    }

    END {
        if (!("atoi" in declared)) print "declare i32 @atoi(ptr)"
        print "define i32 @main(i32 %argc, ptr %argv) {"
        print "  %first = getelementptr ptr, ptr %argv, i64 1"
        print "  %text = load ptr, ptr %first"
        print "  %number = call i32 @atoi(ptr %text)"
        printf "  switch i32 %%number, label %%none ["
        for (i = 1; i <= count; i++) printf " i32 %d, label %%program%d", order[i], order[i]
        print " ]"
        print "none:"
        print "  ret i32 99"
        for (i = 1; i <= count; i++) {
            number = order[i]
            print "program" number ":"
            print "  %code" number " = call i32 @p" number ".main(" (main[number] ~ /@main\(\)/ ? "" : "i32 1, ptr %argv") ")"
            print "  ret i32 %code" number
        }
        print "}"
    }'
}

# build <folder> <flags>...: makes <folder>/program.exe of program.ll.
# A variable of a function is also one of its caller, which uses `folder` itself.
build() {
    built=$1
    shift
    clang -Wno-override-module "$@" "$built/program.ll" -o "$built/program.exe" $math 2>"$built/log"
}

# Each line of $work/batches is a folder with the numbers of its programs, and how to build it.
build_and_run() {
    job=$1
    turn=0
    while read -r folder mode; do
        turn=$((turn + 1))
        [ $((turn % jobs)) -eq "$job" ] || continue
        case $mode in
            memory) set -- $sanitize "$work/counting.c" ;;
            *) set -- "$mode" ;;
        esac
        parts=$folder
        if ! build "$folder" "$@"; then
            # Find the programs that clang rejects.
            parts=
            while read -r number; do
                mkdir "$folder/$number"
                echo "$number" >"$folder/$number/numbers"
                echo "$number" | merge "$(memory_of "$mode")" >"$folder/$number/program.ll"
                if build "$folder/$number" "$@"; then
                    parts="$parts $folder/$number"
                else
                    cp "$folder/$number/log" "$work/$number/got$mode"
                    echo "$number $mode build"
                fi
            done <"$folder/numbers"
        fi
        for part in $parts; do
            while read -r number; do
                capture "$work/$number/got$mode" "$part/program.exe" "$number"
                echo "$number $mode $?"
            done <"$part/numbers"
        done
    done <"$work/batches" >"$work/codes.native.$job"
}
memory_of() {
    [ "$1" != memory ] || { [ -n "$sanitize" ] && echo sanitize || echo count; }
}

run_on_vm() {
    turn=0
    while IFS=$tab read -r number place kind exit_code flags name; do
        turn=$((turn + 1))
        [ $((turn % jobs)) -eq "$1" ] || continue
        case ",$flags," in *,vm,*) belongs "$kind" "$flags" || continue ;; *) continue ;; esac
        cd "$work/$number" || exit 2
        capture got-vm "$dorothy" $(options_of run "$flags") main.dorothy
        result=$?
        # The compiler in Dorothy has no VM.
        ! tail -n 1 got-vm.err | tr -d '\r' | grep -q ' is not supported yet$' || result=none
        echo "$number -vm $result"
    done <"$work/plan" >"$work/codes.vm.$1"
}

# ===== Compare =====

# Prints the failures of a stage and the number of programs, and returns the exit code of this script.
judge() {
    cat "$work/codes.$stage".* "$work"/codes.native.* "$work"/codes.vm.* >"$work/codes" 2>/dev/null
    awk -F '\t' -v work="$work" -v stage="$stage" -v missing="$missing" '
    function read_lines(file, lines,    count, line) {
        count = 0
        while ((getline line <file) > 0) {
            sub(/\r$/, "", line)
            # What `dorothy check` says about Z3, which is always off here.
            if (line !~ /^(Z3 is turned off by |\{"code":"contract\.z3",)/) lines[++count] = line
        }
        close(file)
        while (count && lines[count] == "") count--
        return count
    }
    function problem(text) {
        if (!bad) print "FAILED: " place ": " name
        bad = 1
        print "  " text
    }
    # Shows the first line that is not as expected.
    function compare(what, wanted, lines,    i, last) {
        last = wanted > lines ? wanted : lines
        for (i = 1; i <= last; i++) {
            if (i <= wanted && i <= lines && want[i] == got[i]) continue
            problem(what ":")
            print "    expected: " (i <= wanted ? want[i] : "(nothing)")
            print "    got:      " (i <= lines ? got[i] : "(nothing)")
            return
        }
    }
    function contains(text,    i) {
        for (i = 1; i <= lines; i++) if (index(got[i], text)) return 1
        return 0
    }
    FILENAME == ARGV[1] {
        split($0, field, " ")
        if (field[3] == "") code[field[1]] = field[2]
        else { modes[field[1]] = modes[field[1]] " " field[2]; native[field[1], field[2]] = field[3] }
        next
    }
    {
        number = $1; place = $2; kind = $3; exit_code = $4; flags = $5; name = $6
        folder = work "/" number "/"
        if ((kind == "command" ? "commands" : stage == "syntax" ? stage : flags ~ /verify/ ? "verify" : stage == "errors" ? stage : "run") != stage) next
        total++
        bad = 0
        lines = read_lines(folder (kind == "command" ? "got-command" : stage) ".err", got)
        expect_error = kind == "syntax" || (kind == "errors" && stage != "syntax")
        cannot = code[number] != 0 && lines && got[lines] ~ / is not supported yet$/
        # `dorothy check` shows its errors on stdout, and then a summary.
        if (kind == "command") {
            shown = read_lines(folder "got-command", got)
            for (i = 1; i <= shown; i++) if (got[i] ~ /error(\[compile\]: |",).* is not supported yet("})?$/) cannot = 1
        }
        if (cannot) {
            unsupported++
            if (!expect_error) next
            read_lines(folder "want.error", want)
            print "UNSUPPORTED: " place ": " name
            print "  expected: " want[1]
            next
        }
        if (missing != "" && expect_error && code[number] == 0 && read_lines(folder "want.error", want) && want[1] ~ missing) {
            unsupported++
            next
        }
        if (flags == "design") { # what `dorothy check` says, except that there is no implementation
            wanted = read_lines(folder "want.design", want)
            lines = read_lines(folder "got-command", got)
            count = 0
            for (i = 1; i <= lines && got[i] !~ /^contracts: /; i++)
                if (got[i] !~ /^[^ ]+: unimplemented: /) got[++count] = got[i]
            if (i > lines) problem("the command did not reach its end")
            compare("the design", wanted, count)
            if (bad) failures++; else passed++
            next
        }
        if (kind == "command") {
            if (code[number] != exit_code) problem("exit code: " code[number] ", expected " exit_code)
            wanted = read_lines(folder "want.output", want)
            if (wanted) compare("the output", wanted, read_lines(folder "got-command", got))
            if (bad) failures++; else passed++
            next
        }

        # The errors or warnings: without the word "error" and the name of the main file.
        for (i = 1; i <= lines; i++) {
            if (i == 1) sub(/^error: /, "", got[i])
            sub(/^main\.dorothy:/, "", got[i])
        }
        wanted = expect_error || stage != "syntax" ? read_lines(folder (expect_error ? "want.error" : "want.warning"), want) : 0
        if (expect_error && code[number] == 0) problem("the compiler reports no error, expected: " want[1])
        else {
            compare(code[number] ? "the errors" : "the warnings", wanted, lines)
            if (code[number] != expect_error) problem("exit code of the compiler: " code[number] ", expected " expect_error + 0)
        }

        if (stage != "syntax" && !expect_error && !bad) {
            wanted = read_lines(folder "want.ir", want)
            unwanted = read_lines(folder "want.not-ir", not_want)
            lines = wanted || unwanted || stage == "verify" ? read_lines(folder stage ".out", got) : 0
            for (i = 1; i <= wanted; i++) if (!contains(want[i])) problem("not in the IR: " want[i])
            for (i = 1; i <= unwanted; i++) if (contains(not_want[i])) problem("in the IR: " not_want[i])
            # A check stays in the program exactly when there is a warning about it.
            if (stage == "verify" && !wanted && !unwanted) {
                i = contains("\047 does not hold")
                wanted = read_lines(folder "want.warning", want)
                for (j = 1; j <= wanted && !index(want[j], "when the program runs"); j++) { }
                if (i && j > wanted) problem("the program checks a contract, but there is no warning about it")
                if (!i && j <= wanted) problem("the program does not check the contract that the warning is about")
            }
        }
        if ((stage == "run" || stage == "verify") && kind == "run" && flags !~ /not run/ && !bad) {
            count = split(modes[number], mode, " ")
            if (count != (flags ~ /memory/ ? 3 : 2) + (flags ~ /vm/ ? 1 : 0)) problem("the program did not run")
            for (i = 1; i <= count; i++) {
                result = native[number, mode[i]]
                if (result == "none") continue
                how = mode[i] == "-vm" ? "the VM" : "the program (" mode[i] ")"
                lines = read_lines(folder "got" mode[i], got)
                if (mode[i] == "-vm") { # it also prints the warnings, and no output here comes before them
                    unwanted = read_lines(folder "want.warning", want)
                    for (j = 1; j <= lines; j++) got[j] = got[j + unwanted]
                    lines -= unwanted
                }
                if (result == "build") { problem("clang rejects the IR (" mode[i] "): " got[1]); continue }
                if (result != exit_code) problem("exit code of " how ": " result ", expected " exit_code)
                wanted = read_lines(folder "want.output", want)
                compare("the output of " how, wanted, lines)
            }
        }
        if (bad) failures++; else passed++
    }
    END {
        printf "%s: %d programs, %d passed, %d failed%s\n", stage, total, passed, failures, \
               (unsupported ? ", " unsupported " unsupported" : "")
        exit failures ? 1 : unsupported ? 3 : 0
    }' "$work/codes" "$work/plan"
}

status=0
for stage in $stages; do
    options=$(options_of "$stage" "$stage")
    [ "$stage" = syntax ] || options="$options --emit-llvm"
    # A compiler that does not know the options must not count as one that reports errors. One that
    # cannot do the whole stage yet says so, and then each program counts as unsupported.
    mkdir -p "$work/probe"
    echo 'func main() -> int { return 0; }' >"$work/probe/main.dorothy"
    [ "$stage" = commands ] || (cd "$work/probe" && "$dorothy" $options main.dorothy >out 2>err </dev/null) ||
        tail -n 1 "$work/probe/err" | tr -d '\r' | grep -q ' is not supported yet$' || {
        head -n 5 "$work/probe/err" >&2
        fail "'$dorothy' cannot do the stage '$stage'"
    }
    rm -f "$work"/codes.native.* "$work"/codes.vm.*
    in_parallel compile

    if [ "$stage" = run ] || [ "$stage" = verify ]; then
        command -v clang >/dev/null || fail "the stage '$stage' needs clang"
        math=-lm
        ! clang --version | grep -q windows || math=
        # Freed memory gets other values, so that using it changes the result.
        export MALLOC_PERTURB_=165 MallocScribble=1 ASAN_OPTIONS=detect_leaks=0
        # Counts the blocks of memory: after the program, none may be left.
        cat >"$work/counting.c" <<'END'
#include <stdio.h>
#include <stdlib.h>
static long blocks;
void *counted_malloc(long size) { blocks++; return malloc(size); }
void *counted_realloc(void *block, long size) { if (!block) blocks++; return realloc(block, size); }
void counted_free(void *block) { if (block) blocks--; free(block); }
__attribute__((destructor)) static void report(void) {
    if (blocks) fprintf(stderr, "%ld blocks of memory are not freed\n", blocks);
}
END
        sanitize=-fsanitize=address
        echo 'int main(void) { return 0; }' >"$work/probe/main.c"
        clang $sanitize "$work/probe/main.c" -o "$work/probe/main.exe" 2>/dev/null &&
            "$work/probe/main.exe" || sanitize=

        # The programs that compiled, in groups of 100, each with and without optimization.
        rm -rf "$work/build"
        mkdir "$work/build"
        cat "$work/codes.$stage".* >"$work/codes"
        awk '
            FILENAME == ARGV[1] { if ($2 == 0) ok[$1]; next }
            { split($0, field, "\t") }
            field[3] != "run" || field[5] ~ /not run/ || !(field[1] in ok) { next }
            {
                print field[1], "group" int(merged / 100)
                merged++
                if (field[5] ~ /memory/) print field[1], "memory"
            }' "$work/codes" "$work/plan" >"$work/groups"
        : >"$work/batches"
        for group in $(awk '!seen[$2]++ { print $2 }' "$work/groups"); do
            for mode in -O0 -O2; do
                [ "$group" != memory ] || mode=memory
                folder=$work/build/$group$mode
                mkdir "$folder"
                awk -v group="$group" '$2 == group { print $1 }' "$work/groups" >"$folder/numbers"
                echo "$folder $mode" >>"$work/batches"
                merge "$(memory_of "$mode")" <"$folder/numbers" >"$folder/program.ll"
                [ "$group" != memory ] || break
            done
        done
        in_parallel build_and_run
        in_parallel run_on_vm
    fi

    judge
    code=$?
    case $status$code in 0* | 31) status=$code ;; esac
done
exit "$status"
