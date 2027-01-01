// Regression tests for LLVM code generation bugs (#115-#118).
#include <gtest/gtest.h>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

static string emit_ir(const string &source, const string &target = "") {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);
    std::ostringstream out;
    LLVMGenCtx ctx(out, target);
    for (auto function : program)
        if (!function->isImport()) ctx.defined_funcs.insert(function->getName());
    for (auto function : program) function->llvm_pre_register(ctx);
    for (auto function : program) function->llvm_emit(ctx);
    return out.str();
}

static int run_native(const string &source) {
    string ir = emit_ir(source);
    char ir_path[] = "/tmp/dorothy_regress_XXXXXX.ll";
    char binary[] = "/tmp/dorothy_regress_XXXXXX";
    close(mkstemps(ir_path, 3));
    close(mkstemp(binary));
    {
        std::ofstream file(ir_path);
        file << ir;
    }
    string errors = string(binary) + ".err";
    int compiled = system(("clang -w -x ir " + string(ir_path) + " -o " + binary + " 2>" + errors).c_str());
    if (compiled) {
        std::ifstream input(errors);
        std::stringstream log;
        log << input.rdbuf();
        remove(ir_path); remove(binary); remove(errors.c_str());
        throw std::runtime_error(log.str());
    }
    int status = system(binary);
    remove(ir_path); remove(binary); remove(errors.c_str());
    if (!WIFEXITED(status)) throw std::runtime_error("program terminated abnormally");
    return WEXITSTATUS(status);
}

// Returns the IR of one function, from "define ... @name(" to its closing brace.
static string function_ir(const string &ir, const string &name) {
    size_t start = ir.find("@" + name + "(");
    if (start == string::npos) return "";
    start = ir.rfind("define", start);
    size_t end = ir.find("\n}\n", start);
    return ir.substr(start, end - start);
}

// #115
TEST(CodegenRegressionTest, FreeFunctionsReturnDouble) {
    string source =
        "func half() -> double { var s: double = 1.5; return s; }\n"
        "func lit() -> double { return 2.5; }\n"
        "func twice(x: double) -> double { return x * 2.0; }\n"
        "func main() -> int {\n"
        "    var a: double = half() + lit();\n"   // 4.0
        "    var b: double = twice(half());\n"     // 3.0
        "    var r: int = (a + b) * 10.0;\n"
        "    return r;\n"
        "}\n";
    string ir = emit_ir(source);
    EXPECT_NE(ir.find("define double @half("), string::npos);
    EXPECT_NE(ir.find("call double @half("), string::npos);
    EXPECT_EQ(run_native(source), 70);
}

// #115: integer free functions keep the i64 ABI.
TEST(CodegenRegressionTest, IntFreeFunctionsStillReturnI64) {
    string source =
        "func three() -> int { return 3; }\n"
        "func main() -> int { return three() + 1; }\n";
    EXPECT_NE(emit_ir(source).find("define i64 @three("), string::npos);
    EXPECT_EQ(run_native(source), 4);
}

// #116
TEST(CodegenRegressionTest, MethodsCanReturnArrays) {
    string source =
        "class Box {\n"
        "    constructor() {}\n"
        "}\n"
        "impl Box {\n"
        "    func names() -> Array<string> {\n"
        "        var out: Array<string> = [];\n"
        "        out.push(\"a\");\n"
        "        out.push(\"b\");\n"
        "        return out;\n"
        "    }\n"
        "    func nums() -> int[] {\n"
        "        var out: Array<int> = [];\n"
        "        out.push(7);\n"
        "        out.push(9);\n"
        "        out.push(11);\n"
        "        return out;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    let b: Box = Box();\n"
        "    let xs: Array<string> = b.names();\n"
        "    let ys: Array<int> = b.nums();\n"
        "    return xs.length * 10 + ys[2];\n"
        "}\n";
    EXPECT_EQ(run_native(source), 31);
}

// #117
TEST(CodegenRegressionTest, ArrayElementTypesDoNotLeakBetweenFunctions) {
    string source =
        "class Point {\n"
        "    var x: double;\n"
        "    var y: double;\n"
        "    constructor() { this.x = 1.0; this.y = 2.0; }\n"
        "}\n"
        "impl Point {\n"
        "    func sum() -> int {\n"
        "        var p: Array<double> = [this.x, this.y];\n"
        "        var s: double = p[0] + p[1];\n"
        "        var r: int = s;\n"
        "        return r;\n"
        "    }\n"
        "}\n"
        "func first_char(p: string) -> int {\n"
        "    var c: int = p[0];\n"
        "    return c;\n"
        "}\n"
        "func main() -> int {\n"
        "    let pt: Point = Point();\n"
        "    return first_char(\"A\") + pt.sum();\n"
        "}\n";
    string ir = emit_ir(source);
    EXPECT_EQ(function_ir(ir, "first_char").find("getelementptr double"), string::npos);
    EXPECT_EQ(run_native(source), 68);
}

// #117: a later declaration of the same name in one function replaces the array type.
TEST(CodegenRegressionTest, RedeclaredNameDropsArrayElementType) {
    string source =
        "func pick(flag: int) -> int {\n"
        "    if (flag == 1) {\n"
        "        var p: Array<double> = [1.5, 2.5];\n"
        "        var d: int = p[1];\n"
        "        return d;\n"
        "    }\n"
        "    var p: string = \"B\";\n"
        "    var c: int = p[0];\n"
        "    return c;\n"
        "}\n"
        "func main() -> int { return pick(0) + pick(1); }\n";
    EXPECT_EQ(run_native(source), 68);
}

// #118
TEST(CodegenRegressionTest, LoopLocalsAreAllocatedInEntryBlock) {
    string source =
        "func main() -> int {\n"
        "    var i: int = 0;\n"
        "    var total: int = 0;\n"
        "    while (i < 5000000) {\n"
        "        var a: int = i;\n"
        "        var b: int = a + 1;\n"
        "        total = total + (b % 7);\n"
        "        i = i + 1;\n"
        "    }\n"
        "    return total % 256;\n"
        "}\n";
    string body = function_ir(emit_ir(source), "main");
    size_t first_label = body.find(":\n", body.find("entry:\n") + 7);
    ASSERT_NE(first_label, string::npos);
    EXPECT_EQ(body.find("alloca", first_label), string::npos) << body;
    // 15000000 % 256
    EXPECT_EQ(run_native(source), 15000000 % 256);
}

// #118: allocas in methods and constructors are hoisted too, and declarations
// inside the loop are still re-initialized on every iteration.
TEST(CodegenRegressionTest, MethodLoopLocalsAreHoistedAndReinitialized) {
    string source =
        "class Acc {\n"
        "    var n: int;\n"
        "    constructor(k: int) {\n"
        "        var j: int = 0;\n"
        "        while (j < k) { var step: int = 2; this.n = this.n + step; j = j + 1; }\n"
        "    }\n"
        "}\n"
        "impl Acc {\n"
        "    func run(k: int) -> int {\n"
        "        var j: int = 0;\n"
        "        var sum: int = 0;\n"
        "        while (j < k) {\n"
        "            var fresh: int;\n"
        "            sum = sum + fresh;\n"
        "            fresh = 100;\n"
        "            j = j + 1;\n"
        "        }\n"
        "        return sum + this.n;\n"
        "    }\n"
        "}\n"
        "func main() -> int { let a: Acc = Acc(3); return a.run(4); }\n";
    string ir = emit_ir(source);
    for (string name : {"Acc.constructor", "Acc.run"}) {
        string body = function_ir(ir, name);
        size_t first_label = body.find(":\n", body.find("entry:\n") + 7);
        ASSERT_NE(first_label, string::npos) << name;
        EXPECT_EQ(body.find("alloca", first_label), string::npos) << body;
    }
    EXPECT_EQ(run_native(source), 6);
}

// A compile error inside a function body must not leave the output redirected.
TEST(CodegenRegressionTest, CompileErrorRestoresOutputStream) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("import \"stdlib.h\"; func main() -> int { abs(); return 0; }");
    auto program = parser.parse(tokens);
    std::ostringstream out;
    LLVMGenCtx ctx(out);
    for (auto function : program) ctx.defined_funcs.insert(function->getName());
    for (auto function : program) function->llvm_pre_register(ctx);
    EXPECT_ANY_THROW(for (auto function : program) function->llvm_emit(ctx));
    ctx.out << "after";
    EXPECT_NE(out.str().find("after"), string::npos);
    EXPECT_EQ(ctx.alloca_out, nullptr);
}

// `+ -` and `* / %` are left-associative.
TEST(CodegenRegressionTest, ArithmeticIsLeftAssociative) {
    const std::vector<std::pair<string, int>> cases = {
        {"10 - 3 - 2", 5},
        {"10 - 3 + 2", 9},
        {"20 - 1 - 2 - 3 + 4", 18},
        {"10 - (3 - 2)", 9},
        {"100 / 10 / 5", 2},
        {"20 / 2 * 5", 50},
        {"7 * 3 / 2", 10},
        {"100 % 7 * 3", 6},
        {"100 / (10 / 5)", 50},
        {"50 - 20 / 2 / 5 - 3 * 4", 36},
        {"10 - 3 - 2 == 5", 1},
        {"-2 - 3 + 10", 5},
        {"10 - -3 - 2", 11},
        {"-20 / 2 * -3", 30},
        {"10.0 - 2.5 - 1.5 == 6.0", 1},
        {"12.0 / 4.0 / 2.0 == 1.5", 1},
    };
    // Exits with the 1-based number of the first wrong case.
    string source = "func main() -> int {\n";
    for (size_t i = 0; i < cases.size(); ++i)
        source += "    if ((" + cases[i].first + ") != " + std::to_string(cases[i].second) +
                  ") { return " + std::to_string(i + 1) + "; }\n";
    EXPECT_EQ(run_native(source + "    return 0;\n}\n"), 0);
}

// Every intermediate string of a chain is released once, and an operand stays
// alive while a later one replaces the variable it came from.
TEST(CodegenRegressionTest, ChainedConcatenationReleasesEachTemporary) {
    string source =
        "import \"string.h\";\n"
        "class Box {\n"
        "    var name: string;\n"
        "    constructor() { this.name = \"o\" + \"ld\"; }\n"
        "}\n"
        "impl Box {\n"
        "    func rename() -> string { this.name = \"n\" + \"ew\"; return this.name; }\n"
        "}\n"
        "func chain(b: Box) -> string {\n"
        "    return b.name + \"-\" + b.rename() + \"-\" + b.name;\n"
        "}\n"
        "func main() -> int {\n"
        "    let b: Box = Box();\n"
        "    if (strcmp(chain(b), \"old-new-new\") != 0) { return 1; }\n"
        "    if (strcmp(chain(b), \"new-new-new\") != 0) { return 2; }\n"
        "    return 0;\n"
        "}\n";
    auto count = [](const string &text, const string &part) {
        int n = 0;
        for (size_t at = text.find(part); at != string::npos; at = text.find(part, at + 1)) ++n;
        return n;
    };
    string body = function_ir(emit_ir(source), "chain");
    EXPECT_EQ(count(body, "call ptr @_dorothy_str_concat("), 4);
    EXPECT_EQ(count(body, "call void @_dorothy_str_release(ptr %str.concat"), 4);
    EXPECT_EQ(run_native(source), 0);
}

// #126: a C header is read for the output target. The header needs no sysroot.
namespace {
const char *const kLinux = "x86_64-pc-linux-gnu";
const char *const kWindows = "x86_64-w64-mingw32";
const char *const kMacOS = "arm64-apple-macosx12.0";

struct TempHeader {
    char path[40] = "/tmp/dorothy_abi_XXXXXX.h";
    explicit TempHeader(const string &text) {
        close(mkstemps(path, 2));
        std::ofstream(path) << text;
    }
    ~TempHeader() { remove(path); }
    string import() const { return "import \"" + string(path) + "\";\n"; }
};
}  // namespace

TEST(CHeaderTargetTest, LongFollowsTheTarget) {
    TempHeader header("long take_long(long a, unsigned long b, long long c, int d);\n");
    string source = header.import() +
        "func main() -> int { var r: long = take_long(1, 2, 3, 4); return r; }\n";
    for (auto target : {kLinux, kMacOS}) {
        string ir = emit_ir(source, target);
        EXPECT_NE(ir.find("declare i64 @take_long(i64, i64, i64, i32)"), string::npos) << ir;
        EXPECT_NE(ir.find("call i64 (i64, i64, i64, i32) @take_long(i64 "), string::npos) << ir;
    }
    string ir = emit_ir(source, kWindows);
    EXPECT_NE(ir.find("declare i32 @take_long(i32, i32, i64, i32)"), string::npos) << ir;
    EXPECT_NE(ir.find("call i32 (i32, i32, i64, i32) @take_long(i32 "), string::npos) << ir;
}

// Typedefs and #ifdef in the header are resolved for the target as well.
TEST(CHeaderTargetTest, TypedefsFollowTheTarget) {
    TempHeader header(
        "typedef long word;\n"
        "typedef const word cword;\n"
        "typedef __SIZE_TYPE__ size_t;\n"
        "typedef __WCHAR_TYPE__ wchar_t;\n"
        "typedef void *handle;\n"
        "word take_typedefs(cword a, size_t b, wchar_t c, handle d);\n"
        "#ifdef _WIN32\n"
        "void only_windows(void);\n"
        "#endif\n");
    string source = header.import() + "func main() -> int { return 0; }\n";
    string linux_ir = emit_ir(source, kLinux), windows_ir = emit_ir(source, kWindows);
    EXPECT_NE(linux_ir.find("declare i64 @take_typedefs(i64, i64, i32, ptr)"), string::npos) << linux_ir;
    EXPECT_NE(windows_ir.find("declare i32 @take_typedefs(i32, i64, i16, ptr)"), string::npos) << windows_ir;
    EXPECT_EQ(linux_ir.find("@only_windows"), string::npos);
    EXPECT_NE(windows_ir.find("declare void @only_windows()"), string::npos);
}

// Without a target, clang reads the header for the target it compiles the IR for.
TEST(CHeaderTargetTest, NoTargetUsesTheHost) {
    TempHeader header("long take_long(long a);\n");
    string type = "i" + std::to_string(8 * sizeof(long));
    string ir = emit_ir(header.import() + "func main() -> int { return 0; }\n");
    EXPECT_NE(ir.find("declare " + type + " @take_long(" + type + ")"), string::npos) << ir;
}

// Results narrower than int are widened, and any nonzero value is a true _Bool.
TEST(CHeaderTargetTest, NarrowTypesAreConverted) {
    TempHeader header(
        "typedef short narrow;\n"
        "typedef _Bool flag;\n"
        "narrow give_short(narrow a);\n"
        "signed char give_char(signed char a);\n"
        "flag give_bool(flag a);\n");
    string source = header.import() +
        "func main() -> int { return give_short(-3) + give_char(-4) + give_bool(2) * 10; }\n";
    string ir = emit_ir(source, kLinux);
    EXPECT_NE(ir.find("declare i16 @give_short(i16)"), string::npos) << ir;
    EXPECT_NE(ir.find("declare i8 @give_char(i8)"), string::npos) << ir;
    EXPECT_NE(ir.find("declare i1 @give_bool(i1)"), string::npos) << ir;
    EXPECT_NE(ir.find("sext i16"), string::npos) << ir;
    EXPECT_NE(ir.find("sext i8"), string::npos) << ir;
    EXPECT_NE(ir.find("icmp ne i64 2, 0"), string::npos) << ir;
    EXPECT_NE(ir.find("zext i1"), string::npos) << ir;
}

// The size of a `long double` depends on the target as well.
TEST(CHeaderTargetTest, LongDoubleFollowsTheTarget) {
    TempHeader header("long double twice(long double a);\n");
    string source = header.import() + "func main() -> int { var x: double = twice(1.5); return x; }\n";
    for (auto &expected : std::map<const char *, string>{{kLinux, "x86_fp80"}, {kWindows, "x86_fp80"}, {kMacOS, "double"}, {"aarch64-linux-gnu", "fp128"}}) {
        string ir = emit_ir(source, expected.first);
        EXPECT_NE(ir.find("declare " + expected.second + " @twice(" + expected.second + ")"), string::npos) << expected.first << ir;
    }
}

// #266: an unsigned result of 32 bits or less is widened without a sign.
TEST(CHeaderTargetTest, UnsignedResultsAreNotNegative) {
    TempHeader header(
        "typedef unsigned char Uint8;\n"
        "typedef unsigned int uint32;\n"
        "typedef const uint32 color;\n"
        "typedef uint32 *address;\n"
        "unsigned char u8(void);\n"
        "unsigned short u16(void);\n"
        "unsigned u32(void);\n"
        "Uint8 t8(void);\n"
        "color t32(void);\n"
        "int s32(unsigned a);\n"
        "address p32(void);\n"
        "enum color { RED } e32(void);\n");
    for (auto target : {kLinux, kWindows, kMacOS})
        for (auto &call : std::map<string, string>{{"u8()", "zext i8"}, {"u16()", "zext i16"}, {"u32()", "zext i32"},
                                                   {"t8()", "zext i8"}, {"t32()", "zext i32"}, {"s32(1)", "sext i32"},
                                                   {"p32()", "ptrtoint ptr"}, {"e32()", "sext i32"}}) {
            string ir = emit_ir(header.import() + "func main() -> int { var x: long = " + call.first + "; return 0; }\n", target);
            EXPECT_NE(function_ir(ir, "main").find(call.second), string::npos) << call.first << function_ir(ir, "main");
        }
    const string start = "import \"arpa/inet.h\";\nfunc main() -> int { ";
    EXPECT_EQ(run_native(start + "var x: long = htonl(128); if (x > 0) { return 42; } return 1; }"), 42);
    EXPECT_EQ(run_native(start + "if (htonl(128) == 2147483648 && htons(128) == 32768) { return 42; } return 1; }"), 42);
    // An `int` keeps the same 32 bits, as in C.
    EXPECT_EQ(run_native(start + "var x: int = inet_addr(\"-\"); if (x == -1 && inet_addr(\"-\") == 4294967295) { return 42; } return 1; }"), 42);
}

// #230: the code of all classes comes with the first function, before the header.
TEST(CHeaderTargetTest, HeadersAreKnownToEveryMethod) {
    const string b = "import \"math.h\";\nclass B { var n: int; constructor() { this.n = ldexp(1.0, 1); } }\n"
                     "impl B { func g(x: double) -> int { if (ldexp(x, 1) == 32.0) { return 39 + this.n; } return 0; } }\n";
    const string one = "func one() -> int { return 1; }\n";
    const string main = "func main() -> int { let b: B = B(); return b.g(16.0) + one(); }\n";
    EXPECT_EQ(run_native(one + b + main), 42);
    EXPECT_EQ(run_native(b + one + main), 42);
    EXPECT_EQ(run_native("import ldexp;\n" + one + b + main), 42);
}

// #230: one declaration for each function, with the types of the header or the runtime.
TEST(CHeaderTargetTest, ImportsByNameDoNotRepeatADeclaration) {
    const string main = "func main() -> int { puts(\"a\"); return abs(-42); }\n";
    const string names = "import puts;\nimport abs;\n", headers = "import \"stdio.h\";\nimport \"stdlib.h\";\n";
    for (auto &imports : {names, names + names, names + headers, headers + names, headers + headers}) {
        EXPECT_EQ(run_native(imports + main), 42) << imports;
        string ir = emit_ir(imports + main);
        EXPECT_NE(ir.find("declare i32 @puts(ptr)"), string::npos) << imports;
        EXPECT_EQ(ir.find("declare i32 @abs(i32)") != string::npos, imports.find("stdlib.h") != string::npos) << imports;
    }
}

// #276: a function of the program comes before the C function with its name.
TEST(CHeaderTargetTest, TheProgramCanDefineAFunctionOfAHeader) {
    const string header = "import \"stdlib.h\";\nimport \"math.h\";\n";
    const string abs = "func abs(n: int) -> int { return n + 45; }\n", main = "func main() -> int { return abs(-3); }\n";
    EXPECT_EQ(run_native(header + abs + main), 42);
    EXPECT_EQ(run_native(header + main + abs), 42);
    EXPECT_EQ(run_native(abs + main + header), 42);
    EXPECT_EQ(run_native(abs + main), 42);
    EXPECT_NE(emit_ir(abs + main).find("define i64 @abs("), string::npos); // the name changes only when it has to
    // The types of the program's function count, not those of the header.
    EXPECT_EQ(run_native(header + "func sqrt(x: int) -> int { return x; }\n"
                                  "func main() -> int { var a = sqrt(85); sqrt(1); return a / 2; }\n"), 42);
    EXPECT_EQ(run_native(header + "func abs(x: double) -> double { return x * 2.0; }\n"
                                  "func main() -> int { return abs(1.5) * 14; }\n"), 42);
    EXPECT_EQ(run_native(header + "func getenv(s: string) -> string { return s + \"b\"; }\n"
                                  "func main() -> int { if (getenv(\"a\") == \"ab\") { return 42; } return 1; }\n"), 42);
    EXPECT_EQ(run_native(header + "struct P { var x: int; }\nfunc div(n: int) -> P { return P(x=n); }\n"
                                  "func main() -> int { var p: P = div(42); return p.x; }\n"), 42);
}

// #276: the runtime uses these C functions itself.
TEST(CHeaderTargetTest, TheProgramCanDefineAFunctionOfTheRuntime) {
    for (const string name : {"malloc", "realloc", "free", "strlen", "strcpy", "strcat", "strcmp", "puts", "printf", "exit", "write", "snprintf"}) {
        const string program = "func " + name + "(n: int) -> int { return n + 1; }\n"
                               "func main() -> int { var a: string[] = [\"a\"]; a.push(a[0] + \"b\");\n"
                               "if (a[1] == \"ab\" && " + name + "(1) == 2) { return 40 + " + name + "(1); } return 1; }\n";
        EXPECT_EQ(run_native(program), 42) << name;
        EXPECT_EQ(run_native("import \"stdlib.h\";\nimport \"string.h\";\nimport \"stdio.h\";\n" + program), 42) << name;
    }
}
