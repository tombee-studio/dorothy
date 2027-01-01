// What the command line does not show: the IR for other targets, and the state of
// the generator after an error. tests/language/code_generation.txt has the rest.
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

// A compile error inside a function body must not leave the output redirected.
TEST(CodegenRegressionTest, CompileErrorRestoresOutputStream) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("import \"stdlib.h\"; func main() -> int { abs(1); return 0; }");
    auto program = parser.parse(tokens);
    std::ostringstream out;
    LLVMGenCtx ctx(out);
    for (auto function : program) ctx.defined_funcs.insert(function->getName());
    for (auto function : program) function->llvm_pre_register(ctx);
    ctx.c_imported_funcs.at("abs").param_types = {"i32", "i32"}; // the checks find all errors of the program itself
    EXPECT_ANY_THROW(for (auto function : program) function->llvm_emit(ctx));
    ctx.out << "after";
    EXPECT_NE(out.str().find("after"), string::npos);
    EXPECT_EQ(ctx.alloca_out, nullptr);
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
