#include <gtest/gtest.h>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include "../include/parser.hpp"
#include "../include/lexer.hpp"
#include "../include/cpu.hpp"
#include "snippet_parser.hpp"

static vector<Function *> pointer_parse(const string &source) {
    Lexer lexer; SnippetParser parser;
    auto tokens = lexer.lex(source);
    return parser.parse(tokens);
}
static string pointer_ir(const string &source) {
    auto program = pointer_parse(source);
    std::ostringstream out; LLVMGenCtx ctx(out);
    for (auto f : program) if (!f->isImport()) ctx.defined_funcs.insert(f->getName());
    for (auto f : program) f->llvm_pre_register(ctx);
    for (auto f : program) f->llvm_emit(ctx);
    return out.str();
}
static int pointer_vm(const string &source) {
    auto program = pointer_parse(source);
    map<string, int> functions; vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), Code::makeCode(Code::CALL, functions.at("main"), 0));
    codes.insert(codes.begin()+1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin()+2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin()+3, Code::makeCode(Code::EXIT, 0, 0));
    CPU cpu; cpu.set(codes); return cpu.exe();
}
static int pointer_native(const string &source, const string &flags = "") {
    auto ir = pointer_ir(source);
    char ll[] = "/tmp/dorothy_pointer_XXXXXX.ll", bin[] = "/tmp/dorothy_pointer_XXXXXX";
    close(mkstemps(ll,3)); close(mkstemp(bin));
    { std::ofstream out(ll); out << ir; }
    string errors = string(bin)+".err";
    int status = system(("clang -Wno-override-module " + flags + " " + string(ll) + " -o " + bin + " -lm 2>" + errors).c_str());
    if (status) {
        std::ifstream in(errors); std::ostringstream message; message << in.rdbuf();
        remove(ll); remove(bin); remove(errors.c_str());
        throw std::runtime_error(message.str());
    }
    status = system(bin);
    remove(ll); remove(bin); remove(errors.c_str());
    if (!WIFEXITED(status)) throw std::runtime_error("pointer sample terminated abnormally");
    return WEXITSTATUS(status);
}
static void pointer_both(const string &source, int expected) {
    EXPECT_EQ(pointer_vm(source), expected);
    EXPECT_EQ(pointer_native(source), expected);
}

TEST(PointerTest, DefaultAndExplicitNullAreIdentical) {
    pointer_both("func main() -> int { var p: pointer; var q: pointer = pointer.null; "
        "if(p != null) { return 1; } if(q != null) { return 2; } "
        "if(pointer.null != null) { return 3; } if(null != pointer.null) { return 4; } "
        "if(p != q) { return 5; } p = null; q = pointer.null; return 42; }",42);
}
TEST(PointerTest, TypedNullSupportsInference) {
    pointer_both("func main() -> int { var p = pointer.null; if(p == null) { return 42; } return 0; }",42);
}
TEST(PointerTest, AddressReadWriteAndReset) {
    pointer_both("func main() -> int { var value: long = 41; var p: pointer = &value; "
        "if(p == null) { return 1; } *p = *p + 1; "
        "if(value != 42) { return 2; } p = pointer.null; if(p == null) { return 42; } return 3; }",42);
}
TEST(PointerTest, FunctionArgumentsAndReturns) {
    pointer_both("func identity(p: pointer) -> pointer { return p; } "
        "func main() -> int { var value: long = 41; var p = identity(&value); "
        "if(p == null) { return 0; } *p = 42; identity(pointer.null); return value; }",42);
}
TEST(PointerTest, StructFieldsAndMethodReturns) {
    pointer_both("struct Holder { var address: pointer; } impl Holder { func set(p: pointer) { this.address = p; } "
        "func get() -> pointer { return this.address; } } "
        "func main() -> int { var h = Holder(); if(h.address != null) { return 1; } "
        "var value: long = 41; h.set(&value); var p = h.get(); "
        "if(p == null) { return 2; } *p = 42; return value; }",42);
}
TEST(PointerTest, ClassFieldsAndPointerMethodsBehindAny) {
    EXPECT_EQ(pointer_native("trait Source { func get() -> pointer; } "
        "class Base { var address: pointer; constructor(p: pointer) { this.address = p; } } "
        "impl Source for Base { func get() -> pointer { return this.address; } } "
        "class Child { var base: any Source; constructor(p: pointer) { this.base = Base(p); } } "
        "impl Source for Child { func get() -> pointer { return this.base.get(); } } "
        "func main() -> int { var value: long = 41; var h = Child(&value); "
        "var p = h.get(); if(p == null) { return 1; } *p = 42; return value; }"),42);
}
TEST(PointerTest, PointerNullIsAlsoTheNullableClassNull) {
    EXPECT_EQ(pointer_native("class Node { var x: int; } "
        "func main() -> int { var node: Node? = pointer.null; if(node != null) { return 1; } "
        "node = null; if(node == pointer.null) { return 42; } return 2; }"),42);
}
TEST(PointerTest, NativePointerArrayElements) {
    for (const string spelling : {"Array<pointer>", "pointer[]"}) {
        EXPECT_EQ(pointer_native("func main() -> int { var value: long = 41; "
            "var addresses: " + spelling + " = [pointer.null, &value]; "
            "var p = addresses[1]; if(p == null) { return 1; } *p = 42; return value; }"),42);
    }
}

TEST(PointerTest, CPointerReturnAndArguments) {
    EXPECT_EQ(pointer_native("import \"stdlib.h\"; func main() -> int { free(null); free(pointer.null); var p: pointer = malloc(8); "
        "if(p == pointer.null) { return 1; } *p = 42; var value: long = *p; free(p); return value; }"),42);
}
TEST(PointerTest, NullDereferenceAndWrongTypesAreRejected) {
    for (auto source : {
        "func main() -> int { var p: pointer; return *p; }",
        "func main() -> int { var p: pointer = pointer.null; *p = 42; return 0; }",
        "func main() -> int { var p: pointer = 42; return 0; }",
        "func main() -> int { var p: pointer = 2.5; return 0; }",
        "func main() -> int { var p: pointer = \"hello\"; return 0; }"})
        EXPECT_THROW(pointer_parse(source), CompileError) << source;
}
TEST(PointerTest, NullConstantCannotBeAssignedOrUseUnknownMember) {
    EXPECT_THROW(pointer_ir("func main() -> int { pointer.null = null; return 0; }"), CompileError);
    EXPECT_THROW(pointer_parse("func main() -> int { var p: pointer = pointer.unknown; return 0; }"), ParseError);
}
TEST(PointerTest, NativeRepresentationUsesPointerAbi) {
    auto ir = pointer_ir("func identity(p: pointer) -> pointer { return p; } "
        "func main() -> int { var p: pointer; p = identity(pointer.null); if(p == null) { return 0; } return 1; }");
    EXPECT_NE(ir.find("define ptr @identity(ptr"),string::npos);
    EXPECT_NE(ir.find("alloca ptr"),string::npos);
    EXPECT_NE(ir.find("store ptr null"),string::npos);
}

TEST(PointerTest, PointerFieldsAndMissingReturnsDefaultToNull) {
    EXPECT_EQ(pointer_native("class Handle { var address: pointer; "
        "} impl Handle { func empty() -> pointer {} func get() -> pointer { return this.address; } } "
        "func empty() -> pointer {} func main() -> int { var h = Handle(); "
        "if(h.get() != null) { return 1; } if(h.empty() != pointer.null) { return 2; } "
        "if(empty() == null) { return 42; } return 3; }"),42);
}
TEST(PointerTest, PointerAbiCannotBeChangedByImplOrMain) {
    EXPECT_THROW(pointer_parse("trait Base { func get() -> pointer; } class Child { } "
        "impl Base for Child { func get() -> long { return 0; } }"),ParseError);
    EXPECT_THROW(pointer_parse("func main() -> pointer { return pointer.null; }"),ParseError);
}

// #124: the VM memory lives on the heap, so a CPU object stays small enough
// for the default 1 MiB stack of a Windows build.
TEST(PointerTest, VmMemoryIsNotOnTheStack) {
    EXPECT_LT(sizeof(CPU), STACK_SIZE * sizeof(int));
}

TEST(PointerTest, PointerDemoRunsOnTheVm) {
    Parser parser;
    auto program = parser.parse_file("example/pointer_demo.dorothy");
    map<string, int> functions;
    vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), Code::makeCode(Code::CALL, functions.at("main"), 0));
    codes.insert(codes.begin() + 1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin() + 2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin() + 3, Code::makeCode(Code::EXIT, 0, 0));
    CPU cpu;
    cpu.set(codes);
    EXPECT_EQ(cpu.exe(), 0);
}

// ===== #214: `*p` has the width and the kind of the type `p` points to =====

// Runs `source` once for each primitive type, with @T replaced by the type and
// @3, @5, ... by a literal of that type.
static void pointer_each_type(const string &source) {
    for (const string type : {"char", "int", "long", "float", "double"}) {
        SCOPED_TRACE(type);
        bool real = type == "float" || type == "double";
        string text;
        for (size_t i = 0; i < source.size(); ++i) {
            if (source[i] != '@') { text += source[i]; continue; }
            char c = source[++i];
            text += c == 'T' ? type : string(1, c) + (real ? ".0" : "");
        }
        pointer_both(text, 42);
    }
}

TEST(PointerDerefTest, ReadsThePointee) {
    pointer_each_type("func main() -> int { var b: @T = @5; var a: @T = @3; var c: @T = @6; var p: pointer<@T> = &a; "
        "if (*p != @3) { return 1; } a = -@7; if (*p != -@7) { return 2; } "
        "p = &b; if (*p != @5) { return 3; } p = &c; if (*p != @6) { return 4; } return 42; }");
}
TEST(PointerDerefTest, WritesOnlyThePointee) {
    pointer_each_type("func main() -> int { var a: @T = @3; var b: @T = @5; var c: @T = @6; "
        "var p: pointer<@T> = &b; *p = @9; if (a != @3) { return 1; } if (c != @6) { return 2; } if (b != @9) { return 3; } "
        "p = &a; *p = -@8; if (a != -@8) { return 4; } if (b != @9) { return 5; } if (c != @6) { return 6; } "
        "p = &c; *p = @7; if (a != -@8) { return 7; } if (b != @9) { return 8; } if (c != @7) { return 9; } return 42; }");
}
TEST(PointerDerefTest, IsAnOperandOfEveryOperator) {
    pointer_each_type("func main() -> int { var a: @T = @8; var b: @T = @2; var p: pointer<@T> = &a; var q: pointer<@T> = &b; "
        "if (*p + *q != @8 + @2) { return 1; } if (*p - *q != @6) { return 2; } "
        "if (*p * *q != @8 * @2) { return 3; } if (*p / *q != @4) { return 4; } if (-*p != -@8) { return 5; } "
        "if (*p < *q) { return 6; } if (*p <= *q) { return 7; } if (*q > *p) { return 8; } if (*q >= *p) { return 9; } "
        "if (*p == *q) { return 10; } if (*p != *q && *p == @8) { *p = *p + *q; } "
        "if (a != @8 + @2) { return 11; } if (b != @2) { return 12; } return 42; }");
}
TEST(PointerDerefTest, IsAnArgumentAndAReturnValue) {
    pointer_each_type("func get(p: pointer<@T>) -> @T { if (p == null) { return @1; } return *p; } func same(x: @T) -> @T { return x; } "
        "func set(p: pointer<@T>, x: @T) -> int { if (p == null) { return 1; } *p = x; return 0; } func id(p: pointer<@T>) -> pointer<@T> { return p; } "
        "func main() -> int { var a: @T = @3; var b: @T = @5; var c: @T = @6; "
        "if (get(&b) != @5) { return 1; } var p: pointer<@T> = &b; if (same(*p) != @5) { return 2; } "
        "set(p, @9); if (a != @3) { return 3; } if (b != @9) { return 4; } if (c != @6) { return 5; } "
        "var q = id(&c); if (q == null) { return 6; } *q = @7; if (*q != @7) { return 7; } "
        "if (b != @9) { return 8; } if (c != @7) { return 9; } return 42; }");
}
TEST(PointerDerefTest, AnInferredPointerKnowsItsPointee) {
    pointer_each_type("func main() -> int { var a: @T = @3; var b: @T = @5; var c: @T = @6; var p = &b; "
        "if (*p != @5) { return 1; } *p = @9; *&c = @7; if (a != @3) { return 2; } if (b != @9) { return 3; } if (c != @7) { return 4; } "
        "var x = *p; var q = &x; *q = @4; if (x != @4) { return 5; } if (b != @9) { return 6; } "
        "var y = -*p + @1; var r = &y; if (*r != -@8) { return 7; } *r = @2; if (y != @2) { return 8; } return 42; }");
}
TEST(PointerDerefTest, FieldsKeepThePointeeType) {
    pointer_each_type("struct Pair { var a: @T; var b: @T; var p: pointer<@T>; } "
        "impl Pair { func get() -> pointer<@T> { return this.p; } } "
        "func main() -> int { var s = Pair(); var c: @T = @6; s.a = @3; s.b = @5; s.p = &s.b; var p = s.get(); "
        "if (p == null) { return 1; } if (*p != @5) { return 2; } *p = @9; "
        "if (s.a != @3) { return 3; } if (s.b != @9) { return 4; } if (c != @6) { return 5; } "
        "if (s.p != null) { *s.p = @7; } if (s.a != @3) { return 6; } if (s.b != @7) { return 7; } return 42; }");
}
TEST(PointerDerefTest, FixedArraysUseTheirElementType) {
    pointer_each_type("func main() -> int { var xs: @T[3]; xs[0] = @1; xs[1] = @2; xs[2] = @3; if (*xs != @1) { return 1; } *xs = @7; "
        "if (*&xs[0] != @7) { return 2; } if (*&xs[1] != @2) { return 3; } var p = &xs[1]; if (*p != @2) { return 4; } *p = @8; "
        "if (*&xs[0] != @7) { return 5; } if (*&xs[1] != @8) { return 6; } if (*&xs[2] != @3) { return 7; } "
        "if (p[0] != @8) { return 8; } p[1] = @9; if (p[1] != @9) { return 9; } if (*&xs[1] != @8) { return 10; } "
        "if (*&xs[2] != @9) { return 11; } return 42; }");
}
TEST(PointerDerefTest, PointersToPointers) {
    pointer_each_type("func main() -> int { var a: @T = @3; var b: @T = @5; var c: @T = @6; var p: pointer<@T> = &a; "
        "var pp: pointer<pointer<@T> > = &p; if (**pp != @3) { return 1; } *pp = &b; **pp = @9; "
        "if (*p != @9) { return 2; } if (a != @3) { return 3; } if (b != @9) { return 4; } if (c != @6) { return 5; } "
        "var q = *pp; *q = @7; if (b != @7) { return 6; } *pp = pointer.null; if (p != null) { return 7; } return 42; }");
}
TEST(PointerDerefTest, UntypedPointersUseALong) {
    const string source = "func main() -> int { var big: long = 1000000000; big = big * 5; var a: long = big; var p: pointer = &a; "
        "if (*p != big) { return 1; } *p = *p + 1; if (a != big + 1) { return 2; } return 42; }";
    EXPECT_EQ(pointer_native(source), 42);
    EXPECT_NE(pointer_ir("func main() -> int { var a: int; var p: pointer = &a; return *p; }").find("load i64, ptr %ptr."), string::npos);
}
TEST(PointerDerefTest, ReadsAndWritesForeignMemory) {
    EXPECT_EQ(pointer_native("import \"stdlib.h\"; func main() -> int { var p: pointer<int> = calloc(2, 4); "
        "if (p == null) { return 1; } p[1] = 7; *p = -1; if (p[0] != -1) { return 2; } if (p[1] != 7) { return 3; } "
        "if (*(p + 1) != 7) { return 4; } free(p); return 42; }"), 42);
}
TEST(PointerDerefTest, PointersToClassesKeepReferenceCounts) {
    EXPECT_EQ(pointer_native("import \"stdio.h\"; class Node { var x: int; constructor(x: int) { this.x = x; } } "
        "func swap(p: pointer<Node>) -> int { if (p == null) { return 1; } var i: int = 0; while (i < 100) { *p = Node(i); i = i + 1; } return 0; } "
        "func get(p: pointer<Node>) -> Node { if (p == null) { return Node(0); } return *p; } "
        "func main() -> int { var n: Node = Node(1); var keep: Node = n; var p: pointer<Node> = &n; if ((*p).x != 1) { return 1; } "
        "swap(p); if (n.x != 99) { return 2; } if (keep.x != 1) { return 3; } var m: Node = *p; *p = keep; "
        "if (m.x != 99) { return 4; } if (n.x != 1) { return 5; } var g: Node = get(p); if (g.x != 1) { return 6; } *p = *p; "
        "if (n.x != 1) { return 7; } return 42; }"), 42);
}
TEST(PointerDerefTest, PointersToStringsAndArraysKeepReferenceCounts) {
    EXPECT_EQ(pointer_native("func main() -> int { var s: string = \"a\"; var keep: string = s + \"b\"; s = keep; var p: pointer<string> = &s; "
        "if (*p != \"ab\") { return 1; } *p = *p + \"c\"; if (s != \"abc\") { return 2; } if (keep != \"ab\") { return 3; } "
        "var t: string = *p; *p = \"z\"; if (t != \"abc\") { return 4; } if (s + *p != \"zz\") { return 5; } "
        "var xs: Array<int> = [1, 2]; var q: pointer<Array<int> > = &xs; *q = [4, 5, 6]; if (xs.length != 3) { return 6; } "
        "if ((*q)[1] != 5) { return 7; } return 42; }"), 42);
}
TEST(PointerDerefTest, ReadsTheBytesOfAString) {
    EXPECT_EQ(pointer_native("func main() -> int { var s: string = \"abc\"; var p = &s[1]; if (*p != 98) { return 1; } return 42; }"), 42);
}
TEST(PointerDerefTest, StructsCannotBeDereferenced) {
    for (auto use : {"var x = *p;", "*p = P();", "var x = p[0];"})
        EXPECT_THROW(pointer_parse(string("struct P { var x: int; } func f(p: pointer<P>) -> int { if (p == null) { return 0; } ") +
                                   use + " return 1; } func main() -> int { return 0; }"), CompileError) << use;
}
TEST(PointerDerefTest, ValuesAreCheckedAgainstThePointee) {
    EXPECT_THROW(pointer_parse("func main() -> int { var a: int; var p: pointer<int> = &a; *p = null; return 0; }"), CompileError);
    EXPECT_THROW(pointer_parse("func main() -> int { var s: string = \"a\"; var p: pointer<string> = &s; *p = 1; return 0; }"), CompileError);
}

// ===== #219: the elements of a dynamic array have no address =====

static string pointer_error(const string &source) {
    try { pointer_ir(source); } catch (const CompileError &e) { return e.what(); }
    return "";
}
// #349: a value that is not stored somewhere
TEST(PointerTest, OnlyPlacesAreAssignedAndHaveAnAddress) {
    const string start = "struct P { var x: int; } func num() -> int { return 1; }\n"
                         "func main() -> int { var n: int = 2; var s: string = \"b\"; var xs: int[] = [1]; var p: pointer = &n;\n";
    const std::pair<string, vector<string>> wrong[] = {
        {"error[assign.target]", {"1 = n;", "n + 1 = 2;", "num() = 1;", "\"a\" = s;", "&n = 1;", "null = 1;", "(n == 1) = 2;", "-n = 1;", "!n = 1;",
                                  "let t = (\"a\") = s;", "(n = 1) = 2;", "xs.size() = 2;", "xs.length = 3;", "if (1 = n) { }", "while (1 = n) { }",
                                  "for (1 = n; n < 3; n = n + 1) { }"}},
        {"error[address.target]", {"p = &1;", "p = &(n + 1);", "p = &num();"}}};
    for (auto &entry : wrong)
        for (auto &statement : entry.second)
            EXPECT_EQ(pointer_error(start + statement + " return 0; }").compare(0, 4 + entry.first.size(), "3:1: " + entry.first, 0, 4 + entry.first.size()), 0)
                << statement << "\n" << pointer_error(start + statement + " return 0; }");
    EXPECT_EQ(pointer_error(start + "var v = P(x = 1); n = v.x = xs[0] = *(&n + 0) = 5; (n) = 1; if ((n = 2) == 2) { p = &v.x; } return 0; }"), "");
}
// #339: comparisons that would only compare addresses
TEST(PointerTest, ValuesOfDifferentKindsAreNotCompared) {
    const string start = "import \"stdlib.h\"; trait T { } class K { var x: int; } class L { var x: int; } impl T for K { }\n"
                         "func main() -> int { var n: int = 2; let p = &n; var h: long = 1; let k = K(); let a = [1]; let t: any T = k; let z: K? = null;\n";
    const std::pair<string, vector<string>> wrong[] = {
        {"has no order", {"a < a", "a >= [1]", "k > k", "k <= 1", "1 < a", "t < t", "z < k"}},
        {"cannot be compared with an integer", {"a == 1", "n != a", "a == h", "k == n", "1 + 1 == k", "t == 1", "k == abs(1)"}},
        {"cannot be compared with a real number", {"a == 1.5", "k != 1.5", "p < 1.5", "1.5 == p", "p >= atof(\"1\")"}},
        {"cannot be compared with a pointer to something else", {"a == p", "p != k"}},
        {"cannot be compared with an instance of class", {"a == k", "k == L()"}},
        {"they are never the same array", {"a == [\"a\"]", "a == [1.5]", "[a] == a", "[k] == [L()]"}}};
    for (auto &entry : wrong)
        for (auto &comparison : entry.second) {
            const string message = pointer_error(start + "let r = " + comparison + "; return 0; }");
            EXPECT_EQ(message.find("3:1: error[operand.type]: "), 0u) << comparison << "\n" << message;
            EXPECT_NE(message.find(entry.first), string::npos) << comparison << "\n" << message;
        }
    for (const string comparison : {"a == a", "a != [1]", "[a] == [a]", "k == K()", "t == k", "z != k", "k == null", "a != null", "p == null", "p < &n", "p == 0", "p != h",
                                    "k == malloc(1)", "a == malloc(1)", "h == k", "z == pointer.null"})
        EXPECT_EQ(pointer_error(start + "h = k; let r = " + comparison + "; return 0; }"), "") << comparison;
}
static void expect_no_element_address(const string &before, const string &statement) {
    string message = pointer_error(before + "\nfunc main() -> int {\n" + statement + "\nreturn 0; }");
    EXPECT_EQ(message.compare(0, 2, "3:"), 0) << statement << "\n" << message;
    EXPECT_NE(message.find("error[array.address]"), string::npos) << statement << "\n" << message;
}
TEST(DynamicArrayAddressTest, IsRejectedForEveryElementType) {
    for (const string item : {"char 1", "int 1", "long 1", "float 1.5", "double 1.5", "string \"a\"", "pointer null", "Node Node()"}) {
        string type = item.substr(0, item.find(' ')), value = item.substr(item.find(' ') + 1);
        for (const string array : {"Array<" + type + ">", type + "[]"})
            expect_no_element_address("class Node { var x: int; }", "var xs: " + array + " = [" + value + "]; var p = &xs[0];");
    }
}
TEST(DynamicArrayAddressTest, IsRejectedForEveryIndexAndUse) {
    for (const string use : {"var p: pointer<int> = &xs[1];", "var p: pointer = &xs[1];", "var p = &xs[3];", "var p = &xs[-1];",
                             "*&xs[0] = 9;", "var x = *&xs[0];", "take(&xs[0]);", "var p = &(xs[0]);", "var ps: pointer[] = [&xs[0]];"})
        expect_no_element_address("func take(p: pointer<int>) -> int { return 0; }", "var xs: Array<int> = [1, 2, 3]; " + use);
}
TEST(DynamicArrayAddressTest, IsRejectedForEveryArrayExpression) {
    for (const string use : {"var p = &inferred[0];", "var p = &b.xs[0];", "var p = &s.xs[0];", "var p = &make()[0];",
                             "var p = &nested[0][0];", "var q = &xs; var p = &(*q)[0];"})
        expect_no_element_address("class Box { var xs: int[]; constructor() { this.xs = [1]; } } struct S { var xs: int[]; constructor() { this.xs = [1]; } } func make() -> int[] { return [1]; }",
            "var xs: int[] = [1]; var inferred = [1]; var b = Box(); var s = S(); var nested: Array<Array<int> > = [[1]]; " + use);
}
TEST(DynamicArrayAddressTest, OtherAddressesStillWork) {
    EXPECT_EQ(pointer_native("class Node { var x: int; constructor(x: int) { this.x = x; } } struct P { var x: int; var y: int; } "
        "func main() -> int { var xs: int[] = [1, 2, 3]; var x = xs[1]; var p = &x; *p = 9; xs[1] = x; "
        "if (xs[1] != 9) { return 1; } if (xs.length != 3) { return 2; } "
        "var q = &xs; if ((*q)[2] != 3) { return 3; } var ns: Node[] = [Node(4)]; var r = &ns[0].x; *r = 5; "
        "if (ns[0].x != 5) { return 4; } var ss: pointer[] = [&x]; var t = ss[0]; if (t != &x) { return 5; } return 42; }"), 42);
}

// ===== #220: the elements of a fixed array have the width and the kind of its element type =====

TEST(FixedArrayTest, InitialValues) {
    pointer_each_type("func main() -> int { var xs: @T[3] = {@1, @2, @3}; var b: @T = @8; "
        "if (xs[0] != @1) { return 1; } if (xs[1] != @2) { return 2; } if (xs[2] != @3) { return 3; } "
        "if (b != @8) { return 4; } return 42; }");
}
TEST(FixedArrayTest, InitialValuesAreExpressions) {
    pointer_each_type("func twice(x: @T) -> @T { return x * @2; } "
        "func main() -> int { var xs: @T[3] = {@3, @3 + @1, twice(@3)}; "
        "if (xs[0] != @3) { return 1; } if (xs[1] != @4) { return 2; } if (xs[2] != @6) { return 3; } return 42; }");
}
TEST(FixedArrayTest, IntegerInitialValuesOfRealElements) {
    for (const string type : {"float", "double"}) {
        SCOPED_TRACE(type);
        pointer_both("func main() -> int { var n: int = 2; var xs: " + type + "[3] = {1, n, 2.5}; "
            "if (xs[0] != 1.0) { return 1; } if (xs[1] != 2.0) { return 2; } if (xs[2] != 2.5) { return 3; } "
            "if (xs[0] / 2.0 != 0.5) { return 4; } if (xs[1] / 4.0 != 0.5) { return 5; } return 42; }", 42);
    }
}
TEST(FixedArrayTest, AnElementIsAnOperandOfEveryOperator) {
    pointer_each_type("func main() -> int { var xs: @T[3]; xs[1] = @8; xs[2] = @2; "
        "if (xs[1] + xs[2] != @8 + @2) { return 1; } if (xs[1] - xs[2] != @6) { return 2; } "
        "if (xs[1] * xs[2] != @8 * @2) { return 3; } if (xs[1] / xs[2] != @4) { return 4; } if (-xs[1] != -@8) { return 5; } "
        "if (xs[1] < xs[2]) { return 6; } if (xs[1] <= xs[2]) { return 7; } if (xs[2] > xs[1]) { return 8; } "
        "if (xs[2] >= xs[1]) { return 9; } if (xs[1] == xs[2]) { return 10; } if (xs[1] != @8 || xs[2] != 2) { return 11; } "
        "xs[0] = xs[1] + xs[2]; if (xs[0] != @8 + @2) { return 12; } var x = xs[1]; if (x != @8) { return 13; } "
        "var y: @T = xs[2]; if (y != @2) { return 14; } return 42; }");
}
TEST(FixedArrayTest, AnElementIsAnArgumentAndAReturnValue) {
    pointer_each_type("func same(x: @T) -> @T { return x; } func second() -> @T { var xs: @T[2] = {@3, @5}; return xs[1]; } "
        "func main() -> int { var xs: @T[3] = {@1, @6, @7}; if (same(xs[1]) != @6) { return 1; } "
        "if (second() != @5) { return 2; } xs[0] = same(xs[2]); if (xs[0] != @7) { return 3; } "
        "if (xs[1] != @6) { return 4; } return 42; }");
}

// ===== #240: a negative `char` in a fixed array stays negative =====

TEST(FixedArrayTest, NegativeCharElements) {
    for (const string body : {
             "var xs: char[2]; xs[0] = -4; if (xs[0] != -4) { return 1; } return 42;",
             "var xs: char[2] = {-4, 1}; if (xs[0] != -4) { return 1; } return 42;",
             "var xs: char[2]; xs[0] = -4; if (*&xs[0] != -4) { return 1; } return 42;",
             "var x: char = -4; if (x != -4) { return 1; } return 42;",
             "var xs: char[2]; xs[0] = -4; if (xs[0] != *&xs[0]) { return 1; } return 42;",
             "var xs: char[2]; xs[0] = -128; xs[1] = 127; if (xs[0] != -128) { return 1; } if (xs[1] != 127) { return 2; } "
             "if (xs[0] + xs[1] != -1) { return 3; } if (xs[0] > 0) { return 4; } return 42;",
             "var xs: char[2]; xs[0] = -4; var x = xs[0]; xs[1] = xs[0]; if (x != -4) { return 1; } if (xs[1] != -4) { return 2; } return 42;"}) {
        SCOPED_TRACE(body);
        pointer_both("func main() -> int { " + body + " }", 42);
    }
}
TEST(FixedArrayTest, NegativeElementsOfEveryType) {
    pointer_each_type("func main() -> int { var xs: @T[2]; xs[1] = -@4; if (xs[1] != -@4) { return 1; } return 42; }");
}
// The bytes of a string are 0 to 255, also after a fixed array of the same name.
TEST(FixedArrayTest, StringBytesStayUnsigned) {
    EXPECT_EQ(pointer_native("func first(xs: string) -> int { return xs[0]; } "
        "func main() -> int { if (1) { var xs: char[2] = {-4, 1}; if (xs[0] != -4) { return 1; } } "
        "var s: string = \"\xE3\x81\x82\"; if (s[0] != 227) { return 2; } if (s[1] != 129) { return 3; } if (s[2] != 130) { return 4; } "
        "if (s[3] != 0) { return 5; } var xs: string = s; if (xs[0] != 227) { return 6; } if (first(s) != 227) { return 7; } return 42; }"), 42);
}

// #233: an initialized array can be declared anywhere in a function.
TEST(FixedArrayTest, InitialValuesAfterOtherVariables) {
    pointer_both("func main() -> int { var n: int = 3; var xs: int[3] = {4, 5, 6}; return n * 10 + xs[1]; }", 35);
    pointer_both("func main() -> int { var xs: int[3] = {4, 5, 6}; var n: int = 3; return n * 10 + xs[1]; }", 35);
    pointer_each_type("func main() -> int { var a: @T = @7; var xs: @T[2] = {@1, @2}; var b: @T = @8; var ys: @T[3] = {@3, xs[1], a}; "
        "var c: @T = @9; if (a != @7) { return 1; } if (b != @8) { return 2; } if (c != @9) { return 3; } "
        "if (xs[0] != @1) { return 4; } if (xs[1] != @2) { return 5; } if (ys[0] != @3) { return 6; } "
        "if (ys[1] != @2) { return 7; } if (ys[2] != @7) { return 8; } return 42; }");
}
TEST(FixedArrayTest, InitialValuesInAFunctionWithParameters) {
    pointer_each_type("func pick(a: @T, i: int, b: @T) -> @T { var xs: @T[3] = {a, @5, b}; if (a != @3) { return @1; } "
        "if (b != @7) { return @2; } if (i < 3) { return xs[i]; } return @9; } "
        "func main() -> int { var n: @T = @6; if (pick(@3, 0, @7) != @3) { return 1; } if (pick(@3, 1, @7) != @5) { return 2; } "
        "if (pick(@3, 2, @7) != @7) { return 3; } if (pick(@3, 3, @7) != @9) { return 4; } if (n != @6) { return 5; } return 42; }");
}
TEST(FixedArrayTest, InitialValuesInALoop) {
    pointer_both("func main() -> int { var sum: int = 0; var i: int = 0; while (i < 3) { var xs: int[2] = {i, i * 10}; "
        "sum = sum + xs[0] + xs[1]; i = i + 1; } return sum + i; }", 36);
}

// ===== #247: the value of an array, a string or an object is not an address =====

static void expect_error_at_line_3(const string &code, const string &statement) {
    string message = pointer_error("class Node { var x: int; var xs: int[]; constructor() { this.x = 1; this.xs = [1]; } } func node() -> Node { return Node(); } "
                                   "func list() -> int[] { return [1]; } func take(n: long) -> int { return 0; }\n"
                                   "func main() -> int { var xs: int[] = [1, 2, 3]; var s: string = \"abc\"; var a = Node(); var d: double = 1.0; var n: long = 0;\n" +
                                   statement + "\nreturn 0; }");
    EXPECT_EQ(message.compare(0, 2, "3:"), 0) << statement << "\n" << message;
    EXPECT_NE(message.find("error[" + code + "]"), string::npos) << statement << "\n" << message;
}
TEST(ManagedValueTest, CannotBeDereferenced) {
    for (const string use : {"n = *xs;", "*xs = 5;", "return *xs;", "if (*xs) { }", "n = *list();", "n = *[1, 2];", "n = *a.xs;", "*a.xs = 1;",
                             "var ys: int[][] = [[1]]; n = *ys[0];", "var p: pointer<int[]> = &xs; n = **p;", "var q = &*xs;", "let ys: int[] = [1]; n = *ys;",
                             "n = *s;", "*s = 1;", "n = *\"abc\";", "n = *(s + \"d\");", "n = *a;", "*a = 1;", "n = *node();", "n = *d;", "n = *1.5;"})
        expect_error_at_line_3("pointer.dereference", use);
}
TEST(ManagedValueTest, CannotBecomeANumber) {
    for (const string use : {"n = *(xs + 1);", "n = *(1 + xs);", "var m = xs - 8;", "n = xs * 1;", "n = *(a + 16);"}) expect_error_at_line_3("operand.type", use);
    for (const string use : {"n = xs;", "var m: long = xs;", "take(xs);", "return xs;", "a.x = xs;", "var m: long[1] = {xs};"}) expect_error_at_line_3("array.type", use);
    for (const string use : {"n = a[0];", "a[0] = 1;", "n = d[0];"}) expect_error_at_line_3("array.receiver", use);
}
// #280: an array of `int` would receive numbers that do not fit.
TEST(ManagedValueTest, ArraysOfDifferentIntegersAreDifferent) {
    const vector<string> types = {"char", "int", "long"};
    for (auto &from : types) for (auto &to : types) {
        const string declared = "struct Q { var ys: Array<" + to + ">?; } class Box { var ys: " + to + "[]; constructor(ys: " + to + "[]) { this.ys = ys; } }\n"
                                "func take(ys: " + to + "[]) -> int { return ys.length; } func give() -> " + from + "[] { return [1]; }\n"
                                "func convert(xs: " + from + "[], yss: " + to + "[][], b: Box) -> " + to + "[] {\n";
        for (const string use : {"var ys: " + to + "[] = xs;", string("yss[0] = xs;"), string("yss.push(xs);"), string("b.ys = xs;"), string("take(xs);"),
                                 string("take(give());"), string("var c = Box(xs);"), string("var q = Q(ys=xs);"), string("yss = [xs];"),
                                 "var zs: Array<Array<" + from + ">> = [xs]; yss = zs;", string("return xs;")}) {
            const string message = pointer_error(declared + use + "\nreturn [1]; }\nfunc main() -> int { return 0; }");
            if (from == to) { EXPECT_EQ(message, "") << use; continue; }
            EXPECT_EQ(message.compare(0, 2, "4:"), 0) << use << "\n" << message;
            EXPECT_NE(message.find("error[array.type]: an array of " + from + " cannot be converted to an array of " + to), string::npos) << use << "\n" << message;
        }
    }
    // A literal takes the type that is declared. Variables keep their own in one without a type.
    EXPECT_EQ(pointer_error("func take(xs: char[], ys: long[][]) -> int { return 0; } func main() -> int { var xs: int[] = [1]; var ys: int[] = []; var both = [xs, ys]; "
                            "var zs: int[][] = [xs, [2], []]; zs = both; var ws: long[] = [xs[0]]; return take([1], [[1], ws]); }"), "");
}
// #295: a number that is known when the program is compiled must fit where it is stored.
static const string kPlaces =
    "struct S { var i: int; } class B { var i: int; var c: char; constructor(i: int) { this.i = i; this.c = 1; } }\n"
    "impl B { func set(c: char) { this.c = c; } } func g(n: int) -> int { return n; } func wide(n: long) -> long { return n; } func all(a: int[]) -> int { return a[0]; }\n"
    "func main() -> int { var b = B(1); var s = S(); var n = [1, 2]; var m = [[1]]; var x: int = 1; var l = 1; var c: char = 1; var p = &x; var f: int[2] = {1};\n";
static string does_not_fit(const string &number, const string &where, const string &type) {
    return "4:1: error[integer.range]: " + number + " cannot be used as " + where + ", because " + (type == "int" ? "an " : "a ") + type + " holds numbers from ";
}
TEST(IntegerRangeTest, KnownNumbersMustFit) {
    struct Case { string code, number, where, type; };
    const string big = "2147483648";
    for (const Case &one : vector<Case>{
             {"let y: int = 5000000000;", "5000000000", "variable 'y'", "int"},
             {"x = 2147483648;", big, "assignment target", "int"},
             {"x = -2147483649;", "-2147483649", "assignment target", "int"},
             {"x = 65536 * 65536;", "4294967296", "assignment target", "int"},
             {"x = 5000000000 / -1;", "-5000000000", "assignment target", "int"},
             {"x = 5000000001 % 5000000000 + 2147483647;", big, "assignment target", "int"},
             {"g(2147483648);", big, "argument 'n' to g", "int"},
             {"x = g(2147483648);", big, "argument 'n' to g", "int"},
             {"B(2147483648);", big, "argument 'i' to B", "int"},
             {"b.set(128);", "128", "argument 'c' to set", "char"},
             {"return 2147483648;", big, "return value", "int"},
             {"b.i = 2147483648;", big, "assignment target", "int"},
             {"b.c = -129;", "-129", "assignment target", "char"},
             {"s = S(i=2147483648);", big, "field 'i' of S", "int"},
             {"s.i = 2147483648;", big, "assignment target", "int"},
             {"n[0] = 2147483648;", big, "array element", "int"},
             {"n.push(2147483648);", big, "array element", "int"},
             {"n.remove(2147483648);", big, "argument to remove", "int"},
             {"let y: int[] = [1, 2147483648];", big, "array literal element", "int"},
             {"let y: int[][] = [[1], [2147483648]];", big, "array literal element", "int"},
             {"m.push([2147483648]);", big, "array literal element", "int"},
             {"all([2147483648]);", big, "array literal element", "int"},
             {"var y: int[2] = {1, 2147483648};", big, "fixed array element", "int"},
             {"f[1] = 2147483648;", big, "array element", "int"},
             {"*p = 2147483648;", big, "assignment target", "int"},
             {"p[0] = 2147483648;", big, "array element", "int"},
             {"for (x = 2147483648; x < 3; x = x + 1) { }", big, "assignment target", "int"},
             {"c = 200;", "200", "assignment target", "char"},
             {"let y: char[] = [128];", "128", "array literal element", "char"},
             {"let y: long = 9223372036854775807 + 1;", "9223372036854775808", "variable 'y'", "long"},
             {"let y = 9223372036854775807 * 9223372036854775807;", "85070591730234615847396907784232501249", "variable 'y'", "long"},
             {"wide(-9223372036854775807 - 2);", "-9223372036854775809", "argument 'n' to wide", "long"},
             {"x = 9223372036854775807 * 4 / 4;", "36893488147419103228", "assignment target", "int"}}) {
        const string message = pointer_error(kPlaces + one.code + " return 0; }"), wanted = does_not_fit(one.number, one.where, one.type);
        EXPECT_EQ(message.substr(0, wanted.size()), wanted) << one.code;
    }
    // The type that an array takes from its elements can be changed.
    for (const string code : {"n.push(2147483648);", "n[0] = 2147483648;", "n.remove(2147483648);"})
        EXPECT_NE(pointer_error(kPlaces + code + " return 0; }").find("; declare the type of the variable, as in 'var n: long[] = ...'"), string::npos) << code;
    EXPECT_EQ(pointer_error(kPlaces + "var y: int[] = []; y.push(2147483648); return 0; }").find("declare the type"), string::npos);
}
TEST(IntegerRangeTest, NumbersAtTheLimitsAndValuesOfTheProgram) {
    for (const string code : {"x = 2147483647; x = -2147483648; c = 127; c = -128;", "x = 5000000000 - 4999999999;", "x = 7 / 0;",
                              "l = 5000000000; let y: long[] = [5000000000];", "l = 9223372036854775807; l = -9223372036854775807 - 1;",
                              "l = 9223372036854775807 + 1 - 1;", "var d: double = 5000000000; var r: float = 5000000000;", "wide(5000000000);",
                              "if (x == 5000000000 || g(1) < 5000000000) { return 1; }", "l = 5000000000; x = l; g(l); n.push(l); c = x;", "x = l * 5000000000;"})
        EXPECT_EQ(pointer_error(kPlaces + code + " return 0; }"), "") << code;
    EXPECT_EQ(pointer_error("func f() { return 5000000000; } func main() { return f(); }"), "");
    // The arguments of a C function have the types of its header.
    EXPECT_EQ(pointer_error("import \"stdlib.h\"; func main() -> int { labs(5000000000); return 0; }"), "");
    // A number that the program calculates keeps its lower bits.
    pointer_both("func g(n: int) -> int { return n; } func back() -> int { var l = 4294967301; return l; } func main() -> int { var l = 4294967301; var x: int = l; if (x != 5 || g(l) != 5 || back() != 5) { return 1; } "
                 "x = l + 1; if (x != 6) { return 2; } var c: char = l + 123; if (c != -128) { return 3; } return 42; }", 42);
}
// The bytes of a text are numbers from -128 to 127 in a `char`.
TEST(IntegerRangeTest, TextInAnArrayOfCharacters) {
    pointer_both("func main() -> int { var s: char[4] = \"\xC3\xA9\"; if (s[0] != -61 || s[1] != -87 || s[2] != 0) { return 1; } return 42; }", 42);
    pointer_both("func main() -> int { var s: int[3] = \"\xC3\xA9\"; if (s[0] != 195 || s[1] != 169 || s[2] != 0) { return 1; } return 42; }", 42);
}

// #283: an array literal without a declared type is an `int[]` if all its elements fit.
TEST(ManagedValueTest, LiteralsWithoutATypeAreAsWideAsTheirElements) {
    const string functions = "class Box { var i: int; var l: long; constructor() { this.i = 1; this.l = 2; } }\n"
                             "func count() -> int { return 5; } func total() -> long { return 5; } func half() -> double { return 0.5; }\n";
    auto type_of = [&](const string &literal) {
        string found;
        for (const string type : {"char", "int", "long", "double"})
            for (const string brackets : {"[]", "[][]"}) {
                const string program = functions + "func take(xs: " + type + brackets + ") -> int { return 0; }\n"
                    "func main() -> int { var i: int = 3; var l: long = 4; var c: char = 65; var n = 3; var b = Box(); var xs: int[] = [1]; var ls: long[] = [1];\n"
                    "let a = " + literal + "; return take(a); }";
                if (pointer_error(program).empty()) found += type + brackets;
            }
        return found;
    };
    for (const string literal : {"[1, 2]", "[-1, 0]", "[2147483647, -2147483648]", "[i, 1]", "[c]", "['a', 'b']", "[c, i]", "[count()]", "[b.i]", "[xs[0]]",
                                 "[60 * 60, 7 / 2, 7 % 2]", "[3000000000 - 2999999999]", "[i == 1, i < l, !i, i && l]"})
        EXPECT_EQ(type_of(literal), "int[]") << literal;
    for (const string literal : {"[2147483648]", "[1, -2147483649]", "[65536 * 65536]", "[l]", "[1, l]", "[l, 1]", "[n]", "[i + 1]", "[-i]", "[total()]", "[b.l, 1]",
                                 "[xs.length]", "[xs.size()]", "[]"})
        EXPECT_EQ(type_of(literal), "long[]") << literal;
    for (const string literal : {"[1, 2.5]", "[2.5, l]", "[half(), 1]", "[i * 1.5]"}) EXPECT_EQ(type_of(literal), "double[]") << literal;
    for (const string literal : {"[[1, 2], [3]]", "[[], [1]]", "[[1], []]", "[xs, [1]]", "[[1], xs]"}) EXPECT_EQ(type_of(literal), "int[][]") << literal;
    for (const string literal : {"[[1], [l]]", "[[l], [1]]", "[[1], [3000000000]]", "[[]]", "[ls, [1]]", "[[1], ls]"}) EXPECT_EQ(type_of(literal), "long[][]") << literal;
    EXPECT_EQ(type_of("[[1], [2.5]]"), "double[][]");
}
TEST(ManagedValueTest, LiteralsWithoutATypeKeepTheirNumbers) {
    EXPECT_EQ(pointer_native("func sum(a: int[]) -> int { var s: int = 0; var i: int = 0; while (i < a.length) { s = s + a[i]; i = i + 1; } return s; }\n"
                             "func wide(a: long[]) -> long { return a[0] - 3000000000; }\n"
                             "func main() -> int { let n = [1, -2]; let m = [3000000005, 1]; let k = [[1, 2], [3]]; var x: long = 3000000006; let q = [[1], [x]];\n"
                             "if (n[1] != -2 || m[0] != 3000000005 || q[1][0] != x || q[0][0] != 1) { return 1; }\n"
                             "return (sum(n) + 6) * 10 + wide(m) + wide(q[1]) - sum(k[1]) - sum(k[0]) - sum([2]) ; }"), 53);
    // Where a type is expected, the literal has it.
    EXPECT_EQ(pointer_native("struct S { var x: Array<long>?; } class B { var x: long[]; constructor() { this.x = [3000000000]; } }\n"
                             "func f(a: long[]) -> long { return a[0] + 3000000000; } func g() -> long[] { return [1, 2]; }\n"
                             "func main() -> int { var a: long[] = [1, 2]; a.push(3000000000); let s = S(x=[1]); var b = B(); b.x = [1]; var r: long[][] = [[1]]; r.push([2]); r[0] = [5];\n"
                             "a[0] = 3000000000; if (a[2] != 3000000000 || a[0] != a[2] || f([1, 2]) != 3000000001 || f(g()) != 3000000001 || f(r[0]) != 3000000005 || f(b.x) != 3000000001) { return 1; }\n"
                             "return 42; }"), 42);
    // Later numbers are cut as in an `int[]` with a declared type.
    for (const string declaration : {"var a = [1, 2];", "var a: int[] = [1, 2];"})
        EXPECT_EQ(pointer_native("func main() -> int { " + declaration + " var x: long = 4294967337; a.push(x); a[0] = x; if (a[0] != 41 || a[2] != 41) { return 1; } return 42; }"), 42) << declaration;
}
TEST(ManagedValueTest, ErrorsSayHowToDeclareALiteral) {
    auto error = [](const string &parameter, const string &code) {
        return pointer_error("func f(a: " + parameter + ") -> int { return 0; }\nfunc main() -> int { " + code + " }");
    };
    EXPECT_NE(error("long[]", "let n = [1, 2]; return f(n);").find("declare the type of the variable, as in 'let n: long[] = ...'"), string::npos);
    EXPECT_NE(error("int[]", "var n = []; return f(n);").find("as in 'var n: int[] = ...'"), string::npos);
    EXPECT_NE(error("long[][]", "let n = [[1], [2]]; return f(n);").find("as in 'let n: long[][] = ...'"), string::npos);
    EXPECT_NE(error("long[]", "let n: int[] = [1]; return f(n);").find("declare both with the same type of elements"), string::npos);
    EXPECT_NE(error("long[]", "let n: int[] = [1]; let m = n; return f(m);").find("declare both with the same type of elements"), string::npos);
}
TEST(ManagedValueTest, AddressesStillWork) {
    pointer_both("func main() -> int { var xs: int[2] = {4, 5}; *xs = *xs + 2; return *xs * 10 + xs[1]; }", 65);
    for (const string body : {"var xs: int[] = [1, 2]; var p: pointer<int[]> = &xs; (*p)[1] = 6; var ys: int[] = *p; if (ys[1] != 6) { return 1; } *p = [42]; return xs[0];",
                              "var s: string = \"abc\"; var p: pointer<string> = &s; *p = *p + \"d\"; if (s[3] != 100) { return 1; } return 42;",
                              "var n: long = 42; var p: long = &n; return *p;"})
        EXPECT_EQ(pointer_native("func main() -> int { " + body + " }"), 42) << body;
}

// ===== #245: indices of fixed arrays and divisors are checked at run time =====

// Runs the body of `main` on the VM and natively, with and without optimization.
static void each_backend(const string &body, int code, const string &output) {
    const string source = "func main() -> int { var xs: int[3] = {5, 6, 7}; var i: int = 0; var n: int = 0; " + body + " return 42; }";
    for (const string backend : {"VM", "-O0", "-O2"}) {
        SCOPED_TRACE(backend + ": " + body);
        testing::internal::CaptureStdout(); // also of the processes that it starts
        int result = -1;
        try { result = backend == "VM" ? pointer_vm(source) : pointer_native(source, backend); } catch (const std::exception &e) { ADD_FAILURE() << e.what(); }
        EXPECT_EQ(testing::internal::GetCapturedStdout(), output);
        EXPECT_EQ(result, code);
    }
}
static void stops_at_index(const string &body, const string &index) { each_backend(body, 1, "IndexOutOfBoundsException: index " + index + "\n"); }
static void stops_at_zero(const string &body) { each_backend(body, 1, "ArithmeticException: division by zero\n"); }

TEST(RuntimeCheckTest, IndicesOfFixedArrays) {
    stops_at_index("i = 3; n = xs[i];", "3");
    stops_at_index("i = -1; n = xs[i];", "-1");
    stops_at_index("for (i = 0; i < 9; i = i + 1) { xs[i] = 1; }", "3");
    stops_at_index("i = -2; xs[i] = 1;", "-2");
    stops_at_index("xs[3] = 1;", "3");
    stops_at_index("n = xs[0 - 1];", "-1");
    stops_at_index("i = 3; var p = &xs[i];", "3");
    stops_at_index("n = xs[xs[0]];", "5");
    stops_at_index("var ys: char[2]; ys[xs[1]] = 1;", "6");
    stops_at_index("var ys: double[2]; if (ys[i + 2] == 0.0) { return 2; }", "2");
    each_backend("for (i = 0; i < 3; i = i + 1) { xs[i] = xs[2 - i]; } if (xs[0] + xs[2] != 14) { return 1; }", 42, "");
    each_backend("i = 3; if (i < 3 && xs[i]) { return 1; }", 42, "");
    each_backend("var p = &xs[1]; if (p[i] != 6) { return 1; }", 42, ""); // the length is not known here
}
TEST(RuntimeCheckTest, TheLengthIsThatOfTheVariableInScope) {
    for (const string flags : {"-O0", "-O2"})
        EXPECT_EQ(pointer_native("func get(xs: int[], i: int) -> int { return xs[i]; } func main() -> int { var i: int = 4; var xs: int[5] = {1, 2, 3, 4, 42}; "
                                 "if (1) { var xs: int[6]; xs[i + 1] = 3; } if (1) { var xs: int[] = [1, 2, 3, 4, 5, 6, 7]; if (xs[6] != 7) { return 2; } } "
                                 "if (get([0, 0, 0, 0, 0, 0, 3], 6) != 3) { return 3; } if (xs[i] != 42) { return 4; } return xs[i + 1]; }", flags), 1);
    pointer_both("struct P { var v: int; constructor(xs: pointer<int>) { this.v = 0; if (xs != null) { this.v = xs[2]; } } } "
                 "func main() -> int { var ys: int[3] = {1, 2, 42}; var xs: int[1]; var p = P(&ys[0]); return p.v + xs[0]; }", 42);
}
TEST(RuntimeCheckTest, Divisors) {
    stops_at_zero("i = 5 / n;");
    stops_at_zero("i = 5 % n;");
    stops_at_zero("i = 5 / 0;");
    stops_at_zero("i = 5 % (xs[0] - 5);");
    stops_at_zero("if (5 / n) { return 2; }");
    each_backend("if (n != 0 && 5 / n) { return 1; }", 42, "");
    each_backend("n = -4; if (9 / n != -2 || 9 % n != 1 || -9 / 4 != -2 || -9 % 4 != -1) { return 1; }", 42, "");
    each_backend("n = -1; if (7 / n != -7 || 7 % n != 0 || 7 / -1 != -7 || 7 % -1 != 0) { return 1; }", 42, "");
    // The smallest `int` and `long` by -1.
    each_backend("var x: int = 1; for (i = 0; i < 31; i = i + 1) { x = x * 2; } n = -1; i = x / n; if (i != x || x % n != 0) { return 1; }", 42, "");
    EXPECT_EQ(pointer_native("func main() -> int { var x: long = 1; var i: int = 0; for (i = 0; i < 63; i = i + 1) { x = x * 2; } var n: int = -1; "
                             "if (x / n != x || x % n != 0) { return 1; } return 42; }", "-O2"), 42);
    // A real number is not checked.
    each_backend("var d: double = 1.0; if (d / n < 100.0) { return 1; }", 42, "");
}
TEST(RuntimeCheckTest, WhatIsKnownBeforeIsAnError) {
    for (const string array : {"var ys: int[2] = {1, 2};", "var ys: int[] = [1, 2];"})
        for (const string use : {"n = ys[1.0];", "ys[d] = 1;", "n = ys[\"a\"];", "n = ys[xs];"})
            expect_error_at_line_3("array.index", array + " " + use);
    for (const string use : {"ys = zs;", "ys = 5;", "ys = &n;"})
        expect_error_at_line_3("array.assign", "var ys: int[2] = {1, 2}; var zs: int[2]; " + use);
}

// #253: elements without an initial value are 0, and there cannot be too many values.
TEST(FixedArrayTest, MissingInitialValuesAreZero) {
    // `dirty` leaves other values on the stack.
    pointer_each_type("func dirty() -> int { var xs: @T[9] = {@9, @9, @9, @9, @9, @9, @9, @9, @9}; return xs[3]; } "
        "func main() -> int { dirty(); var xs: @T[5] = {@1, @2}; if (xs[0] != @1 || xs[1] != @2) { return 1; } "
        "if (xs[2] != @0 || xs[3] != @0 || xs[4] != @0) { return 2; } var ys: @T[2] = {}; if (ys[0] != @0 || ys[1] != @0) { return 3; } "
        "var zs: @T[2]; if (zs[0] != @0 || zs[1] != @0) { return 4; } return 42; }");
    // Each time the declaration runs.
    pointer_both("func main() -> int { var sum: int = 0; var i: int = 0; while (i < 3) { var xs: int[3] = {i}; var ys: int[1]; "
        "xs[2] = xs[2] + 1; ys[0] = ys[0] + 1; sum = sum * 10 + xs[2] + ys[0]; i = i + 1; } return sum; }", 222);
    pointer_both("func main() -> int { var xs: char[6] = \"abc\"; if (xs[2] != 99) { return 1; } return xs[3] + xs[4] + xs[5]; }", 0);
}
TEST(FixedArrayTest, TooManyInitialValuesAreAnError) {
    for (const string &declaration : vector<string>{"var xs: int[2] = {1, 2, 3};", "let xs: int[2] = {1, 2, 3};", "var xs: char[2] = \"ab\";",
                                                    "if (1) { var xs: double[2] = {1.0, 2.0, 3.0}; }"}) {
        string message = pointer_error("func main() -> int {\n" + declaration + " return 0; }");
        EXPECT_NE(message.find("error[array.initializer]: array 'xs' has 2 elements, but 3 initial values"), string::npos) << declaration << "\n" << message;
        EXPECT_EQ(message.find("2:"), 0) << message;
    }
    pointer_both("func main() -> int { var xs: char[3] = \"ab\"; return xs[1]; }", 98);
    EXPECT_NE(pointer_error("func main() -> int { var xs: int[0]; return 0; }").find("error[array.length]"), string::npos);
    // More than the stack of the VM holds.
    EXPECT_THROW(pointer_vm("func main() -> int { var xs: char[300000]; return xs[0]; }"), CantAccessToBadFieldException);
}

// #238: the VM also computes with the type of the elements.
TEST(FixedArrayTest, ArithmeticOnRealElements) {
    for (const string type : {"float", "double"}) {
        SCOPED_TRACE(type);
        pointer_both("func main() -> int { var n: int = 1; var xs: " + type + "[2]; xs[0] = 8.0; xs[1] = 2.5; "
            "if (xs[0] + xs[n] != 10.5) { return 1; } if (xs[0] - xs[n] != 5.5) { return 2; } if (xs[0] * xs[n] != 20.0) { return 3; } "
            "if (xs[n] / xs[0] != 0.3125) { return 4; } if (-xs[0] != -8.0) { return 5; } if (-xs[0] + -xs[1] != -10.5) { return 6; } "
            "xs[0] = xs[0] + xs[1] * xs[1]; if (xs[0] != 14.25) { return 7; } return 42; }", 42);
    }
}
TEST(FixedArrayTest, ComparesNegativeRealElements) {
    for (const string type : {"float", "double"}) {
        SCOPED_TRACE(type);
        pointer_both("func main() -> int { var xs: " + type + "[3]; xs[0] = -8.0; xs[1] = -2.0; xs[2] = 0.0; "
            "if (xs[0] >= xs[1]) { return 1; } if (xs[0] > xs[1]) { return 2; } if (xs[1] <= xs[0]) { return 3; } "
            "if (xs[1] < xs[0]) { return 4; } if (xs[1] >= xs[2]) { return 5; } "
            // -0.0 and 0.0 are equal.
            "if (xs[2] * xs[0] != xs[2]) { return 6; } if (xs[2] * xs[0] == xs[2] && xs[0] == xs[1] * 4.0) { return 42; } return 7; }", 42);
    }
}
TEST(FixedArrayTest, TheAddressOfAnArrayIsNotReal) {
    pointer_each_type("func second(p: pointer<@T>) -> @T { if (p == null) { return @1; } return p[1]; } "
        "func main() -> int { var xs: @T[2] = {@3, @5}; var p: pointer<@T>; p = &xs[0]; if (*xs != @3) { return 1; } "
        "if (second(&xs[0]) != @5) { return 2; } if (p[1] != @5) { return 3; } *xs = @7; if (xs[0] != @7) { return 4; } return 42; }");
}

// ===== #239: integers and real numbers are converted into each other =====

// Runs `source` with @T replaced by each real type.
static void pointer_each_real(const string &source) {
    for (const string type : {"float", "double"}) {
        SCOPED_TRACE(type);
        string text = source;
        for (size_t at; (at = text.find("@T")) != string::npos;) text.replace(at, 2, type);
        pointer_both(text, 42);
    }
}

TEST(ConversionTest, IntegersBecomeReal) {
    for (const string body : {
        "var x: @T = 1; if (x != 1.0) { return 1; }",
        "var x: @T; x = 1; if (x != 1.0) { return 1; }",
        "var x: @T = 8.0; if (x + 1 != 9.0) { return 1; }",
        "var x: @T = 8.0; if (x != 8) { return 1; }",
        "var xs: @T[2] = {1, 2}; if (xs[0] != 1.0) { return 1; } if (xs[1] != 2.0) { return 2; }",
        "var xs: @T[2]; xs[0] = 1; if (xs[0] != 1.0) { return 1; }",
        "var n: int = -3; var x: @T = n; if (x != -3.0) { return 1; } x = n * 2; if (x != -6.0) { return 2; }",
        "var x: @T = 1.5; var p: pointer<@T> = &x; *p = 3; if (x != 3.0) { return 1; } if (*p + 1 != 4.0) { return 2; }"}) {
        SCOPED_TRACE(body);
        pointer_each_real("func main() -> int { " + body + " return 42; }");
    }
}
TEST(ConversionTest, RealNumbersLoseTheirFractionInIntegers) {
    for (const string type : {"char", "int", "long"}) {
        SCOPED_TRACE(type);
        pointer_each_real("func main() -> int { var x: @T = 2.75; var n: " + type + " = x; if (n != 2) { return 1; } n = 7.5; if (n != 7) { return 2; } "
            "var xs: " + type + "[2] = {x, 5.9}; if (xs[0] != 2) { return 3; } if (xs[1] != 5) { return 4; } xs[0] = x + 1; "
            "if (xs[0] != 3) { return 5; } return 42; }");
    }
    pointer_both("func main() -> int { var n: int = -2.75; if (n != -2) { return 1; } return 42; }", 42);
}
TEST(ConversionTest, MixedOperators) {
    pointer_each_real("func main() -> int { var x: @T = 7.5; var n: int = 3; if (x + n != 10.5) { return 1; } if (n + x != 10.5) { return 2; } "
        "if (x - n != 4.5) { return 3; } if (n - x != -4.5) { return 4; } if (x * n != 22.5) { return 5; } if (n * x != 22.5) { return 6; } "
        "if (x / n != 2.5) { return 7; } if (n / (x + 4 + 0.5) != 0.25) { return 8; } if (n / 2 + x != 8.5) { return 9; } "
        "if (x < n) { return 10; } if (x <= n) { return 11; } if (n > x) { return 12; } if (n >= x) { return 13; } if (x == 7) { return 14; } "
        "if (-x > -n) { return 15; } if (-n <= -x) { return 16; } if (n != 3.0) { return 17; } "
        "if (n < x && x > n && n <= 3.0 && 3.0 >= n && n == 3.0) { return 42; } return 18; }");
}
TEST(ConversionTest, AnInferredVariableKeepsTheTypeOfItsValue) {
    pointer_each_real("func main() -> int { var x: @T = 1.5; var y = x; var z = y + 1; var i = 2; y = 4; if (z != 2.5) { return 1; } "
        "if (y != 4.0) { return 2; } i = z; if (i != 2) { return 3; } return 42; }");
}
TEST(ConversionTest, Fields) {
    pointer_each_real("struct In { var v: @T; var n: int; } struct Out { var a: int; var i: In; } "
        "struct P { var v: @T; constructor(x: @T, n: int) { this.v = x + n; } } "
        "func main() -> int { var o = Out(); o.a = 3.5; o.i.v = 2; o.i.n = o.i.v + 0.5; if (o.a != 3) { return 1; } if (o.i.v != 2.0) { return 2; } "
        "if (o.i.v + 1 != 3.0) { return 3; } if (o.i.n != 2) { return 4; } var p = P(2, 3.5); if (p.v != 5.0) { return 5; } return 42; }");
}
TEST(ConversionTest, ArgumentsAndReturnValues) {
    pointer_each_real("func real(x: @T) -> @T { return x; } func whole(a: int, x: @T, b: int) -> int { if (x != 2.0) { return 0; } return a * 10 + b; } "
        "func one() -> @T { return 1; } func cut() { return 1.5; } func down(x: @T) -> @T { if (x < 1) { return x; } return down(x - 1); } "
        "func main() -> int { if (real(1) != 1.0) { return 1; } if (whole(3.7, 2, 4.9) != 34) { return 2; } if (one() != 1.0) { return 3; } "
        "var x: @T = real(2.5); if (x != 2.5) { return 4; } var y = real(x) + 1; if (y != 3.5) { return 5; } x = cut(); if (x != 1.0) { return 6; } "
        "if (down(3) != 0.0) { return 7; } if (down(2.5) != 0.5) { return 8; } var xs: @T[1] = {42.5}; return xs[0]; }");
}
TEST(ConversionTest, AConstructorSeesTheTypesOfFunctions) {
    pointer_each_real("func half() -> @T { return 0.5; } struct P { var v: @T; constructor() { this.v = half() + 1; } } "
        "func main() -> int { var p = P(); if (p.v != 1.5) { return 1; } return 42; }");
}

// ===== #249: an integer literal keeps all of its digits =====

TEST(ConversionTest, IntegerLiterals) {
    for (const string body : {
        "var x: int = 99999; if (x == 99998 + 1) { return 42; } return 1;",
        "var x: int = 100000; if (x == 99999 + 1) { return 42; } return 1;",
        "var x: int = 2147483647; if (x / 65536 != 32767) { return 1; } if (x % 65536 != 65535) { return 2; } return 42;",
        "var x: int = -2147483647; if (x / 65536 != -32767) { return 1; } if (x % 65536 != -65535) { return 2; } return 42;"}) {
        SCOPED_TRACE(body);
        pointer_both("func main() -> int { " + body + " }", 42);
    }
}

// ===== #250: the remainder of real numbers =====

TEST(ConversionTest, RemainderOfRealNumbers) {
    pointer_each_real("func main() -> int { var x: @T = 7.0; var y: @T = 4.0; var n: int = 4; var z: @T = x % y; if (z != 3.0) { return 1; } "
        "if (x % n != 3.0) { return 2; } if (n % (x - 4.5) != 1.5) { return 3; } x = -7.5; if (x % 2 != -1.5) { return 4; } "
        "if (7.5 % -2.0 != 1.5) { return 5; } n = x % y; if (n != -3) { return 6; } if (1 + x % 2 * 2 != -2.0) { return 7; } "
        "if (7 % 4 != 3) { return 8; } var r = x % y; if (r != -3.5) { return 9; } return 42; }");
}

// ===== #251: a real number is a condition =====

TEST(ConversionTest, RealConditions) {
    for (const string zero : {"0.0", "-zero", "0.0 * -1.0", "half - 0.5"}) {
        SCOPED_TRACE(zero);
        pointer_each_real("func main() -> int { var zero: @T = 0.0; var half: @T = 0.5; var n: int = 0; var x: @T = " + zero + "; "
            "if (x) { return 1; } if (x) { return 2; } else { n = n + 1; } while (x) { return 3; } for (n = 1; x; n = n + 1) { return 4; } "
            "if (!x) { n = n + 1; } if (x || zero) { return 5; } if (half && x) { return 6; } "
            "if (half) { n = n + 1; } if (-half) { n = n + 1; } if (0.25) { n = n + 1; } if (n != 5) { return 7; } return 42; }");
    }
    pointer_each_real("func less(x: @T) -> @T { return x - 1; } struct P { var v: @T; } func main() -> int { var x: @T = 2.0; var n: int = 0; "
        "while (x) { x = x - 1.0; n = n + 1; } for (x = 3.0; x; x = x - 1.5) { n = n + 1; } if (n != 4) { return 1; } "
        "if (less(1.0)) { return 2; } if (less(1.5)) { n = 0; } if (n) { return 3; } var p = P(); if (p.v) { return 4; } p.v = 0.5; if (!p.v) { return 5; } "
        "var xs: @T[2] = {0.0, 0.5}; if (xs[0]) { return 6; } if (xs[1]) { return 42; } return 7; }");
}

// ===== #252: the value of an assignment is the value that the left side has then =====

TEST(ConversionTest, ChainedAssignments) {
    pointer_both("func main() -> int { var x: double; var y: double; y = x = 1; if (y == 1.0) { return 42; } return 1; }", 42);
    pointer_both("func main() -> int { var x: double; var y: double; y = x = 1.0; if (y == 1.0) { return 42; } return 1; }", 42);
    pointer_each_real("func id(x: @T) -> @T { return x; } struct P { var n: int; var v: @T; } func main() -> int { var i: int; var j: long; var x: @T; var y: @T; "
        "i = x = 2; if (i != 2 || x != 2.0) { return 1; } x = i = 2.5; if (i != 2 || x != 2.0) { return 2; } "
        "y = i = x = 7.75; if (x != 7.75 || i != 7 || y != 7.0) { return 3; } j = y = i = 3.5; if (j != 3 || y != 3.0) { return 4; } "
        "if ((x = 3) / 2 != 1.5) { return 5; } if ((i = 3.5) / 2 != 1) { return 6; } if (id(i = 4.5) != 4.0) { return 7; } "
        "var p = P(); p.v = p.n = 1.5; if (p.v != 1.0) { return 8; } p.n = p.v = 2; if (p.n != 2 || p.v != 2.0) { return 9; } "
        "var xs: @T[2]; var ns: int[2]; xs[0] = ns[1] = 5.5; if (xs[0] != 5.0) { return 10; } ns[0] = xs[1] = 6; if (ns[0] != 6 || xs[1] != 6.0) { return 11; } "
        "var q: pointer<@T> = &x; y = *q = 8; if (y != 8.0) { return 12; } if (x = 0) { return 13; } var z = x = 3; if (z / 2 != 1.5) { return 14; } return 42; }");
    EXPECT_EQ(pointer_native("class C { var v: double; var n: int; } func main() -> int { var c = C(); var xs: Array<double> = [0.5]; var x: double; "
        "x = c.n = 2.5; if (x != 2.0) { return 1; } x = c.v = 3; if (x != 3.0) { return 2; } x = xs[0] = 4; if (x != 4.0) { return 3; } "
        "if (xs[0] != 4.0) { return 4; } xs.push(5); if (xs[1] != 5.0) { return 5; } return 42; }"), 42);
}

// ===== Every pair of numeric types gives the same result on both backends =====

namespace {
// A number as an expression computes it: a 64-bit integer or a double.
struct Number { bool real; long long i; double d; };
Number whole(long long i) { return {false, i, 0}; }
Number fraction(double d) { return {true, 0, d}; }
double as_real(const Number &n) { return n.real ? n.d : (double)n.i; }
bool is_true(const Number &n) { return n.real ? n.d != 0 : n.i != 0; }

struct NumericType { string name; vector<Number> left, right; };
const vector<NumericType> kNumericTypes = {
    {"char", {whole(100), whole(-128), whole(0)}, {whole(7), whole(-3), whole(2)}},
    {"int", {whole(100000), whole(-2147483648LL), whole(0)}, {whole(3), whole(-65536), whole(2147483647)}},
    {"long", {whole(3000000000), whole(-9000000000001), whole(0)}, {whole(7), whole(-3000000000), whole(2)}},
    {"float", {fraction(0.1f), fraction(-2.5), fraction(0)}, {fraction(0.75), fraction(-3.3f), fraction(16777216)}},
    {"double", {fraction(0.1), fraction(-3000000000.5), fraction(0)}, {fraction(0.3), fraction(-7.75), fraction(1e10)}},
};

// The value of a variable of this type after the number is stored in it.
Number stored(const Number &n, const string &type) {
    if (type == "double") return fraction(as_real(n));
    if (type == "float") return fraction(n.real ? (float)n.d : (float)n.i);
    long long i = n.real ? (long long)n.d : n.i;
    return whole(type == "char" ? (signed char)i : type == "int" ? (int)i : i);
}
string literal(const Number &n) {
    if (!n.real) return std::to_string(n.i);
    char text[400];
    snprintf(text, sizeof(text), "%.60f", n.d); // exact, without an exponent
    return text;
}
Number calculate(char op, const Number &a, const Number &b) {
    if (a.real || b.real) {
        double x = as_real(a), y = as_real(b);
        return fraction(op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : op == '/' ? x / y : std::fmod(x, y));
    }
    unsigned long long x = a.i, y = b.i;
    return whole(op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : op == '/' ? a.i / b.i : a.i % b.i);
}
bool compare(const string &op, const Number &a, const Number &b) {
    auto test = [&](auto x, auto y) {
        return op == "==" ? x == y : op == "!=" ? x != y : op == "<" ? x < y : op == "<=" ? x <= y : op == ">" ? x > y : x >= y;
    };
    return a.real || b.real ? test(as_real(a), as_real(b)) : test(a.i, b.i);
}

// A program that returns the number of the first check that fails, or 0.
struct Checks {
    vector<string> names{"none"};
    string code;
    // Also halves the value, because that depends on whether it is an integer.
    void equal(const string &expression, const Number &expected, const string &before = "") {
        code += before;
        for (auto &check : {std::make_pair("(" + expression + ")", expected),
                            std::make_pair("(" + expression + ") / 2", calculate('/', expected, whole(2)))}) {
            code += "if (" + check.first + " != " + literal(check.second) + ") { return " + std::to_string(names.size()) + "; }\n";
            names.push_back(before + check.first + " is not " + literal(check.second));
        }
    }
};

// Checks a for the types T and U, with `a` of type T and `b` of type U. `fill`
// adds the checks for one pair of values.
template <typename Fill>
void each_pair(const string &definitions, bool vm, Fill fill) {
    for (auto &t : kNumericTypes) for (auto &u : kNumericTypes) {
        SCOPED_TRACE(t.name + " and " + u.name);
        Checks checks;
        string source = definitions, calls;
        for (size_t i = 0; i < t.left.size(); i++) {
            string name = "check" + std::to_string(i);
            checks.code += "func " + name + "() -> int { var a: @T = " + literal(t.left[i]) + "; var b: @U = " + literal(u.right[i]) + ";\n";
            fill(checks, t.left[i], u.right[i], stored(t.left[i], u.name), t.name, u.name);
            checks.code += "return 0; }\n";
            calls += "r = " + name + "(); if (r) { return r; } ";
        }
        ASSERT_LT(checks.names.size(), 256u); // the exit code has 8 bits
        source += checks.code + "func main() -> int { var r: int; " + calls + "return 0; }";
        for (auto &type : {std::make_pair(string("@T"), t.name), std::make_pair(string("@U"), u.name)})
            for (size_t at; (at = source.find(type.first)) != string::npos;) source.replace(at, 2, type.second);
        if (vm) EXPECT_EQ(checks.names.at(pointer_vm(source)), "none") << "on the VM";
        EXPECT_EQ(checks.names.at(pointer_native(source)), "none") << "native";
    }
}
} // namespace

TEST(NumericTypesTest, Operators) {
    each_pair("", true, [](Checks &c, const Number &a, const Number &b, const Number &, const string &, const string &) {
        for (char op : string("+-*/%")) c.equal(string("a ") + op + " b", calculate(op, a, b));
        for (const string op : {"==", "!=", "<", "<=", ">", ">="}) c.equal("a " + op + " b", whole(compare(op, a, b)));
        c.equal("a && b", whole(is_true(a) && is_true(b)));
        c.equal("a || b", whole(is_true(a) || is_true(b)));
        c.equal("!a", whole(!is_true(a)));
        c.equal("-a", calculate('-', whole(0), a));
        c.equal("n", whole(is_true(a) ? 111 : 1000),
                "var n: int = 0; if (a) { n = 1; } else { n = 1000; } var w: @T = a; while (w) { w = 0; n = n + 10; } "
                "for (w = a; w; w = 0) { n = n + 100; }\n");
    });
}
TEST(NumericTypesTest, Conversions) {
    each_pair("struct S { var t: @T; var u: @U; } impl S { func in(x: @U) -> long { this.u = x; return 0; } func out() -> @U { return this.t; } }\n"
              "struct K { var u: @U; constructor(u: @U) { this.u = u; } }\n"
              "func argument(x: @U) -> @U { return x; } func result(x: @T) -> @U { return x; }\n", true,
              [](Checks &c, const Number &a, const Number &b, const Number &to, const string &t, const string &u) {
        c.equal("x", to, "var x: @U = a;\n");
        c.equal("x", to, "x = 0; x = a;\n");
        c.equal("x = a", to);
        c.equal("back", stored(to, t), "var back: @T; back = x = a;\n");
        c.equal("x", stored(calculate('*', a, b), u), u == "char" || u == "int" || u == "long" ? "x = a * b;\n" : "x = a; x = x * 0 + a * b;\n");
        c.equal("same", a, "var same = a;\n");
        c.equal("argument(a)", to);
        c.equal("result(a)", to);
        c.equal("s.u", to, "var s = S(); s.t = a; s.u = a;\n");
        c.equal("s.out()", to, "s.in(b);\n");
        c.equal("s.u", to, "s.in(a);\n");
        c.equal("k.u", to, "var k = K(a);\n");
        c.equal("xs[0]", to, "var xs: @U[2] = {a, b};\n");
        c.equal("xs[1]", to, "xs[1] = a;\n");
        c.equal("x", to, "x = 0; var p: pointer<@U> = &x; *p = a;\n");
    });
}
// Classes and dynamic arrays need the LLVM backend.
TEST(NumericTypesTest, NativeConversions) {
    each_pair("class C { var t: @T; var u: @U; constructor(u: @U) { this.u = u; } } impl C { func in(x: @U) -> long { this.u = x; return 0; } "
              "func out() -> @U { return this.t; } }\n"
              "func first(xs: Array<@U>) -> @U { return xs[0]; } func make(x: @T) -> Array<@U> { return [x]; }\n", false,
              [](Checks &c, const Number &a, const Number &b, const Number &to, const string &, const string &) {
        c.equal("o.u", to, "var o = C(a);\n");
        c.equal("o.out()", to, "o.t = a; o.in(b);\n");
        c.equal("o.u", to, "o.in(a);\n");
        c.equal("o.u", to, "o.u = b; o.u = a;\n");
        c.equal("xs[0]", to, "var xs: Array<@U> = [a, b];\n");
        c.equal("xs[1]", to, "xs[1] = a;\n");
        c.equal("xs[2]", to, "xs.push(a);\n");
        c.equal("xs[0] = a", to);
        c.equal("first([a])", to);
        c.equal("ys[0]", to, "var ys = make(a);\n");
        c.equal("zs[1]", a.real || b.real ? fraction(as_real(a)) : a, "var zs = [b, a];\n");
    });
}
TEST(NumericTypesTest, LiteralsAndSpecialValues) {
    pointer_both("func main() -> int { var x: long = 9223372036854775807; if (x / 4294967296 != 2147483647) { return 1; } x = x + 1; if (x > 0) { return 2; } "
        "var n: int = -2147483648; if (n != -2147483647 - 1) { return 3; } n = n - 1; if (n != 2147483647) { return 4; } return 42; }", 42);
    pointer_both("func main() -> int { var zero: double = 0.0; var nan: double = zero / zero; if (nan == nan) { return 1; } if (nan < 0 || nan >= 0) { return 2; } "
        "if (nan != nan && 1.0 / zero > 1000000000000.0) { return 42; } return 3; }", 42);
    for (const string type : {"", "-> char ", "-> int ", "-> long ", "-> float ", "-> double "}) // the exit code
        pointer_both("func main() " + type + "{ var x: double = 42.75; return x; }", 42);
    EXPECT_THROW(pointer_parse("func main() -> int { return 9223372036854775808; }"), LexerError);
    EXPECT_THROW(pointer_parse("func main() -> int { var xs: int[4294967298]; return 0; }"), CompileError);
}
TEST(NumericTypesTest, AnArrayWithoutATypeIsRealWhenAnElementIs) {
    EXPECT_EQ(pointer_native("func half() -> double { return 0.5; } func main() -> int { var x: float = 1.5; var a = [x, 2]; if (a[0] + a[1] != 3.5) { return 1; } "
        "var b = [1, 2.5]; if (b[0] / 2 != 0.5 || b[1] != 2.5) { return 2; } var c = [[half(), 2]]; if (c[0][0] + c[0][1] != 2.5) { return 3; } "
        "var d = [7, 2]; if (d[0] / d[1] != 3) { return 4; } var e: Array<double> = [1, 2]; e.remove(1); if (e.size() != 1 || e[0] != 2.0) { return 5; } "
        "return 42; }"), 42);
    EXPECT_THROW(pointer_parse("class Node { var x: int; } func main() -> int { var a = [1]; var b: Array<Node> = a; return 0; }"), CompileError);
}

// #258: `+` and `-` count the elements an address points to, as in C.
TEST(PointerArithmeticTest, CountsElementsOfEveryType) {
    pointer_each_type("func second(p: pointer<@T>) -> @T { if (p == null) { return @1; } return *(p + 1); } "
        "func main() -> int { var xs: @T[4] = {@4, @5, @6, @7}; var n: int = 2; if (*(xs + 1) != @5) { return 1; } "
        "if (*(n + xs) != @6) { return 2; } var p: pointer<@T> = &xs[0]; var q: pointer<@T> = p + 1; if (*q != @5) { return 3; } "
        "q = q + n; if (*q != @7) { return 4; } if (*(q - 1) != @6) { return 5; } if (q - p != 3) { return 6; } "
        "if (p - q != -3) { return 7; } *(p + 2) = @9; if (xs[2] != @9 || xs[1] != @5 || xs[3] != @7) { return 8; } "
        "if ((xs + 1)[1] != @9) { return 9; } if (second(xs + 2) != @7) { return 10; } var r = xs + 1; if (*r != @5) { return 11; } "
        "if (q - xs != 3 || xs - q != -3) { return 12; } if (!(p < q) || p + 3 != q) { return 13; } return 42; }");
}
TEST(PointerArithmeticTest, AFixedArrayIsTheAddressOfItsFirstElement) {
    pointer_each_type("func second(p: pointer<@T>) -> @T { if (p == null) { return @1; } return p[1]; } "
        "func main() -> int { var xs: @T[3] = {@4, @5, @6}; var p = xs; if (*(p + 1) != @5) { return 1; } "
        "var q: pointer<@T> = xs; q = xs + 1; if (q[1] != @6) { return 2; } if (second(xs) != @5) { return 3; } "
        "var sum: @T = @0; var i: int = 0; while (i < 3) { sum = sum + *p; p = p + 1; i = i + 1; } "
        "if (sum != @5 * @3) { return 4; } return 42; }");
}
TEST(PointerArithmeticTest, PointersToPointers) {
    pointer_both("func main() -> int { var xs: int[3] = {4, 5, 6}; var p = xs + 1; var pp = &p; if (*(*pp + 1) != 6) { return 1; } "
        "*pp = *pp - 1; if (*p != 4) { return 2; } return 42; }", 42);
}
TEST(PointerArithmeticTest, APlainPointerCountsBytes) {
    EXPECT_EQ(pointer_native("func main() -> int { var xs: int[3] = {4, 5, 6}; var p: pointer = xs; var q: pointer = p + 8; "
        "var r: pointer<int> = q; if (r == null) { return 1; } if (*r != 6) { return 2; } if (q - p != 8) { return 3; } return 42; }"), 42);
    // The VM has no bytes, so it must not give another result.
    for (const string use : {"p = p + 1;", "p = 1 + p;", "p = p - 1;", "return p - p;"}) {
        try {
            pointer_vm("func main() -> int {\nvar n: int = 1; var p: pointer = &n;\n" + use + " return 0; }");
            ADD_FAILURE() << use;
        } catch (const CompileError &e) {
            EXPECT_EQ(string(e.what()).compare(0, 2, "3:"), 0) << e.what();
            EXPECT_NE(string(e.what()).find("pointer<T>"), string::npos) << e.what();
        }
    }
}
TEST(PointerArithmeticTest, OtherOperationsAreErrors) {
    for (const string use : {"p + p", "xs + xs", "1 - p", "-p", "p * 2", "xs / 2", "p % 2", "p + 1.5", "xs + 1.5", "p - d", "1.0 + p", "ds - p", "plain - p"}) {
        string message = pointer_error("func main() -> int {\nvar xs: int[2] = {1, 2}; var ds: double[2] = {1.0, 2.0}; var d: double = 1.0; "
            "var p: pointer<int> = xs; var plain: pointer = xs;\nvar x = " + use + "; return 0; }");
        EXPECT_EQ(message.compare(0, 2, "3:"), 0) << use << "\n" << message;
        EXPECT_NE(message.find("error[pointer.arithmetic]"), string::npos) << use << "\n" << message;
    }
}

// #261: numbers are converted to the types that a C header declares, and back.
static void expect_c(const string &statements, int expected = 42) {
    EXPECT_EQ(pointer_native("import \"math.h\"; import \"stdlib.h\"; func main() -> int { " + statements + " }"), expected) << statements;
}
TEST(CNumberTest, Arguments) {
    expect_c("return sqrt(1764);");
    expect_c("return abs(-42.5);");
    expect_c("var n: int = 1764; var c: char = 2; if (pow(c, 3) != 8.0) { return 1; } return sqrt(n);");
    expect_c("if (sqrtf(16) != 4.0 || sqrtf(6.25) != 2.5) { return 1; } if (labs(-7.9) != 7) { return 2; } "
             "if (ldexp(3, 2.9) != 12.0) { return 3; } if (ldexp(1.5, 1) != 3.0) { return 4; } return 42;");
    // `long double` has a size of its own on most targets.
    expect_c("var x: double = sqrtl(2); if (x < 1.414 || x > 1.415) { return 1; } if (fabsl(-2.5) != 2.5) { return 2; } return 42;");
}
TEST(CNumberTest, RealResults) {
    expect_c("var x: double = sqrt(2.0); if (x < 1.414 || x > 1.415) { return 1; } var n: int = sqrt(6.25); if (n != 2) { return 2; } return 42;");
    expect_c("var x = sqrt(6.25); var p = &x; if (*p != 2.5) { return 1; } *p = 0.5; if (x != 0.5) { return 2; } "
             "var y = 1 + sqrtf(6.25) * 2; var q = &y; if (*q != 6.0) { return 3; } y = y / 4; if (y != 1.5) { return 4; } return 42;");
    expect_c("if (!sqrt(0.25)) { return 1; } if (sqrt(0.25)) { } else { return 2; } if (sqrt(0.0)) { return 3; } "
             "var i: int = 0; while (sqrt(0.25) && i < 3) { i = i + 1; } return 39 + i;");
    expect_c("var xs = [sqrt(6.25), 1]; if (xs[0] != 2.5 || xs[1] != 1.0) { return 1; } var ys: Array<double> = [sqrt(6.25)]; ys.push(sqrt(2.25)); "
             "if (ys[0] != 2.5 || ys[1] != 1.5) { return 2; } var zs: float[2] = {sqrt(6.25)}; zs[1] = sqrt(2.25); "
             "if (zs[0] != 2.5 || zs[1] != 1.5) { return 3; } return 42;");
    expect_c("var n: int = 0; var y = (n = sqrt(6.25)); var p = &y; if (*p != 2) { return 1; } return 42;");
    EXPECT_EQ(pointer_native("import \"math.h\"; class P { var x: double; constructor(x: double) { this.x = x; } } struct S { var y: float; } "
        "func root(x: double) -> double { return sqrt(x); } func main() -> int { var p = P(sqrt(6.25)); var s = S(y=sqrt(2.25)); "
        "if (p.x != 2.5 || s.y != 1.5) { return 1; } var r = root(sqrt(39.0625)); if (r != 2.5) { return 2; } return 42; }"), 42);
}
TEST(CNumberTest, WhatIsNotANumber) {
    const string start = "import \"math.h\"; import \"stdlib.h\";\nfunc main() -> int { var xs: int[3] = {1, 2, 42};\n";
    for (auto &use : vector<vector<string>>{
             {"return xs[sqrt(4.0)];", "error[array.index]"}, {"return *(&xs[0] + sqrt(1.0));", "error[pointer.arithmetic]"},
             {"free(1.5);", "argument 1 of the C function 'free' is an address"}, {"return sqrt();", "takes 1 argument, not 0"},
             {"return sqrt(1.0, 2.0);", "takes 1 argument, not 2"}}) {
        string message = pointer_error(start + use[0] + " return 0; }");
        EXPECT_EQ(message.compare(0, 2, "3:"), 0) << use[0] << "\n" << message;
        EXPECT_NE(message.find(use[1]), string::npos) << use[0] << "\n" << message;
    }
}
// An element of a fixed-size array is passed, not the whole array.
TEST(CNumberTest, AddressesInAnArgument) {
    expect_c("var xs: long[2]; xs[1] = calloc(1, 8); var p: pointer<long> = realloc(xs[1], 16); if (p == null) { return 1; } "
             "if (*p != 0) { return 2; } xs[1] = 0; free(xs[1]); free(p); return 42;");
}

// #259: strings need an owner, which the elements of a fixed-size array do not have. Pointers do not.
TEST(FixedArrayTest, StringsAreAnError) {
    for (const string &declaration : vector<string>{"var xs: string[2] = {\"a\", \"b\"};", "var xs: string[2];", "let xs: string[1] = {\"a\"};",
                                                    "var xs: string[2] = {};", "var xs: string[2] = \"a\";"}) {
        string message = pointer_error("func main() -> int {\n" + declaration + " return 0; }");
        EXPECT_NE(message.find("error[array.reference]: the fixed-size array 'xs' cannot hold strings; use 'Array<string>'"), string::npos)
            << declaration << "\n" << message;
        EXPECT_EQ(message.find("2:"), 0) << message;
    }
}
TEST(FixedArrayTest, Pointers) {
    pointer_both("func main() -> int { var a: long = 5; var b: long = 6; var ps: pointer[3] = {&a}; if (ps[1] != null || ps[2] != null) { return 1; } "
        "ps[1] = &b; ps[2] = ps[0]; var p = ps[2]; if (p == null) { return 2; } *p = 7; if (a != 7) { return 3; } "
        "var q = ps[1]; if (q == null) { return 4; } if (*q != 6) { return 5; } var pp = ps + 1; if (*pp != q) { return 6; } *pp = null; "
        "if (ps[1] != null) { return 7; } var qs: pointer[2]; if (qs[0] != null || qs[1] != null) { return 8; } return 42; }", 42);
    EXPECT_NE(pointer_error("func main() -> int { var ps: pointer[2]; return *ps[0]; }").find("possibly null"), string::npos);
    EXPECT_NE(pointer_error("func main() -> int { var ps: pointer[2] = {1}; return 0; }").find("fixed array element"), string::npos);
}
