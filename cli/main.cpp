/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>
#ifdef _WIN32
#include <direct.h>
#endif

#include "../include/check.hpp"
#include "../include/condition_text.hpp"
#include "../include/cpu.hpp"
#include "../include/graph.hpp"
#include "../include/lexer.hpp"
#include "../include/lint.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "../include/syntax_dump.hpp"

using std::cerr;
using std::cin;
using std::cout;
using std::endl;
using std::ifstream;
using std::ofstream;
using std::string;

int print(int sp, Cell *_memory) {
    cout << _memory[sp];
    return 0;
}

int nl(int sp, Cell *_memory) {
    cout << endl;
    return 0;
}

int put(int sp, Cell *_memory) {
    cout << static_cast<char>(_memory[sp]);
    return 0;
}

int input(int sp, Cell *_memory) {
    cin >> _memory[sp + 1];
    return 0;
}

// The release workflow sets this to the version of the tag, such as "0.0.8".
#ifndef DOROTHY_VERSION
#define DOROTHY_VERSION "dev"
#endif

enum class Target { NONE, WIN, LINUX, MACOS };

static Target parse_target(const char *s) {
    string t(s);
    if (t == "win")   return Target::WIN;
    if (t == "linux") return Target::LINUX;
    if (t == "macos") return Target::MACOS;
    return Target::NONE;
}

static const char *get_triple(Target t) {
    switch (t) {
        case Target::WIN:   return "x86_64-w64-mingw32";
        case Target::LINUX: return "x86_64-pc-linux-gnu";
        case Target::MACOS: return "arm64-apple-macosx12.0";
        default:            return nullptr;
    }
}

static const char *get_exe_ext(Target t) {
    return (t == Target::WIN) ? ".exe" : "";
}

static string find_tool(const char *candidates[]) {
    const char *prefix = getenv("LLVM_PREFIX");
    if (prefix) {
        // candidates[0] の basename だけ LLVM_PREFIX 配下に探す
        string path = string(prefix) + "/bin/" + candidates[0];
        if (access(path.c_str(), X_OK) == 0) return path;
    }
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) return candidates[i];
    }
    return candidates[0];  // fall back to PATH lookup
}

static string find_llvm_clang() {
    static const char *candidates[] = {
        "/opt/homebrew/opt/llvm/bin/clang",  // macOS ARM64 (Homebrew)
        "/usr/local/opt/llvm/bin/clang",      // macOS Intel (Homebrew)
        "/usr/lib/llvm/bin/clang",            // Arch Linux
        "/usr/bin/clang",                      // Ubuntu / Fedora / RHEL
        "/usr/local/bin/clang",               // manual install
        nullptr,
    };
    const char *prefix = getenv("LLVM_PREFIX");
    if (prefix) {
        string path = string(prefix) + "/bin/clang";
        if (access(path.c_str(), X_OK) == 0) return path;
    }
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) return candidates[i];
    }
    return "clang";
}

static string find_llc() {
    const char *prefix = getenv("LLVM_PREFIX");
    if (prefix) {
        string path = string(prefix) + "/bin/llc";
        if (access(path.c_str(), X_OK) == 0) return path;
    }
    static const char *candidates[] = {
        "/opt/homebrew/opt/llvm/bin/llc",  // macOS ARM64 (Homebrew)
        "/usr/local/opt/llvm/bin/llc",      // macOS Intel (Homebrew)
        "/usr/lib/llvm/bin/llc",            // Arch Linux
        "/usr/bin/llc",                      // Ubuntu / Fedora / RHEL
        "/usr/local/bin/llc",               // manual install
        nullptr,
    };
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) return candidates[i];
    }
    return "llc";
}

static string find_mingw_gcc() {
    static const char *candidates[] = {
        "/opt/homebrew/bin/x86_64-w64-mingw32-gcc",  // macOS (Homebrew)
        "/usr/bin/x86_64-w64-mingw32-gcc",             // Ubuntu / Debian
        "/usr/local/bin/x86_64-w64-mingw32-gcc",       // manual install
        nullptr,
    };
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) return candidates[i];
    }
    return "x86_64-w64-mingw32-gcc";
}

// The name of a file without its folder and extension. Elsewhere than on Windows,
// '\' can be part of a name.
static string file_stem(const string &path) {
#ifdef _WIN32
    size_t slash = path.find_last_of("/\\:");
#else
    size_t slash = path.rfind('/');
#endif
    size_t dot   = path.rfind('.');
    size_t start = (slash == string::npos) ? 0 : slash + 1;
    if (dot != string::npos && dot > start)
        return path.substr(start, dot - start);
    return path.substr(start);
}

// Whether the program calls OpenGL: a function named like glClear that the
// program itself does not define. Looking for "@gl" is not enough, because a
// header declares every function it has, and Dorothy functions such as
// glinda_key_down or the user's own glSetup have the same prefix.
static bool calls_opengl(const string &ir) {
    std::set<string> defined, called;
    std::istringstream lines(ir);
    string line;
    while (getline(lines, line)) {
        bool is_definition = line.rfind("define ", 0) == 0;
        size_t call = line.rfind("  ", 0) == 0 ? line.find(" call ") : string::npos;
        if (!is_definition && call == string::npos) continue;
        // The first '@' is the function; those after it are arguments.
        size_t at = line.find('@', is_definition ? 0 : call);
        if (at == string::npos) continue;
        string name = line.substr(at + 1, line.find('(', at) - at - 1);
        // See add_opengl_lookup()
        if (name == "wglGetProcAddress") return true;
        if (name.size() > 2 && name.compare(0, 2, "gl") == 0 && name[2] >= 'A' && name[2] <= 'Z')
            (is_definition ? defined : called).insert(name);
    }
    for (auto &name : called)
        if (!defined.count(name)) return true;
    return false;
}

// Whether the code uses a name that starts with this prefix, such as "@SDL_". A header
// declares every function it has, and a text of the program can have the prefix too; only
// the lines of instructions are indented.
static bool uses_names(const string &ir, const string &prefix) {
    for (size_t at = ir.find(prefix); at != string::npos; at = ir.find(prefix, at + 1)) {
        size_t end = ir.rfind('\n', at);
        if (ir.compare(end == string::npos ? 0 : end + 1, 2, "  ") == 0) return true;
    }
    return false;
}

// Target::NONE is the machine that runs dorothy.
static Target actual_target(Target target) {
    if (target != Target::NONE) return target;
#if defined(_WIN32)
    return Target::WIN;
#elif defined(__APPLE__)
    return Target::MACOS;
#else
    return Target::LINUX;
#endif
}

// opengl32.dll has only the functions of OpenGL 1.1. The newer ones belong to the
// driver, and a program has to ask for their addresses while it runs. So for
// Windows, each OpenGL function imported by name (import glCreateShader;) becomes
// a function that looks up the real one and passes the arguments on as they are.
// It returns 0 if there is none. Linux and macOS link these functions directly.
static string add_opengl_lookup(const string &ir, Target target) {
    if (actual_target(target) != Target::WIN) return ir;
    const string start = "declare i64 @gl", end = "(...)";
    std::ostringstream out, functions;
    std::istringstream lines(ir);
    string line;
    while (getline(lines, line)) {
        bool imported = line.size() > start.size() + end.size() && line.rfind(start, 0) == 0 &&
                        line.compare(line.size() - end.size(), end.size(), end) == 0 &&
                        line[start.size()] >= 'A' && line[start.size()] <= 'Z';
        if (!imported) {
            out << line << "\n";
            continue;
        }
        size_t at = line.find('@') + 1;
        string name = line.substr(at, line.size() - end.size() - at);
        functions << "@_dorothy_gl_name." << name << " = private constant [" << name.size() + 1
                  << " x i8] c\"" << name << "\\00\"\n"
                  << "define internal i64 @" << name << "(...) {\n"
                  << "  %f = call ptr @_dorothy_gl_lookup(ptr @_dorothy_gl_name." << name << ")\n"
                  << "  %missing = icmp eq ptr %f, null\n"
                  << "  br i1 %missing, label %none, label %found\n"
                  << "none:\n"
                  << "  ret i64 0\n"
                  << "found:\n"
                  << "  %r = musttail call i64 (...) %f(...)\n"
                  << "  ret i64 %r\n"
                  << "}\n";
    }
    if (functions.str().empty()) return ir;
    // The header of Windows may have declared them already
    for (const char *declaration : {"declare ptr @wglGetProcAddress(ptr)", "declare ptr @GetModuleHandleA(ptr)",
                                    "declare ptr @GetProcAddress(ptr, ptr)"})
        if (ir.find(declaration) == string::npos) out << declaration << "\n";
    // Some drivers say 1, 2, 3 or -1 instead of null. The functions of OpenGL 1.1
    // are found only in opengl32.dll.
    out << "@_dorothy_gl_library = private constant [13 x i8] c\"opengl32.dll\\00\"\n"
        << "define internal ptr @_dorothy_gl_lookup(ptr %name) {\n"
        << "  %f = call ptr @wglGetProcAddress(ptr %name)\n"
        << "  %n = ptrtoint ptr %f to i64\n"
        << "  %n1 = add i64 %n, 1\n"
        << "  %found = icmp ugt i64 %n1, 4\n"
        << "  br i1 %found, label %driver, label %library\n"
        << "driver:\n"
        << "  ret ptr %f\n"
        << "library:\n"
        << "  %dll = call ptr @GetModuleHandleA(ptr @_dorothy_gl_library)\n"
        << "  %old = call ptr @GetProcAddress(ptr %dll, ptr %name)\n"
        << "  ret ptr %old\n"
        << "}\n"
        << functions.str();
    return out.str();
}

// The linker flags for OpenGL.
static const char *opengl_libs(Target target) {
    switch (actual_target(target)) {
        case Target::WIN:   return " -lopengl32";
        case Target::MACOS: return " -framework OpenGL";
        default:            return " -lGL";
    }
}

// A new folder in the temporary folder of the OS for the intermediate files of one
// build. Its name is unique, so several builds can run at the same time. The
// destructor deletes it.
class BuildFolder {
    string _parent, _path;

 public:
    BuildFolder() {
#ifdef _WIN32
        // The narrow functions, because system() passes these paths to the tools.
        const char *parent = getenv("TEMP");
        if (!parent || !*parent) parent = getenv("TMP");
        _parent = parent && *parent ? parent : ".";
        string prefix = _parent + "/dorothy_" + std::to_string(getpid()) + "_";
        for (int i = 0; _path.empty(); i++) {
            string path = prefix + std::to_string(i);
            if (_mkdir(path.c_str()) == 0) _path = path;
            else if (errno != EEXIST) break;
        }
#else
        const char *parent = getenv("TMPDIR");
        _parent = parent && *parent ? parent : "/tmp";
        string path = _parent + "/dorothy_XXXXXX";
        if (mkdtemp(&path[0])) _path = path;
#endif
    }
    BuildFolder(const BuildFolder &) = delete;
    BuildFolder &operator=(const BuildFolder &) = delete;
    ~BuildFolder() {
        if (_path.empty()) return;
        remove(ir_file().c_str());
        remove(obj_file().c_str());
        rmdir(_path.c_str());
    }

    const string &parent() const { return _parent; }
    string ir_file() const { return _path + "/program.ll"; }
    string obj_file() const { return _path + "/program.obj"; }

    // Returns false if the folder or the file could not be written.
    bool write_ir(const string &ir) const {
        if (_path.empty()) return false;
        ofstream file(ir_file());
        file << ir;
        file.close();
        return !file.fail();
    }
};

static int compile_windows(const string &ir_file, const string &obj_file,
                           const string &out_file) {
    // Step 1: IR -> COFF object via llc
    string llc_cmd = find_llc() +
                     " --mtriple=x86_64-w64-mingw32" +
                     " -filetype=obj" +
                     " -o \"" + obj_file +
                     "\" \"" + ir_file + "\"";
    if (system(llc_cmd.c_str()) != 0) return 1;

    string extra_libs = "";
    ifstream ifs(ir_file);
    string content((std::istreambuf_iterator<char>(ifs)),
                   (std::istreambuf_iterator<char>()));
    if (uses_names(content, "@SDL_")) {
        extra_libs = " -lmingw32 -lSDL2main -lSDL2";
    }
    if (uses_names(content, "@TTF_")) extra_libs += " -lSDL2_ttf";
    if (calls_opengl(content)) extra_libs += opengl_libs(Target::WIN);

    // Step 2: COFF object -> .exe via MinGW-w64 GCC
    string gcc_cmd = find_mingw_gcc() +
                     " -o \"" + out_file +
                     "\" \"" + obj_file + "\"" +
                     extra_libs;
    return system(gcc_cmd.c_str()) == 0 ? 0 : 1;
}

static int compile_unix(const string &ir_file, const string &out_file,
                         Target target) {
    string extra_libs = "";
    ifstream ifs(ir_file);
    string content((std::istreambuf_iterator<char>(ifs)),
                   (std::istreambuf_iterator<char>()));
    if (uses_names(content, "@SDL_")) {
        FILE *fp = popen("sdl2-config --libs 2>/dev/null", "r");
        if (fp) {
            char buf[512];
            if (fgets(buf, sizeof(buf), fp)) {
                string s(buf);
                while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
                if (!s.empty()) extra_libs = " " + s;
            }
            pclose(fp);
        }
        if (extra_libs.empty()) {
            extra_libs = " -lSDL2";
        }
    }
    if (uses_names(content, "@TTF_")) extra_libs += " -lSDL2_ttf";
    if (calls_opengl(content)) extra_libs += opengl_libs(target);
    // `%` of real numbers becomes a call of fmod. Windows has it in the C library.
#ifdef _WIN32
    if (target != Target::NONE)
#endif
    extra_libs += " -lm";

    string cmd = find_llvm_clang() +
                 (target == Target::NONE ? "" : string(" --target=") + get_triple(target)) +
                 " -Wno-override-module" +
                 " -o \"" + out_file +
                 "\" \"" + ir_file + "\"" +
                 extra_libs;
    return system(cmd.c_str()) == 0 ? 0 : 1;
}

static const char kUsage[] =
    R"(Usage:
  dorothy [options] <file>                  Run <file> on the built-in VM
  dorothy check [options] <file>            Report problems and run each example
  dorothy lint [--json] <file>              Report code that breaks the style rules
  dorothy graph [--focus <name>]... <file>  Print the specs as a Mermaid flowchart
  dorothy graph --flow <name> <file>        Print a flow as a Mermaid state diagram
  dorothy graph --relation <name> <file>    Print a relation as a Mermaid ER diagram

Options:
  -h, --help             Show this help
  -v, --version          Show the version
  --emit-llvm            Print LLVM IR instead of running the program
  -t, --target <target>  Build an executable for win, linux or macos
  --no-contracts         Leave out the contract checks made at run time
  --no-verify            Prove nothing at compile time, for a faster build: every
                         contract is checked at run time, and array indices,
                         division, termination and overflow are not reported

Options for check and lint:
  --json                 Print one JSON object per line

Options for check:
  --stats                Show how many clauses of the contracts of each type and
                         function are proved; --json always includes this
  --strict               Treat a contract that is not proved at compile time as an
                         error; 'verify.strict' in the settings does the same

Options for graph:
  --focus <name>         Show only this type or function and its direct
                         neighbors; repeat it for more
  --flow <name>          Draw this 'spec flow' instead of the types and functions
  --relation <name>      Draw this 'spec relation' instead

Environment:
  DOROTHY_Z3             The Z3 that helps to prove contracts: the path of the
                         program, or 'off'; by default, the z3 in PATH if any
)";

static bool is_help(const string &arg) { return arg == "--help" || arg == "-h"; }

static int show_help() {
    cout << kUsage;
    return 0;
}

static bool is_version(const string &arg) { return arg == "--version" || arg == "-v"; }

static int show_version() {
    cout << "dorothy " << DOROTHY_VERSION << endl;
    return 0;
}

static int usage_error(const string &message) {
    cerr << "error: " << message << endl
         << "Run 'dorothy --help' for usage." << endl;
    return 1;
}

// Handles an argument that is not a known option: the input file, or a mistake.
// `command` is "" or the name of the subcommand. Returns false after an error.
static bool take_input_file(const char *arg, const string &command,
                            const char *&input_file) {
    if (arg[0] == '-') {
        usage_error("unknown option '" + string(arg) + "'" +
                    (command.empty() ? "" : " for " + command));
        return false;
    }
    if (input_file != nullptr) {
        usage_error("more than one input file: '" + string(input_file) +
                    "' and '" + arg + "'");
        return false;
    }
    input_file = arg;
    return true;
}

static int graph_command(int argc, char **argv) {
    GraphOptions options;
    const char *input_file = nullptr;
    for (int i = 2; i < argc; i++) {
        string arg(argv[i]);
        if (is_help(arg)) {
            return show_help();
        } else if (is_version(arg)) {
            return show_version();
        } else if (arg == "--focus") {
            if (i + 1 >= argc) return usage_error("--focus requires the name of a type or function");
            options.focus.insert(argv[++i]);
        } else if (arg == "--flow") {
            if (i + 1 >= argc) return usage_error("--flow requires the name of a flow");
            if (!options.flow.empty()) return usage_error("--flow can only be used once");
            options.flow = argv[++i];
        } else if (arg == "--relation") {
            if (i + 1 >= argc) return usage_error("--relation requires the name of a relation");
            if (!options.relation.empty()) return usage_error("--relation can only be used once");
            options.relation = argv[++i];
        } else if (!take_input_file(argv[i], "graph", input_file)) {
            return 1;
        }
    }
    if (input_file == nullptr) return usage_error("graph requires a file");
    if (!options.flow.empty() && !options.focus.empty()) return usage_error("--flow and --focus cannot be used together");
    if (!options.relation.empty() && !(options.flow.empty() && options.focus.empty()))
        return usage_error("--relation cannot be used together with --flow or --focus");
    return run_graph(input_file, options, cout, cerr);
}

static int lint_command(int argc, char **argv) {
    LintOptions options;
    const char *input_file = nullptr;
    for (int i = 2; i < argc; i++) {
        string arg(argv[i]);
        if (is_help(arg)) {
            return show_help();
        } else if (is_version(arg)) {
            return show_version();
        } else if (arg == "--json") {
            options.json = true;
        } else if (!take_input_file(argv[i], "lint", input_file)) {
            return 1;
        }
    }
    if (input_file == nullptr) return usage_error("lint requires a file");
    return run_lint(input_file, options, cout, cerr);
}

static void emit_program(LLVMGenCtx &ctx, const vector<Function *> &program) {
    for (auto func : program) {
        if (!func->isImport())
            ctx.defined_funcs.insert(func->getName());
    }
    for (auto func : program) {
        func->llvm_pre_register(ctx);
    }
    for (auto func : program) {
        func->llvm_emit(ctx);
    }
}

static int compile_error(const std::exception &e) {
    cerr << "error: " << e.what() << endl;
    return 1;
}

int main(int argc, char **argv) {
    if (argc > 1 && string(argv[1]) == "lint") return lint_command(argc, argv);
    if (argc > 1 && string(argv[1]) == "graph") return graph_command(argc, argv);
    bool emit_llvm = false;
    // For the development of the compiler, and so not in the help. See
    // docs/spec/selfhost-compare.md.
    void (*emit_syntax)(const string &, std::ostream &) = nullptr;
    bool emit_c_functions = false; // the input is a C header, such as stdio.h
    bool emit_conditions = false;  // what the verifier asks the prover
    bool emit_summary = false;     // how many clauses of the contracts are proved
    bool emit_code_facts = false;  // what the code does, for the checks of the specs
    enum { NOTHING, PROVE, WRITE_SMT, ASK_Z3 } conditions = NOTHING; // the input is what `--emit-conditions` prints
    double z3_seconds = 60;        // `--z3-seconds` is for the tests of ASK_Z3
    bool require_spec = true;      // `--no-spec` is for the short programs of tests/language
    Target target = Target::NONE;
    const char *input_file = nullptr;
    bool check = argc > 1 && string(argv[1]) == "check", emit_runtime_checks = true, verify = true;
    CheckOptions options;

    for (int i = check ? 2 : 1; i < argc; i++) {
        string arg(argv[i]);
        if (is_help(arg)) {
            return show_help();
        } else if (is_version(arg)) {
            return show_version();
        } else if (check) {
            if (arg == "--json") {
                options.json = true;
            } else if (arg == "--stats") {
                options.stats = true;
            } else if (arg == "--strict") {
                options.strict = true;
            } else if (!take_input_file(argv[i], "check", input_file)) {
                return 1;
            }
        } else if (arg == "--no-contracts") {
            emit_runtime_checks = false;
        } else if (arg == "--no-verify") {
            verify = false;
        } else if (arg == "--no-spec") {
            require_spec = false;
        } else if (arg == "--emit-llvm") {
            emit_llvm = true;
        } else if (arg == "--emit-tokens") {
            emit_syntax = print_tokens;
        } else if (arg == "--emit-ast") {
            emit_syntax = print_syntax_tree;
        } else if (arg == "--emit-c-functions") {
            emit_c_functions = true;
        } else if (arg == "--emit-code-facts") {
            emit_code_facts = true;
        } else if (arg == "--emit-conditions") {
            emit_conditions = true;
        } else if (arg == "--emit-summary") {
            emit_summary = true;
        } else if (arg == "--prove-conditions") {
            conditions = PROVE;
        } else if (arg == "--emit-smt") {
            conditions = WRITE_SMT;
        } else if (arg == "--ask-z3") {
            conditions = ASK_Z3;
        } else if (arg == "--z3-seconds" && i + 1 < argc) {
            z3_seconds = atof(argv[++i]);
        } else if (arg == "--target" || arg == "-t") {
            if (i + 1 >= argc) return usage_error("--target requires an argument (win|linux|macos)");
            target = parse_target(argv[++i]);
            if (target == Target::NONE) {
                return usage_error("unknown target '" + string(argv[i]) +
                                   "' (use: win, linux, macos)");
            }
        } else if (!take_input_file(argv[i], "", input_file)) {
            return 1;
        }
    }

    if (input_file == nullptr) return usage_error(check ? "check requires a file" : "no input file");
    if (check) {
        options.build = [](const string &ir_file, const string &exe) {
            ifstream file(ir_file);
            string ir((std::istreambuf_iterator<char>(file)), (std::istreambuf_iterator<char>()));
            file.close();
            ofstream(ir_file) << add_opengl_lookup(ir, Target::NONE);
            return compile_unix(ir_file, exe, Target::NONE) == 0;
        };
        return run_check(input_file, options, cout, cerr);
    }

    if (emit_c_functions) {
        print_c_functions(input_file, target == Target::NONE ? "" : get_triple(target), cout);
        return 0;
    }

    if (emit_syntax) {
        std::ostringstream text; // so that an error leaves no partial output
        try {
            emit_syntax(input_file, text);
        } catch (const std::exception &e) {
            return compile_error(e);
        }
        cout << text.str();
        return 0;
    }

    if (conditions) {
        ifstream file(input_file);
        if (!file) return compile_error(std::runtime_error("file not found: " + string(input_file)));
        try {
            if (conditions == PROVE) proof::prove_conditions(file, cout);
            else if (conditions == WRITE_SMT) proof::write_smt(file, cout);
            else proof::ask_z3(file, cout, z3_seconds);
        } catch (const std::exception &e) {
            return compile_error(e);
        }
        return 0;
    }

    if (emit_conditions) proof::condition_log = &cout;
    if (target != Target::NONE) set_c_target(get_triple(target));
    Parser parser;
    parser.setEmitRuntimeChecks(emit_runtime_checks);
    parser.setVerify(verify);
    parser.setRequireSpec(require_spec);
    if (emit_code_facts) parser.setCodeFactOutput(&cout);
    vector<Function *> program;
    auto summarize = [&]() {
        if (emit_summary && parser.getContractSummary().verified) cout << parser.getContractSummary().json() << "\n";
    };
    try {
        program = parser.parse_file(input_file);
        summarize();
        if (emit_code_facts) return 0; // the warnings are about the specs
        for (auto &warning : parser.getWarnings()) cerr << warning << endl;
    } catch (const std::exception &e) {
        summarize();
        return compile_error(e);
    }
    if (emit_conditions || emit_summary) return 0;

    if (target != Target::NONE) {
        // Generated before the folder is made, so an error here leaves no files.
        std::ostringstream ir;
        try {
            ir << "target triple = \"" << get_triple(target) << "\"\n\n";
            LLVMGenCtx ctx(ir, get_triple(target));
            emit_program(ctx, program);
        } catch (const std::exception &e) {
            return compile_error(e);
        }

        BuildFolder folder;
        if (!folder.write_ir(add_opengl_lookup(ir.str(), target))) {
            cerr << "error: cannot write the intermediate file to the temporary folder '"
                 << folder.parent() << "'" << endl;
            return 1;
        }

        string out_file = file_stem(input_file) + get_exe_ext(target);
        int ret = (target == Target::WIN)
                  ? compile_windows(folder.ir_file(), folder.obj_file(), out_file)
                  : compile_unix(folder.ir_file(), out_file, target);
        if (ret == 0) {
            cout << "output: " << out_file << endl;
        }
        return ret;
    }

    if (emit_llvm) {
        std::ostringstream ir; // so that an error leaves no partial output
        try {
            LLVMGenCtx ctx(ir);
            emit_program(ctx, program);
        } catch (const std::exception &e) {
            return compile_error(e);
        }
        cout << add_opengl_lookup(ir.str(), Target::NONE);
        return 0;
    }

    map<string, int> functions;
    std::vector<Code> codes;
    try {
        compile_program(program, codes, functions, 4);
    } catch (const std::exception &e) {
        return compile_error(e);
    }
    codes.insert(codes.begin(),
                 Code::makeCode(Code::CALL, functions["main"], 0));
    codes.insert(codes.begin() + 1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin() + 2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin() + 3, Code::makeCode(Code::EXIT, 0, 0));

    CPU cpu;
    cpu.add(print);
    cpu.add(put);
    cpu.add(nl);
    cpu.add(input);
    cpu.set(codes);
    return cpu.exe();
}
