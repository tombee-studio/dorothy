#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/cpu.hpp"
#include "../include/lexer.hpp"
#include "../include/parser.hpp"

namespace {
const string kTypes = R"(
import "stdio.h";
class Square { var side: int; constructor(side: int) { this.side = side; } }
class Circle { var r: int; constructor(r: int) { this.r = r; } }
class Plain { var x: int; constructor() { this.x = 1; } }
struct Point { var x: int; constructor(x: int) { this.x = x; } }
trait Shape { func area() -> int; func twice() -> int { return this.area() * 2; } }
trait Named { func name() -> string; }
impl Shape for Square { func area() -> int { return this.side * this.side; } }
impl Shape for Circle { func area() -> int { return 3 * this.r; } func twice() -> int { return 7; } }
impl Named for Square { func name() -> string { return "square"; } }
)";

int run_bytecode(const string &source) {
    Parser parser;
    auto tokens = Lexer().lex(source);
    auto program = parser.parse(tokens);
    map<string, int> vars, functions;
    vector<Code> codes;
    for (auto function : program) function->compile(codes, vars, functions, 4);
    codes.insert(codes.begin(), {Code::makeCode(Code::CALL, functions.at("main"), 0), Code::makeCode(Code::PUSHR, 2, 0),
                                 Code::makeCode(Code::POP, 2, 0), Code::makeCode(Code::EXIT, 0, 0)});
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}

string compile_error(const string &source) {
    try {
        Parser parser;
        auto tokens = Lexer().lex(source);
        parser.parse(tokens);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}

void expect_error(const string &source, const string &code) {
    string message = compile_error(source);
    EXPECT_NE(message.find("error[" + code + "]"), string::npos) << code << " got: " << message;
}

void expect_main_error(const string &body, const string &code) {
    expect_error(kTypes + "func main() { " + body + " return 0; }", code);
}
} // namespace

TEST(ImplTraitTest, TokensAndErrorsHavePositions) {
    auto tokens = Lexer().lex("// c\n  var x", "a.dorothy");
    EXPECT_EQ(tokens[0].location(), "a.dorothy:2:3");
    EXPECT_EQ(tokens[1].location(), "a.dorothy:2:7");
    EXPECT_EQ(compile_error("func main() {\n  let s: string = null;\n  return 0;\n}").compare(0, 5, "2:3: "), 0);
    EXPECT_EQ(compile_error("struct A { }\nimpl B { }").compare(0, 5, "2:6: "), 0);
}

TEST(ImplTraitTest, DispatchDefaultsAndDowncast) {
    EXPECT_EQ(run_dorothy(kTypes + R"(
func sum(s: any Shape) -> int { return s.area() * 100 + s.twice(); }
func main() {
    var sq: Square = Square(3);
    let shapes: Array<any Shape> = [sq, Circle(5)];
    sq.side = 4;
    if (sum(shapes[0]) != 1632) return 1;
    if (sum(shapes[1]) != 1507) return 2;
    let s: any Shape = shapes[0];
    let back: Square? = s as Square;
    if (back == null) return 3;
    if (back.side != 4) return 4;
    if ((s as Circle) != null) return 5;
    var none: any Shape? = null;
    if ((none as Square) != null) return 6;
    let n: any Named = sq;
    if (n.name() != "square") return 7;
    if (s != sq) return 8;
    if (s == shapes[1]) return 9;
    return 0;
})"), 0);
}

TEST(ImplTraitTest, OrderSplitImplsAndStaticCalls) {
    EXPECT_EQ(run_dorothy(R"(
func main() {
    let c: Counter = Counter();
    c.add(2); c.add(3);
    if (c.get() != 5) return 1;
    if (c.describe() != "thing") return 2;
    return 0;
}
impl Describe for Counter { }
trait Describe { func describe() -> string { return "thing"; } }
impl Counter { func get() -> int { return this.n; } }
impl Counter { func add(k: int) { this.n = this.get() + k; } }
class Counter { var n: int; constructor() { this.n = 0; } }
)"), 0);
}

TEST(ImplTraitTest, StructImplChangesTheOriginalOnBothBackends) {
    const string source = R"(
struct Point { var x: int; constructor(x: int) { this.x = x; } }
trait Movable { func move(d: int); func jump() { this.move(10); } }
impl Point { func get() -> int { return this.x; } }
impl Movable for Point { func move(d: int) { this.x = this.x + d; } }
func main() {
    var p: Point = Point(1);
    p.move(2); p.jump();
    return p.get();
})";
    EXPECT_EQ(run_dorothy(source), 13);
    EXPECT_EQ(run_bytecode(source), 13);
}

TEST(ImplTraitTest, AnyValuesAreCounted) {
    EXPECT_EQ(run_dorothy(kTypes + R"(
class Holder { var s: any Shape; weak var w: Square?;
    constructor(s: any Shape) { this.s = s; this.w = null; } }
func make(n: int) -> any Shape { return Square(n); }
func track() -> Holder {
    let sq: Square = Square(2);
    var h: Holder = Holder(sq);
    h.w = sq;
    return h;
}
func main() {
    var h: Holder = track();
    if (h.w == null) return 1;
    if (h.s.area() != 4) return 2;
    h.s = make(5);
    if (h.w != null) return 3;
    if (h.s.area() != 25) return 4;
    let q: Square? = make(6) as Square;
    if (q == null) return 5;
    if (q.side != 6) return 6;
    return 0;
})"), 0);
}

TEST(ImplTraitTest, AnyAndAsStayUsableAsNames) {
    EXPECT_EQ(run_dorothy(R"(
class R { var as: int; constructor() { this.as = 2; } }
impl R { func any() -> int { return this.as; } }
func main() { let any: R = R(); let as: int = any.any(); if (as + 1 != 3) return 1; return 0; }
)"), 0);
}

TEST(ImplTraitTest, ImplErrors) {
    expect_error("impl Missing { }", "impl.unknown_type");
    expect_error(kTypes + "impl Shape { }", "impl.unknown_type");
    expect_error(kTypes + "impl Plain for Square { }", "impl.unknown_trait");
    expect_error(kTypes + "impl Plain { var y: int; }", "impl.member");
    expect_error(kTypes + "impl Plain { func f(); }", "impl.member");
    expect_error(kTypes + "impl Named for Square { func name() -> string { return \"\"; } }", "impl.duplicate_trait");
    expect_error(kTypes + "impl Square { func twice() -> int { return 1; } }", "impl.duplicate_method");
    expect_error(kTypes + "impl Named for Plain { }", "impl.missing_method");
    expect_error(kTypes + "impl Named for Plain { func name() -> string { return \"\"; } func f() { } }", "impl.extra_method");
    expect_error(kTypes + "impl Named for Plain { func name() -> string? { return null; } }", "impl.signature");
    expect_error(kTypes + "impl Named for Plain { func name(x: int) -> string { return \"\"; } }", "impl.signature");
    expect_error("class A { } class B: A { } impl B { }", "impl.inheritance");
}

TEST(ImplTraitTest, TraitErrors) {
    expect_error("trait T { var x: int; }", "trait.member");
    expect_error("trait A { } trait B: A { }", "trait.inheritance");
    expect_error("trait T { func f() -> int { return this.x; } }", "trait.default_this");
    expect_error("trait T { func f() { let t: any T = this; } }", "trait.default_this");
    EXPECT_NE(compile_error("trait T { } class T { }"), "");
    EXPECT_NE(compile_error("trait T { func f() -> string { return 1; } }"), "");
}

TEST(ImplTraitTest, AnyErrors) {
    expect_main_error("let s: Shape = Square(1);", "any.missing");
    expect_main_error("let s: any Plain = Plain();", "any.unknown_trait");
    expect_main_error("let s: any Shape = Plain();", "any.not_implemented");
    expect_main_error("let s: any Shape = Square(1); let n: any Named = s;", "any.not_implemented");
    expect_main_error("let s: any Shape = Square(1); let q: Square = s;", "any.not_implemented");
    expect_main_error("let a: Array<Square> = []; let b: Array<any Shape> = a;", "any.not_implemented");
    expect_main_error("let a: Array<any Shape> = []; a.push(Plain());", "any.not_implemented");
    expect_main_error("let s: any Shape = Square(1); if (s == Plain()) return 1;", "any.not_implemented");
    expect_main_error("let p: Point = Point(1); let s: any Shape = p;", "any.struct");
    expect_main_error("let s: any Shape = Square(1); printf(\"%p\", s);", "any.c_argument");
    expect_error(kTypes + "class H { weak var s: any Shape?; }", "any.weak");
    EXPECT_NE(compile_error(kTypes + "func main() { let s: any Shape? = null; return s.area(); }"), "");
}

TEST(ImplTraitTest, AsErrors) {
    expect_main_error("let q: Square = Square(1); let r: Square? = q as Square;", "as.source");
    expect_main_error("let s: any Shape = Square(1); let r: Plain? = s as Plain;", "as.target");
    expect_main_error("let s: any Shape = Square(1); let r: any Named? = s as Named;", "as.target");
}
