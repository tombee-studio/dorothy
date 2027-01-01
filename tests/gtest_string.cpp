/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <sys/wait.h>

#include "../include/ast.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "../include/typechecker.hpp"
#include "snippet_parser.hpp"

static void clear_global_defs() {
    g_struct_defs.clear();
    g_class_defs.clear();
    g_var_struct_types.clear();
    g_var_class_types.clear();
    g_this_struct.clear();
    g_this_class.clear();
}

static std::string llvm_emit_ir(const std::string& source) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    std::ostringstream oss;
    LLVMGenCtx ctx(oss);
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
    return oss.str();
}

static int run_llvm(const std::string& source) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    char tmp_ll[] = "/tmp/dorothy_test_str_XXXXXX.ll";
    char tmp_bin[] = "/tmp/dorothy_test_str_bin_XXXXXX";
    int fd_ll = mkstemps(tmp_ll, 3);
    int fd_bin = mkstemp(tmp_bin);
    if (fd_ll >= 0) close(fd_ll);
    if (fd_bin >= 0) close(fd_bin);

    std::ofstream ofs(tmp_ll);
    LLVMGenCtx ctx(ofs);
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
    ofs.close();

    std::string err_file = std::string(tmp_bin) + ".err";
    std::string cmd = "clang -Wno-override-module -o " + std::string(tmp_bin) + " " + std::string(tmp_ll) + " >" + err_file + " 2>&1";
    int compile_res = system(cmd.c_str());
    if (compile_res != 0) {
        std::ifstream efs(err_file);
        std::string err_str((std::istreambuf_iterator<char>(efs)), std::istreambuf_iterator<char>());
        std::ifstream lfs(tmp_ll);
        std::string ll_str((std::istreambuf_iterator<char>(lfs)), std::istreambuf_iterator<char>());
        remove(tmp_ll);
        remove(tmp_bin);
        remove(err_file.c_str());
        throw std::runtime_error("clang compilation failed:\n" + err_str + "\nGenerated LLVM IR:\n" + ll_str);
    }
    remove(err_file.c_str());

    int exec_res = system(tmp_bin);
    int exit_code = WEXITSTATUS(exec_res);

    remove(tmp_ll);
    remove(tmp_bin);
    return exit_code;
}

// =======================================================
// 1. Lexer tests
// =======================================================

TEST(StringTest, LexerKeywordAndLiteral) {
    Lexer lexer;
    auto tokens = lexer.lex("var s: string = \"hello world\";");
    ASSERT_GE(tokens.size(), 7u);
    EXPECT_EQ(tokens[0].type, Token::KW_VAR);
    EXPECT_EQ(tokens[1].type, Token::TK_ID);
    EXPECT_EQ(tokens[1].id, "s");
    EXPECT_EQ(tokens[2].type, (Token::Type)':');
    EXPECT_EQ(tokens[3].type, Token::KW_STRING);
    EXPECT_EQ(tokens[4].type, (Token::Type)'=');
    EXPECT_EQ(tokens[5].type, Token::TK_RAWSTRING);
    EXPECT_EQ(tokens[5].id, "hello world");
}

// =======================================================
// 2. Parser tests
// =======================================================

TEST(StringTest, ParseStringDeclaration) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func main(): int {\n"
        "    var msg: string = \"dorothy\";\n"
        "    return 0;\n"
        "}"
    );
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1);
    EXPECT_EQ(program[0]->getName(), "main");
    EXPECT_EQ(program[0]->getRetType(), VarType::INT);
}

// =======================================================
// 3. Typechecker tests
// =======================================================

TEST(StringTest, TypecheckerValidString) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func main(): int {\n"
        "    var a: string = \"hello\";\n"
        "    var b: string = \"world\";\n"
        "    var c: string = a + b;\n"
        "    return 0;\n"
        "}"
    );
    auto program = parser.parse(tokens);
    TypeChecker tc;
    EXPECT_NO_THROW(tc.check(program));
}

TEST(StringTest, TypecheckerRejectIntToString) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "func main(): int {\n"
        "    var a: string = 123;\n"
        "    return 0;\n"
        "}"
    );
    EXPECT_THROW(parser.parse(tokens), CompileError);
}

// =======================================================
// 4. LLVM IR generation & Execution tests
// =======================================================

TEST(StringTest, LLVMStringLiteralAndVariable) {
    std::string src =
        "func main(): int {\n"
        "    var s: string = \"apple\";\n"
        "    if (s == \"apple\") {\n"
        "        return 10;\n"
        "    }\n"
        "    return 20;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 10);
}

TEST(StringTest, LLVMStringTypeInference) {
    std::string src =
        "func main(): int {\n"
        "    var s = \"banana\";\n"
        "    if (s == \"banana\") {\n"
        "        return 42;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 42);
}

TEST(StringTest, LLVMStringReassignment) {
    std::string src =
        "func main(): int {\n"
        "    var s: string = \"one\";\n"
        "    s = \"two\";\n"
        "    if (s == \"two\") {\n"
        "        return 1;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 1);
}

TEST(StringTest, LLVMStringConcatenation) {
    std::string src =
        "func main(): int {\n"
        "    var a: string = \"hello \";\n"
        "    var b: string = \"world\";\n"
        "    var c: string = a + b;\n"
        "    if (c == \"hello world\") {\n"
        "        return 100;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 100);
}

TEST(StringTest, LLVMStringChainedConcatenation) {
    std::string src =
        "func main(): int {\n"
        "    var full: string = \"a\" + \"b\" + \"c\" + \"d\";\n"
        "    if (full == \"abcd\") {\n"
        "        return 7;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 7);
}

// #338: an expression can follow the literal, also without a declared type.
TEST(StringTest, LLVMInferredValueThatStartsWithALiteral) {
    EXPECT_EQ(run_llvm(R"(
func main() -> int {
    let b: string = "b";
    let joined = "a" + b + "c";
    let equal = "b" == b;
    let first = "a"[0];
    var changed = "a" + b;
    changed = "d";
    let text: string = joined;
    let number: int = equal + first;
    if (text == "abc" && changed == "d" && number == 98) { return 7; }
    return 0;
})"), 7);
}

TEST(StringTest, LLVMStringComparisonNE) {
    std::string src =
        "func main(): int {\n"
        "    var a: string = \"cat\";\n"
        "    var b: string = \"dog\";\n"
        "    if (a != b) {\n"
        "        return 1;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 1);
}

TEST(StringTest, LLVMStringComparisonOrdering) {
    std::string src =
        "func main(): int {\n"
        "    var a: string = \"abc\";\n"
        "    var b: string = \"xyz\";\n"
        "    var ok: int = 0;\n"
        "    if (a < b) { ok = ok + 1; }\n"
        "    if (b > a) { ok = ok + 1; }\n"
        "    if (a <= \"abc\") { ok = ok + 1; }\n"
        "    if (b >= \"xyz\") { ok = ok + 1; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 4);
}

TEST(StringTest, LLVMStringFunctionParamAndReturn) {
    std::string src =
        "func greet(name: string): string {\n"
        "    return \"Hello, \" + name;\n"
        "}\n"
        "func main(): int {\n"
        "    var res: string = greet(\"Dorothy\");\n"
        "    if (res == \"Hello, Dorothy\") {\n"
        "        return 55;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 55);
}

TEST(StringTest, LLVMStringClassField) {
    std::string src =
        "class Person {\n"
        "    var name: string;\n"
        "    var age: int;\n"
        "    constructor(n: string, a: int) {\n"
        "        this.name = n;\n"
        "        this.age = a;\n"
        "    }\n"
        "}\n"
        "impl Person {\n"
        "    func getGreeting(): string {\n"
        "        return \"I am \" + this.name;\n"
        "    }\n"
        "}\n"
        "func main(): int {\n"
        "    var p: Person = Person(\"Alice\", 20);\n"
        "    if (p.name == \"Alice\") {\n"
        "        if (p.getGreeting() == \"I am Alice\") {\n"
        "            return 88;\n"
        "        }\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 88);
}

TEST(StringTest, LLVMStringEmptyString) {
    std::string src =
        "func main(): int {\n"
        "    var empty: string = \"\";\n"
        "    var res: string = empty + \"nonempty\";\n"
        "    if (res == \"nonempty\") {\n"
        "        if (empty != \"nonempty\") {\n"
        "            return 99;\n"
        "        }\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 99);
}

// =======================================================
// 5. Reference counting of runtime strings (issue #120)
// =======================================================

// Freed memory is overwritten on macOS, so a string used after it was freed
// changes value instead of silently keeping its old contents.
class ScribbleFreedMemory {
 public:
    ScribbleFreedMemory() { setenv("MallocScribble", "1", 1); }
    ~ScribbleFreedMemory() { unsetenv("MallocScribble"); }
};

TEST(StringTest, LLVMStringTemporariesAndLocalsAreReleased) {
    std::string ir = llvm_emit_ir(
        "func main(): int {\n"
        "    var s: string = \"a\" + \"b\";\n"
        "    return 0;\n"
        "}\n");
    // The concatenation result is released when the statement ends ...
    EXPECT_NE(ir.find("call void @_dorothy_str_release(ptr %str.concat"), std::string::npos);
    // ... after the variable took its own reference ...
    EXPECT_NE(ir.find("call void @_dorothy_str_retain(ptr %init.str"), std::string::npos);
    // ... which is released when the variable goes out of scope.
    EXPECT_NE(ir.find("call void @_dorothy_str_release(ptr %rel.str"), std::string::npos);
}

TEST(StringTest, LLVMClassDestructorReleasesStringFields) {
    std::string ir = llvm_emit_ir(
        "class Person {\n"
        "    var name: string;\n"
        "    var age: int;\n"
        "    constructor(n: string) {\n"
        "        this.name = n;\n"
        "    }\n"
        "}\n"
        "func main(): int {\n"
        "    return 0;\n"
        "}\n");
    size_t dtor = ir.find("define void @Person.destructor");
    ASSERT_NE(dtor, std::string::npos);
    size_t end = ir.find("}", dtor);
    EXPECT_NE(ir.substr(dtor, end - dtor).find("@_dorothy_str_release"), std::string::npos);
}

// A freed string's memory is handed out again by malloc, so the address of a
// string that is dropped every iteration keeps repeating. When strings leak,
// every iteration gets a new address.
TEST(StringTest, LLVMDroppedStringsAreFreed) {
    std::string src =
        "import \"string.h\";\n"
        "class Holder {\n"
        "    var name: string;\n"
        "    constructor(n: string) {\n"
        "        this.name = n;\n"
        "    }\n"
        "}\n"
        "func label(n: int): string {\n"
        "    var s: string = \"item-\" + \"x\";\n"
        "    return s;\n"
        "}\n"
        "func main(): int {\n"
        "    var ok: int = 0;\n"
        "    var i: int = 0;\n"
        "    var reuse: int = 0;\n"
        "    var prev1: long = 0;\n"
        "    var prev2: long = 0;\n"
        "    var addr: long = 0;\n"
        // A local variable declared in the loop body.
        "    while (i < 1000) {\n"
        "        var s: string = \"abcdef\" + \"ghijkl\";\n"
        "        addr = strchr(s, 97);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 1; }\n"
        // A temporary that is only passed to a C function.
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        addr = strchr(\"abc\" + \"def\", 97);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 2; }\n"
        // A string returned from a function and then dropped.
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        addr = strchr(label(i), 105);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 4; }\n"
        // A class field that is overwritten.
        "    var h: Holder = Holder(\"start\");\n"
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        h.name = \"field-\" + \"value\";\n"
        "        addr = strchr(h.name, 102);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 8; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 15);
}

TEST(StringTest, LLVMStringsSharedBetweenOwnersStayAlive) {
    ScribbleFreedMemory scribble;
    std::string src =
        "class Person {\n"
        "    var name: string;\n"
        "    constructor(n: string) {\n"
        "        this.name = n;\n"
        "    }\n"
        "}\n"
        "impl Person {\n"
        "    func getName(): string {\n"
        "        return this.name;\n"
        "    }\n"
        "}\n"
        "func ident(s: string): string {\n"
        "    return s;\n"
        "}\n"
        "func pick(c: int, a: string, b: string): string {\n"
        "    if (c == 1) {\n"
        "        var x: string = a + \"1\";\n"
        "        return x;\n"
        "    }\n"
        "    return b + \"2\";\n"
        "}\n"
        "func main(): int {\n"
        "    var ok: int = 0;\n"
        "    var a: string = \"he\" + \"llo\";\n"
        "    var b: string = a;\n"
        "    a = \"other\" + \"\";\n"
        "    if (b == \"hello\") { ok = ok + 1; }\n"
        "    var p: Person = Person(b + \"!\");\n"
        "    var n: string = p.getName();\n"
        "    p.name = \"changed\" + \"\";\n"
        "    if (n == \"hello!\") { ok = ok + 2; }\n"
        "    p = Person(\"x\");\n"
        "    if (n == \"hello!\") { ok = ok + 4; }\n"
        "    var c: string = ident(ident(b + \"?\"));\n"
        "    c = c + c;\n"
        "    if (c == \"hello?hello?\") { ok = ok + 8; }\n"
        "    if (pick(1, b, c) == \"hello1\") { ok = ok + 16; }\n"
        "    if (pick(0, b, c) == \"hello?hello?2\") { ok = ok + 32; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 63);
}

// Struct fields, array elements and non-string variables do not track
// references, so a string stored there must never be freed.
TEST(StringTest, LLVMStringsInUntrackedStorageStayAlive) {
    ScribbleFreedMemory scribble;
    std::string src =
        "import \"string.h\";\n"
        "struct Box {\n"
        "    var label: string;\n"
        "    var n: int;\n"
        "    constructor(l: string, n: int) {\n"
        "        this.label = l;\n"
        "        this.n = n;\n"
        "    }\n"
        "}\n"
        "func makeBox(s: string) -> Box {\n"
        "    var b: Box = Box(s + \"!\", 1);\n"
        "    return b;\n"
        "}\n"
        "func inferred(s: string) {\n"
        "    var t: string = s + \"?\";\n"
        "    return t;\n"
        "}\n"
        "func main(): int {\n"
        "    var ok: int = 0;\n"
        "    var list: Array<string> = [\"a\" + \"b\", \"c\"];\n"
        "    list.push(\"d\" + \"e\");\n"
        "    list[1] = \"f\" + \"g\";\n"
        "    var raw: long = \"h\" + \"i\";\n"
        "    var box: Box = makeBox(\"j\");\n"
        "    var copy: Box = box;\n"
        "    box.label = \"k\" + \"l\";\n"
        "    var inf = inferred(\"m\");\n"
        "    var filler: string = \"\";\n"
        "    var i: int = 0;\n"
        "    while (i < 100) {\n"
        "        filler = \"xxxxxxxxxxxxxxxx\" + \"yy\";\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (list[0] == \"ab\") { ok = ok + 1; }\n"
        "    if (list[1] == \"fg\") { ok = ok + 2; }\n"
        "    if (list[2] == \"de\") { ok = ok + 4; }\n"
        "    if (strcmp(raw, \"hi\") == 0) { ok = ok + 8; }\n"
        "    if (copy.label == \"j!\") { ok = ok + 16; }\n"
        "    if (box.label == \"kl\") { ok = ok + 32; }\n"
        "    if (strcmp(inf, \"m?\") == 0) { ok = ok + 64; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 127);
}

// =======================================================
// A string is joined and compared only with text (#306)
// =======================================================

static std::string compile_error(const std::string& source) {
    clear_global_defs();
    try {
        Lexer lexer;
        SnippetParser parser;
        auto tokens = lexer.lex(source);
        parser.parse(tokens);
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

static const std::string kOperands =
    "import \"stdlib.h\"; import \"string.h\"; trait Named { func name() -> int; } class Node { var x: int; constructor() { this.x = 1; } } "
    "impl Named for Node { func name() -> int { return 1; } } struct Point { var x: int; } func half() -> double { return 0.5; } "
    "func list() -> int[] { return [1]; } func length(s: string) -> long { return 1; } func take(n: int, d: double) -> int { return 0; }\n"
    "func main() -> int { var s: string = \"abc\"; var t: string = \"b\"; var n: int = 5; var c: char = 65; var l: long = 7; var d: double = 1.5; var f: float = 2; "
    "var xs: int[] = [1]; var ss: string[] = [\"a\"]; var ds: double[] = [1.5]; var a = Node(); var named: any Named = Node(); var p: Point = Point(x=1); "
    "var numbers: int[3] = {1, 2, 3}; var q: pointer<int> = &n; var size: long = strlen(s); var i: int = 0;\n";

static void expect_type_error(const std::string& statement, const std::string& message, const std::string& code = "operand.type") {
    const std::string error = compile_error(kOperands + statement + "\nreturn 0; }");
    EXPECT_EQ(error.compare(0, 2, "3:"), 0) << statement << "\n" << error;
    EXPECT_NE(error.find("error[" + code + "]"), std::string::npos) << statement << "\n" << error;
    EXPECT_NE(error.find(message), std::string::npos) << statement << "\n" << error;
}

TEST(StringOperandTest, OnlyTextCanBeAddedOrCompared) {
    const std::vector<std::pair<std::string, std::string>> others = {
        {"65", "an integer"}, {"n", "an integer"}, {"c", "an integer"}, {"l", "an integer"}, {"s[1]", "an integer"}, {"(n + 1)", "an integer"},
        {"xs[0]", "an integer"}, {"a.x", "an integer"}, {"length(s)", "an integer"}, {"strlen(s)", "an integer"}, {"atoi(s)", "an integer"},
        {"size", "an integer"}, {"(size + 1)", "an integer"}, {"d", "a real number"}, {"f", "a real number"}, {"1.5", "a real number"},
        {"half()", "a real number"}, {"atof(s)", "a real number"}, {"q", "a pointer to something other than 'char'"},
        {"numbers", "a pointer to something other than 'char'"}};
    for (auto& other : others) {
        expect_type_error("t = s + " + other.first + ";", other.second + " cannot be added to a string");
        expect_type_error("t = " + other.first + " + s;", other.second + " cannot be added to a string");
        for (const std::string op : {"==", "!=", "<", "<=", ">", ">="}) {
            expect_type_error("if (s " + op + " " + other.first + ") { }", other.second + " cannot be compared with a string");
            expect_type_error("n = " + other.first + " " + op + " \"a\";", other.second + " cannot be compared with a string");
        }
    }
    for (const std::string other : {"xs", "ss", "list()", "a", "named"}) {
        expect_type_error("t = s + " + other + ";", "cannot be used in arithmetic");
        expect_type_error("if (s == " + other + ") { }", "cannot be compared with a string");
        expect_type_error("while (" + other + " < s) { }", "cannot be compared with a string");
    }
    expect_type_error("t = s + p;", "struct Point cannot be used as an operand", "struct.type");
    expect_type_error("if (p == s) { }", "struct Point cannot be used as an operand", "struct.type");
}

TEST(StringOperandTest, TheErrorTellsWhatToWrite) {
    expect_type_error("t = t + s[1];", "write the character to a 'char[2]', with a 0 after it, and add that to a string, as in '\"\" + buffer'");
    expect_type_error("t = t + n;", "write the number to a 'char[32]' with 'snprintf', and add that to a string, as in '\"\" + buffer'");
    expect_type_error("if (s == 65) { }", "use an index, such as 's[0]'");
    expect_type_error("t = t + l;", "declare it as 'pointer<char>'");
    EXPECT_EQ(compile_error(kOperands + "t = t + 65;\nreturn 0; }").find("pointer<char>"), std::string::npos);
    for (const std::string use : {"t = getenv(\"A\");", "var b: char[2] = \"b\"; t = b;", "var u: string = getenv(\"A\");"})
        EXPECT_NE(compile_error(kOperands + use + "\nreturn 0; }").find("write '\"\" + buffer'"), std::string::npos) << use;
    EXPECT_NE(compile_error(kOperands + "t = s[1];\nreturn 0; }").find("write the character to a 'char[2]'"), std::string::npos);
}

TEST(StringOperandTest, OtherArithmeticIsAnError) {
    for (const std::string value : {"s - 1", "1 - s", "s - t", "s * 2", "s / n", "s % 2", "-s", "s - 1.5", "s - getenv(\"A\")"})
        expect_type_error("l = " + value + ";", "a string cannot be used in arithmetic");
}

TEST(StringOperandTest, AStringIsNotANumber) {
    for (const std::string use : {"n = s;", "c = s;", "d = s;", "f = s;", "var m: int = s;", "var m: double = s;", "a.x = s;", "p.x = s;", "p = Point(x=s);",
                                  "xs[0] = s;", "ds[0] = s;", "xs.push(s);", "xs = [s];", "numbers[0] = s;", "var m: char[2] = {s, 0};", "*q = s;", "s[0] = t;",
                                  "take(s, 1);", "take(1, s);", "return s;", "xs.remove(s);", "ds.remove(s);"})
        expect_type_error(use, "a string cannot be used as ");
    for (const std::string use : {"n = a;", "d = a;", "xs[0] = a;", "take(a, 1);", "return named;"}) expect_type_error(use, ", which is a number");
    // A `long` can keep the address of a string.
    EXPECT_EQ(compile_error(kOperands + "l = s;\nreturn 0; }"), "");
    for (const std::string use : {"ss.remove(5);", "ss.remove(s[0]);", "ss.remove(1.5);", "ss.remove(xs);", "ss[0] = 5;", "ss.push(5);", "t = 5;"})
        EXPECT_EQ(compile_error(kOperands + use + "\nreturn 0; }").compare(0, 2, "3:"), 0) << use;
}

TEST(StringOperandTest, AStringIsNotACondition) {
    for (const std::string use : {"if (s) { }", "while (s) { }", "for (i = 0; s; i = i + 1) { }", "if (s + t) { }", "if (\"\") { }"})
        expect_type_error(use, "a string cannot be used as a condition; compare it, as in 's != \"\"' or 's != null'");
}

TEST(StringOperandTest, TheStepOfALoopHasThePositionOfTheLoop) {
    expect_type_error("for (i = 0; i < 2; t = t + i) {\ni = i + 1;\n}", "an integer cannot be added to a string");
}

TEST(StringOperandTest, ARealNumberIsNotComparedWithNull) {
    for (const std::string use : {"if (d == null) { }", "if (null != f) { }", "if (atof(s) == null) { }"})
        expect_type_error(use, "a real number cannot be compared with null");
}

TEST(StringOperandTest, TextFromCIsAccepted) {
    EXPECT_EQ(run_llvm(
        "import \"stdlib.h\"; import \"string.h\"; class Keep { var at: pointer; constructor() { this.at = null; } } "
        "func join(a: string?, b: pointer<char>) -> string { if (a == null || b == null) { return \"\"; } return a + b; }\n"
        "func main() -> int {\n"
        "  var b: char[4] = \"xyz\"; var s: string = \"\" + b; if (s != \"xyz\" || s != b || b != s) { return 1; }\n"
        "  let first: pointer<char> = &b[1]; s = \"a\" + first + b; if (s != \"ayzxyz\") { return 2; }\n"
        "  s = \"\" + strstr(\"hello\", \"l\"); if (s != \"llo\" || s != strstr(\"hello\", \"l\") || s > strstr(\"hello\", \"lo\")) { return 3; }\n"
        "  s = \"\" + (strstr(\"hello\", \"l\") + 1); if (s != \"lo\") { return 4; }\n"
        "  let found = strstr(\"hello\", \"e\"); if (\"\" + found != \"ello\") { return 5; }\n"
        "  var made: long = calloc(4, 1); made[0] = 65; made[1] = s[0]; s = \"\" + made; free(made); if (s != \"Al\") { return 6; }\n"
        "  var late: long = 0; if (late == 0) { late = strstr(\"hello\", \"h\"); } if (\"\" + late != \"hello\") { return 7; }\n"
        "  var i: int = 0; var at: long = strstr(\"ab\", \"a\"); s = \"\"; while (i < 2) { s = s + at; at = at + 1; i = i + 1; } if (s != \"abb\") { return 8; }\n"
        "  var k = Keep(); k.at = strstr(\"hello\", \"o\"); let kept = k.at; if (kept == null) { return 9; } if (\"\" + kept != \"o\") { return 10; }\n"
        "  if (i == 2) { let inner: string = \"in\"; } s = \"b\" + inner; if (s != \"bin\" || inner == \"x\") { return 11; }\n"
        "  let none: string? = null; if (none != null || s == null || null == s) { return 12; }\n"
        "  if (join(\"a\", b) != \"axyz\" || join(null, b) != \"\") { return 13; }\n"
        "  let names: string?[] = [\"a\", null, \"b\"]; names.remove(\"b\"); names.remove(null); if (names.length != 1) { return 14; }\n"
        "  return 42; }"), 42);
}

// =======================================================
// Strings returned by functions are text, also when both operands are calls (#334)
// =======================================================
TEST(StringResultTest, CallsAreComparedByTheirText) {
    EXPECT_EQ(run_llvm(R"(
import "string.h"; func f(a: string) -> string { return a + ""; }
func maybe(n: int) -> string? { if (n == 0) { return null; } return f("m"); }
func main() -> int {
  if (!(f("x") == f("x")) || f("x") == f("y")) { return 1; }
  if (f("x") != f("x") || !(f("x") != f("y"))) { return 2; }
  if (!(f("a") < f("b")) || f("b") < f("a") || f("a") < f("a")) { return 3; }
  if (!(f("b") > f("a")) || f("a") > f("b") || f("a") > f("a")) { return 4; }
  if (!(f("a") <= f("a")) || f("b") <= f("a") || !(f("a") >= f("a")) || f("a") >= f("b")) { return 5; }
  if (f("x") + f("y") != f("xy") || f("x") + f("y") + f("z") != f("x") + (f("y") + f("z"))) { return 6; }
  if (maybe(0) != null || maybe(1) == null || maybe(0) == maybe(1) || maybe(1) != maybe(1) || maybe(0) != maybe(0)) { return 7; }
  // Text from C, which has the type of a number
  var b: char[4] = "xyz"; let p: pointer<char> = &b[1]; var at: long = strstr("hello", "lo");
  if (f("xyz") != b || b != f("xyz") || f("yz") != p || f("lo") != at || strstr("hello", "lo") != f("lo")) { return 8; }
  if (f("a") + b != "axyz" || p + f("a") != "yza" || f("a") + at != "alo" || strstr("hello", "lo") + f("a") != "loa") { return 9; }
  return 42; }
)"), 42);
}

TEST(StringResultTest, AStringIsNotARealArgument) {
    for (std::string value : {"s", "f(s)", "s + s"}) {
        std::string error;
        try {
            llvm_emit_ir("import \"math.h\";\nfunc f(a: string) -> string { return a; }\nfunc main() -> int { let s: string = \"1\";\nlet r = sqrt(" + value + "); return 0; }");
        } catch (const std::exception& e) {
            error = e.what();
        }
        EXPECT_EQ(error, "4:9: argument 1 of the C function 'sqrt' is a real number, not a string") << value;
    }
}
