/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <sys/wait.h>

#include "../include/ast.hpp"
#include "../include/cpu.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

// LLVM IR を文字列として生成するヘルパー
static std::string llvm_emit_ir(const std::string& source) {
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

// LLVM IR を生成して clang でコンパイル・実行し、戻り値（exit code）を取得するヘルパー
static int run_llvm(const std::string& source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    char tmp_ll[] = "/tmp/dorothy_test_class_XXXXXX.ll";
    char tmp_bin[] = "/tmp/dorothy_test_class_bin_XXXXXX";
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

// ==========================================
// 1. パーサーレベル（正常系）
// ==========================================

TEST(ClassTest, ParseBasicClass) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "class Point {\n"
        "    var x: int;\n"
        "    var y: int;\n"
        "    constructor(x: int, y: int) {\n"
        "        this.x = x;\n"
        "        this.y = y;\n"
        "    }\n"
        "}\n"
        "impl Point {\n"
        "    func sum() -> int {\n"
        "        return this.x + this.y;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    var p: Point = Point(3, 4);\n"
        "    return p.sum();\n"
        "}\n"
    );
    EXPECT_NO_THROW(parser.parse(tokens));
}

static std::string parse_error(const std::string &source) {
    Lexer lexer;
    SnippetParser parser;
    try {
        auto tokens = lexer.lex(source);
        parser.parse(tokens);
    } catch (const ParseError &e) {
        return e.what();
    }
    return "";
}
static void expect_parse_error(const std::string &source, const std::string &code) {
    std::string message = parse_error(source);
    EXPECT_NE(message.find("error[" + code + "]"), std::string::npos) << source << "\n  got: " << message;
}

// Types hold data only: methods go into impl, and traits replace inheritance.
TEST(ClassTest, RejectsMethodsAndInheritance) {
    expect_parse_error("class A { var x: int; func f() -> int { return 1; } }", "class.method");
    expect_parse_error("struct A { var x: int; func f() -> int { return 1; } }", "class.method");
    expect_parse_error("class A { } class B: A { }", "class.inheritance");
    expect_parse_error("class B: Missing { }", "class.inheritance");
    expect_parse_error("abstract class A { }", "removed.keyword");
    expect_parse_error("class A { abstract func f(); }", "removed.keyword");
    expect_parse_error("class A { override func f() { } }", "removed.keyword");
    expect_parse_error("class A { constructor() { super(); } }", "removed.keyword");
    expect_parse_error("func main() -> int { return super.value(); }", "removed.keyword");
    EXPECT_NE(parse_error("class A {\n  func f() { }\n}").find("2:3: error[class.method]: method 'f' must be written in 'impl A { ... }'"),
              std::string::npos);
}

TEST(ClassTest, ParseTraitAndImpl) {
    EXPECT_EQ(parse_error(
        "trait Shape {\n"
        "    func area() -> int;\n"
        "}\n"
        "class Square {\n"
        "    var side: int;\n"
        "    constructor(side: int) { this.side = side; }\n"
        "}\n"
        "impl Shape for Square {\n"
        "    func area() -> int {\n"
        "        return this.side * this.side;\n"
        "    }\n"
        "}\n"
        "func main() -> int { return 0; }\n"), "");
}

TEST(ClassTest, ClassConstructorNoFuncKeyword) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "class MyClass {\n"
        "    var val: int;\n"
        "    constructor(v: int) {\n"
        "        this.val = v;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    var m: MyClass = MyClass(42);\n"
        "    return m.val;\n"
        "}\n"
    );
    EXPECT_NO_THROW(parser.parse(tokens));
}

// ==========================================
// 2. パーサーレベル（異常系）
// ==========================================

TEST(ClassTest, ClassConstructorDuplicateThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "class MyClass {\n"
        "    var val: int;\n"
        "    constructor(v: int) { this.val = v; }\n"
        "    constructor() { this.val = 0; }\n"
        "}\n"
        "func main() -> int { return 0; }\n"
    );
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ClassTest, ClassConstructorFuncKeywordThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "class MyClass {\n"
        "    var val: int;\n"
        "    func constructor(v: int) { this.val = v; }\n"
        "}\n"
        "func main() -> int { return 0; }\n"
    );
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ClassTest, ClassConstructorFuncClassNameThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "class MyClass {\n"
        "    var val: int;\n"
        "    func MyClass(v: int) { this.val = v; }\n"
        "}\n"
        "func main() -> int { return 0; }\n"
    );
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

TEST(ClassTest, InstantiateTraitThrows) {
    EXPECT_NE(parse_error(
        "trait Shape {\n"
        "    func area() -> int;\n"
        "}\n"
        "func main() -> int {\n"
        "    var s: any Shape = Shape();\n"
        "    return 0;\n"
        "}\n").find("cannot create an instance of trait"), std::string::npos);
}

TEST(ClassTest, UnimplementedTraitMethodThrows) {
    expect_parse_error(
        "trait Shape {\n"
        "    func area() -> int;\n"
        "}\n"
        "class Incomplete {\n"
        "    var side: int;\n"
        "    constructor(side: int) { this.side = side; }\n"
        "}\n"
        "impl Shape for Incomplete { }\n"
        "func main() -> int { return 0; }\n", "impl.missing_method");
}

TEST(ClassTest, ImplMethodNotInTraitThrows) {
    expect_parse_error(
        "trait Base { }\n"
        "class Derived { }\n"
        "impl Base for Derived {\n"
        "    func notInBase() -> int { return 1; }\n"
        "}\n"
        "func main() -> int { return 0; }\n", "impl.extra_method");
}



// ==========================================
// 3. LLVM IR 生成検証
// ==========================================

TEST(ClassTest, LLVMEmitClassAndVTable) {
    auto ir = llvm_emit_ir(
        "class Animal {\n"
        "    var age: int;\n"
        "    constructor(age: int) { this.age = age; }\n"
        "}\n"
        "impl Animal {\n"
        "    func speak() -> int { return 42; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var a: Animal = Animal(5);\n"
        "    return a.speak();\n"
        "}\n"
    );
    EXPECT_NE(ir.find("declare ptr @malloc(i64)"), std::string::npos);
    EXPECT_NE(ir.find("declare void @free(ptr)"), std::string::npos);
    EXPECT_NE(ir.find("define void @_dorothy_retain(ptr %obj)"), std::string::npos);
    EXPECT_NE(ir.find("define void @_dorothy_release(ptr %obj)"), std::string::npos);
    EXPECT_NE(ir.find("%class.Animal = type { ptr, i64, i64, i32 }"), std::string::npos);
    EXPECT_NE(ir.find("@vtable.Animal = global [2 x ptr] [ptr @Animal.destructor, ptr @Animal.speak]"), std::string::npos);
    EXPECT_NE(ir.find("define void @Animal.destructor(ptr %this)"), std::string::npos);
    EXPECT_NE(ir.find("define void @Animal.constructor(ptr %this"), std::string::npos);
    EXPECT_NE(ir.find("define i64 @Animal.speak(ptr %this)"), std::string::npos);
    EXPECT_NE(ir.find("call ptr @malloc("), std::string::npos);
}

// ==========================================
// 4. 実行テスト（ネイティブバイナリ検証）
// ==========================================

// 基本的なクラス、フィールドアクセス、コンストラクタ
TEST(ClassTest, ExecBasicClass) {
    std::string src =
        "class Point {\n"
        "    var x: int;\n"
        "    var y: int;\n"
        "    constructor(x: int, y: int) {\n"
        "        this.x = x;\n"
        "        this.y = y;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    var p: Point = Point(10, 25);\n"
        "    return p.x + p.y;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 35);
}

// メソッド呼び出し
TEST(ClassTest, ExecClassMethod) {
    std::string src =
        "class Calculator {\n"
        "    var base: int;\n"
        "    constructor(b: int) { this.base = b; }\n"
        "}\n"
        "impl Calculator {\n"
        "    func add(v: int) -> int { return this.base + v; }\n"
        "    func mul(v: int) -> int { return this.base * v; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var c: Calculator = Calculator(7);\n"
        "    return c.add(3) + c.mul(4);\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), (7 + 3) + (7 * 4)); // 10 + 28 = 38
}

// 参照渡しの検証（変数代入での参照共有）
TEST(ClassTest, ExecPassByReferenceAssignment) {
    std::string src =
        "class Box {\n"
        "    var value: int;\n"
        "    constructor(v: int) { this.value = v; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var b1: Box = Box(10);\n"
        "    var b2: Box = b1;\n"
        "    b2.value = 50;\n"
        "    return b1.value;\n" // b1.value should also be 50 because it's reference passed
        "}\n";
    EXPECT_EQ(run_llvm(src), 50);
}

// 参照渡しの検証（関数引数での参照渡し）
TEST(ClassTest, ExecPassByReferenceFunctionArg) {
    std::string src =
        "class Counter {\n"
        "    var count: int;\n"
        "    constructor(c: int) { this.count = c; }\n"
        "}\n"
        "func increment(c: Counter, amount: int) {\n"
        "    c.count = c.count + amount;\n"
        "}\n"
        "func main() -> int {\n"
        "    var c: Counter = Counter(5);\n"
        "    increment(c, 15);\n"
        "    return c.count;\n" // should be 20
        "}\n";
    EXPECT_EQ(run_llvm(src), 20);
}

// 共通データをフィールドに持つ
TEST(ClassTest, ExecSharedDataInAField) {
    std::string src =
        "class Person {\n"
        "    var age: int;\n"
        "    constructor(age: int) { this.age = age; }\n"
        "}\n"
        "impl Person {\n"
        "    func getAge() -> int { return this.age; }\n"
        "}\n"
        "class Employee {\n"
        "    var person: Person;\n"
        "    var salary: int;\n"
        "    constructor(age: int, salary: int) {\n"
        "        this.person = Person(age);\n"
        "        this.salary = salary;\n"
        "    }\n"
        "}\n"
        "impl Employee {\n"
        "    func getAge() -> int { return this.person.getAge(); }\n"
        "    func getSalary() -> int { return this.salary; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var emp: Employee = Employee(30, 70);\n"
        "    return emp.getAge() + emp.getSalary();\n" // 30 + 70 = 100
        "}\n";
    EXPECT_EQ(run_llvm(src), 100);
}

// デフォルト実装と置き換え
TEST(ClassTest, ExecDefaultMethodAndReplacement) {
    std::string src =
        "trait Computes {\n"
        "    func compute() -> int { return 10; }\n"
        "}\n"
        "class Base { }\n"
        "class Derived { }\n"
        "impl Computes for Base { }\n"
        "impl Computes for Derived {\n"
        "    func compute() -> int { return 25; }\n"
        "}\n"
        "func evaluate(b: any Computes) -> int {\n"
        "    return b.compute();\n"
        "}\n"
        "func main() -> int {\n"
        "    var b: Base = Base();\n"
        "    var d: Derived = Derived();\n"
        "    return evaluate(b) + evaluate(d);\n" // 10 + 25 = 35
        "}\n";
    EXPECT_EQ(run_llvm(src), 35);
}

// trait の実装と多態性
TEST(ClassTest, ExecTraitPolymorphism) {
    std::string src =
        "trait Shape {\n"
        "    func area() -> int;\n"
        "}\n"
        "class Rectangle {\n"
        "    var w: int;\n"
        "    var h: int;\n"
        "    constructor(w: int, h: int) { this.w = w; this.h = h; }\n"
        "}\n"
        "impl Shape for Rectangle {\n"
        "    func area() -> int { return this.w * this.h; }\n"
        "}\n"
        "class Square {\n"
        "    var side: int;\n"
        "    constructor(side: int) { this.side = side; }\n"
        "}\n"
        "impl Shape for Square {\n"
        "    func area() -> int { return this.side * this.side; }\n"
        "}\n"
        "func getArea(s: any Shape) -> int {\n"
        "    return s.area();\n"
        "}\n"
        "func main() -> int {\n"
        "    var r: Rectangle = Rectangle(3, 4);\n"
        "    var sq: Square = Square(5);\n"
        "    return getArea(r) + getArea(sq);\n" // 12 + 25 = 37
        "}\n";
    EXPECT_EQ(run_llvm(src), 37);
}

// any 型のフィールドへの委譲
TEST(ClassTest, ExecDelegationThroughAnyFields) {
    std::string src =
        "trait Valued { func val() -> int; }\n"
        "class Level1 { var a: int; constructor(a: int) { this.a = a; } }\n"
        "impl Valued for Level1 { func val() -> int { return this.a; } }\n"
        "class Level2 {\n"
        "    var inner: any Valued;\n"
        "    var b: int;\n"
        "    constructor(inner: any Valued, b: int) { this.inner = inner; this.b = b; }\n"
        "}\n"
        "impl Valued for Level2 { func val() -> int { return this.inner.val() + this.b; } }\n"
        "func getVal(l: any Valued) -> int {\n"
        "    return l.val();\n"
        "}\n"
        "func main() -> int {\n"
        "    var l1: Level1 = Level1(1);\n"
        "    var l2: Level2 = Level2(l1, 10);\n"
        "    var l3: Level2 = Level2(l2, 100);\n"
        "    return getVal(l1) + getVal(l2) + getVal(l3);\n" // 1 + 11 + 111 = 123
        "}\n";
    EXPECT_EQ(run_llvm(src), 123);
}

// ==========================================
// 5. 参照カウンタ方式（ARC）・メモリ解放テスト
// ==========================================

// 再代入時の旧インスタンス解放と新インスタンス保持
TEST(ClassTest, ExecReassignmentCleanup) {
    std::string src =
        "class Node {\n"
        "    var val: int;\n"
        "    constructor(v: int) { this.val = v; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var a: Node = Node(10);\n"
        "    var b: Node = Node(20);\n"
        "    a = b;\n" // a now shares Node(20), Node(10) is freed
        "    return a.val + b.val;\n" // 20 + 20 = 40
        "}\n";
    EXPECT_EQ(run_llvm(src), 40);
}

// 自己代入の安全性（早期解放されないこと）
TEST(ClassTest, ExecSelfAssignmentSafe) {
    std::string src =
        "class Node {\n"
        "    var val: int;\n"
        "    constructor(v: int) { this.val = v; }\n"
        "}\n"
        "func main() -> int {\n"
        "    var a: Node = Node(99);\n"
        "    a = a;\n" // self-assignment must not cause premature free
        "    return a.val;\n" // 99
        "}\n";
    EXPECT_EQ(run_llvm(src), 99);
}

// クラスメンバ（親オブジェクトが子オブジェクトを保持）の再帰的解放
TEST(ClassTest, ExecNestedClassMemberRecursiveCleanup) {
    std::string src =
        "class Child {\n"
        "    var id: int;\n"
        "    constructor(i: int) { this.id = i; }\n"
        "}\n"
        "class Parent {\n"
        "    var child: Child;\n"
        "    constructor(c: Child) { this.child = c; }\n"
        "}\n"
        "func test_nested() -> int {\n"
        "    var c: Child = Child(50);\n"
        "    var p: Parent = Parent(c);\n"
        "    return p.child.id;\n"
        "}\n"
        "func main() -> int {\n"
        "    return test_nested();\n" // 50
        "}\n";
    EXPECT_EQ(run_llvm(src), 50);
}

// 関数からのインスタンス返却と所有権移譲
TEST(ClassTest, ExecFunctionReturnOwnershipTransfer) {
    std::string src =
        "class Item {\n"
        "    var price: int;\n"
        "    constructor(p: int) { this.price = p; }\n"
        "}\n"
        "func make_item(p: int) -> Item {\n"
        "    var it: Item = Item(p);\n"
        "    return it;\n"
        "}\n"
        "func main() -> int {\n"
        "    var item: Item = make_item(150);\n"
        "    return item.price;\n" // 150
        "}\n";
    EXPECT_EQ(run_llvm(src), 150);
}

// 多態性（any 経由）でのデストラクタ呼び出し
TEST(ClassTest, ExecPolymorphicDestructorWithFields) {
    std::string src =
        "trait Valued {\n"
        "    func getVal() -> int;\n"
        "}\n"
        "class ChildObj {\n"
        "    var score: int;\n"
        "    constructor(s: int) { this.score = s; }\n"
        "}\n"
        "class DerivedObj {\n"
        "    var child: ChildObj;\n"
        "    constructor(c: ChildObj) { this.child = c; }\n"
        "}\n"
        "impl Valued for DerivedObj {\n"
        "    func getVal() -> int { return this.child.score; }\n"
        "}\n"
        "func calc(b: any Valued) -> int {\n"
        "    return b.getVal();\n"
        "}\n"
        "func main() -> int {\n"
        "    var c: ChildObj = ChildObj(77);\n"
        "    var d: DerivedObj = DerivedObj(c);\n"
        "    var b: any Valued = d;\n"
        "    return calc(b);\n" // 77
        "}\n";
    EXPECT_EQ(run_llvm(src), 77);
}

// ループ内で大量に Entity を生成・破棄（ユーザーのユースケース検証）
TEST(ClassTest, ExecMassiveDynamicCreationInLoop) {
    std::string src =
        "class Bullet {\n"
        "    var x: int;\n"
        "    var y: int;\n"
        "    var damage: int;\n"
        "    constructor(x: int, y: int, d: int) {\n"
        "        this.x = x;\n"
        "        this.y = y;\n"
        "        this.damage = d;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    var total: int = 0;\n"
        "    var i: int = 0;\n"
        "    while (i < 10000) {\n"
        "        var b: Bullet = Bullet(i, i * 2, 5);\n"
        "        total = total + b.damage;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    // total = 10000 * 5 = 50000 -> 50000 % 256 = 80 (or return total / 1000 = 50)\n"
        "    return total / 1000;\n" // 50
        "}\n";
    EXPECT_EQ(run_llvm(src), 50);
}

TEST(TraitMethodTest, DelegationChain) {
    EXPECT_EQ(run_llvm(
        "class Base { var x: int; constructor(x: int) { this.x = x; } } "
        "impl Base { func value(n: int) -> int { return this.x + n; } } "
        "class Child { var base: Base; var y: int; "
        "constructor(x: int, y: int) { this.base = Base(x); this.y = y; } } "
        "impl Child { func value(n: int) -> int { return this.base.value(n) + this.y; } } "
        "class Leaf { var child: Child; constructor(x: int, y: int) { this.child = Child(x, y); } } "
        "impl Leaf { func value(n: int) -> int { return this.child.value(n) + 1; } } "
        "func main() -> int { var c = Leaf(10, 20); return c.value(3); }"), 34);
}

TEST(TraitMethodTest, DefaultMethodCallsTheReplacement) {
    EXPECT_EQ(run_llvm(
        "trait T { func value() -> int { return this.extra() + 1; } "
        "func extra() -> int { return 2; } } "
        "class A {} impl T for A {} "
        "class B {} impl T for B { func extra() -> int { return 10; } } "
        "func main() -> int { var a = A(); var b: any T = B(); return a.value() * 10 + b.value(); }"), 41);
}

TEST(TraitMethodTest, DoubleReturnPreservesFractionAcrossDispatch) {
    EXPECT_EQ(run_llvm(
        "trait T { func value() -> double { return 1.25; } "
        "func twice() -> double { return this.value() * 2; } } "
        "class Leaf {} impl T for Leaf {} "
        "func total(t: any T) -> int { return (t.twice() + 0.75) * 20; } "
        "func main() -> int { return total(Leaf()); }"), 65);
}

TEST(TraitMethodTest, FloatConstructorAndMethodConversions) {
    EXPECT_EQ(run_llvm(
        "trait T { func amount() -> float; } "
        "class Base { var value: float; constructor(value: float) { this.value = value; } } "
        "impl T for Base { func amount() -> float { return this.value; } } "
        "class Child { var base: any T; constructor(value: double) { this.base = Base(value); } } "
        "impl T for Child { func amount() -> float { return this.base.amount() + 0.5; } } "
        "func main() -> int { var c = Child(1.25); return c.amount() * 100; }"), 175);
}

TEST(TraitMethodTest, DoubleDefaultCallsTheReplacement) {
    EXPECT_EQ(run_llvm(
        "trait T { func part() -> double { return 1.5; } "
        "func value() -> double { return this.part() + 0.5; } } "
        "class Child {} impl T for Child { func part() -> double { return 2.5; } } "
        "func main() -> int { var c: any T = Child(); return c.value() * 10; }"), 30);
}

TEST(TraitMethodTest, FloatingMethodCanWidenIntegerAndFallThrough) {
    EXPECT_EQ(run_llvm(
        "trait T { func integer() -> double { return 2; } "
        "func empty() -> float {} } "
        "class Child {} impl T for Child {} "
        "impl Child { func value() -> int { return this.integer() * 10 + this.empty(); } } "
        "func ordinary() -> int { return 3; } "
        "func main() -> int { var c = Child(); return c.value() + ordinary(); }"), 23);
}

TEST(TraitMethodTest, FloatingMethodsUseDoubleReturnABI) {
    auto ir = llvm_emit_ir(
        "trait T { func value() -> double; } "
        "class Base {} impl T for Base { func value() -> double { return 1.25; } } "
        "func main() -> int { var c: any T = Base(); return c.value(); }");
    EXPECT_NE(ir.find("define double @Base.value(ptr %this)"), std::string::npos);
    EXPECT_NE(ir.find("call double (ptr) %"), std::string::npos);
}

TEST(TraitMethodTest, RejectsIncompatibleFloatingSignatures) {
    const std::string child = "class Child {} impl T for Child ";
    expect_parse_error("trait T { func value() -> double; } " + child + "{ func value() -> int { return 2; } }", "impl.signature");
    expect_parse_error("trait T { func value() -> int; } " + child + "{ func value() -> float { return 2.5; } }", "impl.signature");
    expect_parse_error("trait T { func value(x: double) -> int; } " + child + "{ func value(x: float) -> int { return 2; } }",
                       "impl.signature");
}

TEST(NestedReceiverTest, ClassInsideDeepStructPathMutatesOnlySelectedReceiver) {
    EXPECT_EQ(run_llvm(
        "class Counter { var value: int; constructor(v: int) { this.value = v; } "
        "} impl Counter { func add(n: int) -> int { this.value = this.value + n; return this.value; } } "
        "struct Leaf { var counter: Counter; constructor() { this.counter = Counter(5); } } "
        "struct Branch { var leaf: Leaf; constructor() { this.leaf.counter = Counter(5); } } "
        "struct Root { var branch: Branch; var sibling: Counter; constructor() { "
        "this.branch.leaf.counter = Counter(5); this.sibling = Counter(99); } } "
        "func main() -> int { var root = Root(); var changed = root.branch.leaf.counter.add(2); "
        "return changed + root.sibling.value; }"), 106);
}

TEST(NestedReceiverTest, NestedThisReceiverKeepsDispatchAndSiblings) {
    EXPECT_EQ(run_llvm(
        "trait Adds { func add(n: int) -> int; } "
        "class Base { var value: int; constructor(v: int) { this.value = v; } } "
        "impl Adds for Base { func add(n: int) -> int { this.value = this.value + n; return this.value; } } "
        "class Child { var base: Base; constructor(v: int) { this.base = Base(v); } } "
        "impl Adds for Child { func add(n: int) -> int { return this.base.add(n) + 10; } } "
        "class Holder { var selected: any Adds; var sibling: Base; constructor() { "
        "this.selected = Child(3); this.sibling = Base(80); } } "
        "impl Holder { func update(n: int) -> int { return this.selected.add(n) + this.sibling.value; } } "
        "func main() -> int { var h = Holder(); return h.update(2); }"), 95);
}

TEST(NestedReceiverTest, NestedNullableReceiversRequireGuards) {
    EXPECT_THROW(llvm_emit_ir(
        "class Counter { } impl Counter { func value() -> int { return 1; } } "
        "struct Holder { var counter: Counter?; } "
        "func main() -> int { var h = Holder(); return h.counter.value(); }"), CompileError);
    EXPECT_EQ(run_llvm(
        "class Counter { } impl Counter { func value() -> int { return 7; } } "
        "struct Holder { var counter: Counter?; } "
        "func main() -> int { var h = Holder(); h.counter = Counter(); "
        "if(h.counter == null) { return 0; } return h.counter.value(); }"), 7);
}

TEST(NestedReceiverTest, InvalidNestedReceiversReportCompileErrors) {
    for (const auto &source : {
        "struct Inner { var value: int; } struct Outer { var inner: Inner; } "
        "func main() -> int { var o = Outer(); return o.inner.missing.value(); }",
        "struct Inner { var value: int; } struct Outer { var inner: Inner; } "
        "func main() -> int { var o = Outer(); return o.inner.value.method(); }",
        "class Counter { } impl Counter { func value(n: int) -> int { return n; } } "
        "struct Inner { var counter: Counter?; } struct Outer { var inner: Inner; } "
        "func main() -> int { var o = Outer(); o.inner.counter = Counter(); "
        "return o.inner.counter.missing(); }",
        "class Counter { } impl Counter { func value(n: int) -> int { return n; } } "
        "struct Inner { var counter: Counter?; } struct Outer { var inner: Inner; } "
        "func main() -> int { var o = Outer(); o.inner.counter = Counter(); "
        "return o.inner.counter.value(); }"}) {
        EXPECT_THROW(llvm_emit_ir(source), CompileError) << source;
    }
}

TEST(NestedReceiverTest, ClassOwnedStructStorageSupportsMixedNestedPaths) {
    EXPECT_EQ(run_llvm(
        "class Counter { var value: int; constructor(v: int) { this.value = v; } "
        "} impl Counter { func add(n: int) -> int { this.value = this.value + n; return this.value; } } "
        "struct Leaf { var counter: Counter; constructor() { this.counter = Counter(4); } } "
        "struct Branch { var leaf: Leaf; constructor() { this.leaf.counter = Counter(4); } } "
        "class Holder { var selected: Branch; var sibling: Counter; constructor() { "
        "this.selected.leaf.counter = Counter(4); this.sibling = Counter(80); } "
        "} impl Holder { func update() -> int { return this.selected.leaf.counter.add(3); } } "
        "func main() -> int { var h = Holder(); var alias = h; "
        "var changed = alias.update(); return changed + h.selected.leaf.counter.value + h.sibling.value; }"), 94);
}

TEST(NestedReceiverTest, RetainedClassLeafSurvivesClassOwnedStructDestruction) {
    EXPECT_EQ(run_llvm(
        "class Counter { var value: int; constructor(v: int) { this.value = v; } "
        "} impl Counter { func valueOf() -> int { return this.value; } } "
        "struct Inner { var counter: Counter; constructor() { this.counter = Counter(42); } } "
        "class Holder { var inner: Inner; constructor() { this.inner.counter = Counter(42); } } "
        "func keep() -> Counter { var h = Holder(); var saved = h.inner.counter; return saved; } "
        "func main() -> int { var saved = keep(); return saved.valueOf(); }"), 42);
}

TEST(NestedReceiverTest, WholeClassOwnedStructsAreCopied) {
    EXPECT_EQ(run_llvm(
        "struct Inner { var value: int; } class Holder { var inner: Inner; } "
        "func main() -> int { var h = Holder(); h.inner.value = 4; "
        "var copy: Inner = h.inner; h.inner.value = 5; return copy.value; }"), 4);
}

TEST(NestedReceiverTest, StructBackingOwnerSurvivesArgumentEvaluation) {
    EXPECT_EQ(run_llvm(
        "struct Counter { var value: int; } impl Counter { func add(n: int) -> int { "
        "this.value = this.value + n; return this.value; } } "
        "class Owner { var branch: Counter; constructor() { this.branch.value = 41; } } "
        "class Holder { var owner: Owner?; constructor() { this.owner = Owner(); } "
        "} impl Holder { func drop() -> int { this.owner = null; return 1; } } "
        "func main() -> int { var h = Holder(); if(h.owner == null) { return 0; } "
        "return h.owner.branch.add(h.drop()); }"), 42);
}

TEST(NestedReceiverTest, ClassLeafReceiverSurvivesArgumentEvaluation) {
    EXPECT_EQ(run_llvm(
        "class Node { var value: int; constructor() { this.value = 41; } "
        "} impl Node { func add(n: int) -> int { return this.value + n; } } "
        "struct Branch { var node: Node?; } "
        "class Owner { var branch: Branch; constructor() { this.branch.node = Node(); } } "
        "class Holder { var owner: Owner?; constructor() { this.owner = Owner(); } "
        "} impl Holder { func drop() -> int { this.owner = null; return 1; } } "
        "func main() -> int { var h = Holder(); if(h.owner == null) { return 0; } "
        "if(h.owner.branch.node == null) { return 0; } return h.owner.branch.node.add(h.drop()); }"), 42);
}

TEST(NestedReceiverTest, StructFieldAssignmentPinsOwnerAcrossRightHandSide) {
    EXPECT_EQ(run_llvm(
        "struct Counter { var value: int; } "
        "class Owner { var branch: Counter; } "
        "class Holder { var owner: Owner?; constructor() { this.owner = Owner(); } "
        "} impl Holder { func drop() -> int { this.owner = null; return 41; } } "
        "func main() -> int { var h = Holder(); if(h.owner == null) { return 0; } "
        "var result = (h.owner.branch.value = h.drop()); return result; }"), 41);
}
