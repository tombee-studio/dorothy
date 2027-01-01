#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/check.hpp"
#include "../include/cpu.hpp"
#include <algorithm>
#include <filesystem>

namespace {
std::filesystem::path scratch() {
    auto info = ::testing::UnitTest::GetInstance()->current_test_info();
    return std::filesystem::temp_directory_path() / (string("dorothy_spec_") + info->name());
}

struct Result {
    string error;
    vector<string> warnings;
};

// Compiles the code in main.dorothy with the declarations in s.spec.dorothy.
Result compile(const string &spec, const string &code) {
    auto dir = scratch();
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "s.spec.dorothy") << spec;
    std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    Result result;
    SnippetParser parser;
    try {
        parser.parse_file((dir / "main.dorothy").string());
    } catch (const std::exception &e) {
        result.error = e.what();
    }
    result.warnings = parser.getWarnings();
    std::filesystem::remove_all(dir);
    return result;
}

void expect_ok(const string &spec, const string &code) { EXPECT_EQ(compile(spec, code).error, ""); }

void expect_error(const string &spec, const string &code, const string &text) {
    string error = compile(spec, code).error;
    EXPECT_NE(error.find(text), string::npos) << text << " got: " << error;
}

const string kData = R"(
class Account { var balance: int; var log: Array<int>; var pos: Point;
    constructor(initial: int) { this.balance = initial; this.log = []; this.pos = Point(); } }
class Other { var x: int; constructor() { this.x = 0; } }
struct Point { var x: int; constructor() { this.x = 0; } }
trait Shape { func area() -> int; func twice() -> int { return this.area() * 2; } }
)";
const string kImpl = R"(
impl Account { func withdraw(amount: int) -> int { this.balance = this.balance - amount; this.note(); return 1; }
               func note() { this.log.push(1); } }
)";

int run_bytecode(const string &source) {
    SnippetParser parser;
    auto tokens = Lexer().lex(source);
    auto program = parser.parse(tokens);
    map<string, int> functions;
    vector<Code> codes;
    compile_program(program, codes, functions, 4);
    codes.insert(codes.begin(), {Code::makeCode(Code::CALL, functions.at("main"), 0), Code::makeCode(Code::PUSHR, 2, 0),
                                 Code::makeCode(Code::POP, 2, 0), Code::makeCode(Code::EXIT, 0, 0)});
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}

string plain_error(const string &source) {
    try {
        SnippetParser parser;
        auto tokens = Lexer().lex(source);
        parser.parse(tokens);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}
} // namespace

TEST(LogicalTest, ShortCircuitOnBothBackends) {
    const string source = R"(
struct Log { var n: int; constructor() { this.n = 0; }
}
impl Log {
    func hit(value: int) -> int { this.n = this.n + 1; return value; } }
func main() -> int {
    var l: Log = Log();
    if ((0 && l.hit(1)) != 0) return 1;
    if ((5 || l.hit(1)) != 1) return 2;
    if (l.n != 0) return 3;
    if (!(l.hit(2) && l.hit(3))) return 4;
    if (l.hit(0) || l.hit(0)) return 5;
    if (l.n != 4) return 6;
    if (!0 != 1) return 7;
    if (1 || 0 && 0) { } else return 8;
    var i: int = 0;
    while (i < 10 && !(i == 4)) i = i + 1;
    if (i != 4) return 9;
    return 42;
})";
    EXPECT_EQ(run_dorothy(source), 42);
    EXPECT_EQ(run_bytecode(source), 42);
}

TEST(LogicalTest, ProvesNonNullAndReleasesTemporaries) {
    EXPECT_EQ(run_dorothy(R"(
class P { var hp: int; var next: P?; constructor(hp: int) { this.hp = hp; this.next = null; } }
func name(n: int) -> string { if (n > 0) return "a" + "b"; return ""; }
func make(n: int) -> P { return P(n); }
func hp(p: P) -> int { return p.hp; }
func check(p: P?) -> int {
    if (p != null && p.hp > 3) return 1;
    if (p == null || p.hp == 0) return 2;
    return p.hp;
}
func main() {
    if (check(null) != 2) return 1;
    if (check(P(5)) != 1) return 2;
    if (check(P(3)) != 3) return 3;
    var i: int = 0;
    while (i < 50) {
        if (i == 60 && name(i) == "ab") return 4;
        if (i == 60 || hp(make(i)) == 60) return 5;
        i = i + 1;
    }
    if (0.0 || !0.5) return 6;
    return 0;
})"), 0);
    const string p = "class P { var hp: int; var q: P?; constructor() { this.hp = 1; this.q = null; } } ";
    EXPECT_NE(plain_error(p + "func f(p: P?) -> int { if (p != null || p.hp) return 1; return 0; }"), "");
    EXPECT_NE(plain_error(p + "func f(p: P?) -> int { if (!(p != null)) return p.hp; return 0; }"), "");
    EXPECT_NE(plain_error(p + "func f(p: P) -> int { if (p && 1) return 1; return 0; }"), "");
    // The right side can undo what the left side proved.
    EXPECT_NE(plain_error(p + "func g(p: P) -> int { p.q = null; return 1; } "
                              "func f(p: P) -> int { if (p.q != null && g(p)) return p.q.hp; return 0; }"), "");
    EXPECT_EQ(plain_error(p + "func f(p: P?) -> int { if (!(p == null) && p.hp == 1) return p.hp; return 0; }"), "");
}

TEST(SpecTest, WhereDeclarationsCanBeWritten) {
    EXPECT_NE(plain_error("class A { } spec class A { }").find("error[spec.location]"), string::npos);
    EXPECT_NE(plain_error("stereotype S { }").find("error[spec.location]"), string::npos);
    expect_error("func f() { return 0; }", "", "error[spec.implementation]");
    expect_error("class A { } impl A { }", "", "error[spec.implementation]");
    EXPECT_EQ(plain_error("func f(spec: int, example: int, only: int) -> int { let uses: int = spec; return uses + only; }"), "");
}

TEST(SpecTest, SignaturesAndMissingImplementations) {
    expect_ok(kData + "spec class Account { constructor(i: int) { } func withdraw(n: int) -> int; func note(); }\n"
                      "spec func go(a: Account) -> int;",
              kImpl + "func go(x: Account) -> int { return 1; }");
    auto missing = compile(kData + "spec class Account { exposes only {\nwithdraw\nimpl Shape\n} func withdraw(n: int) -> int; }\n"
                                   "spec class Ghost { }\nspec func go();\nspec impl Shape for Other { }", "").error;
    for (string text : {"unimplemented: Account: func withdraw(n: int) -> int", "unimplemented: impl Shape for Account",
                        "unimplemented: class Ghost", "unimplemented: func go() -> long", "unimplemented: impl Shape for Other"})
        EXPECT_NE(missing.find(text), string::npos) << text << " got: " << missing;
    EXPECT_NE(missing.find("s.spec.dorothy:9:1: "), string::npos) << missing;
    expect_error(kData + "spec class Account { func withdraw(n: long) -> int; }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec class Account { constructor() { } }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec trait Shape { func area() -> string { } }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec class Account { } spec class Account { }", kImpl, "error[spec.duplicate]");
    expect_error(kData + "spec class Other { func area() -> int; }", "impl Shape for Other { func area() -> int { return 1; } }",
                 "error[spec.trait_method]");
}

TEST(SpecTest, NamesTheKindOfType) {
    expect_error(kData + "spec Account { }", "", "error[spec.kind]: write 'spec class Account' or 'spec struct Account'");
    expect_error(kData + "spec struct Account { }", "", "error[spec.kind]: 'Account' is a class; write 'spec class Account'");
    expect_error(kData + "spec class Point { }", "", "error[spec.kind]: 'Point' is a struct; write 'spec struct Point'");
    expect_error(kData + "spec class Shape { }", "", "error[spec.kind]: 'Shape' is a trait; write 'spec trait Shape'");
    // The program decides what a type is, wherever it is declared.
    expect_error("spec class P { } spec func f(p: P);", "struct P { constructor() { } } func f(p: P) { return 0; }", "error[spec.kind]: 'P' is a struct");
}

// The type has the properties of the spec, and can have more.
TEST(SpecTest, Properties) {
    const string spec = "spec class Node { var value: int; weak var parent: Node?; var names: Array<string>;\n"
                        "constructor(v: int) { ensures this.value == v; } }\n";
    auto node = [](const string &fields) {
        return "class Node { " + fields + " constructor(v: int) { this.value = v; this.names = []; } }";
    };
    const string rest = "weak var parent: Node?; var names: Array<string>;";
    expect_ok(spec, node("var hidden: int; var value: int; " + rest));
    expect_ok("spec struct P { var x: int; }", "struct P { var y: int; var x: int; constructor() { this.x = 0; this.y = 0; } }");
    auto missing = compile(spec + "spec struct P { var x: int; }",
                           "class Node { constructor(v: int) { } } struct P { constructor() { } }").error;
    for (string text : {"s.spec.dorothy:1:19: unimplemented: Node: var value: int", "unimplemented: Node: weak var parent: Node?",
                        "unimplemented: Node: var names: Array<string>", "unimplemented: P: var x: int"})
        EXPECT_NE(missing.find(text), string::npos) << text << " got: " << missing;
    expect_error(spec, node("var value: long; " + rest), "error[spec.signature]: 'var value: int' differs from 'var value: long' of Node");
    expect_error(spec, node("var value: int; var parent: Node?; var names: Array<string>;"), "differs from 'var parent: Node?'");
    // `ensures` checks what the implementation does with them.
    expect_error(spec, "class Node { var value: int; " + rest + " constructor(v: int) { this.value = 0; this.names = []; } }",
                 "error[contract.ensures]");
    expect_error("spec class A { var x: int; var x: long; }", "", "error[spec.duplicate]");
    expect_error("spec struct P { weak var p: P?; }", "", "'weak' cannot be used in a struct");
    expect_error("trait T { } spec trait T { var x: int; }", "", "'var' cannot be used here");
}

// Properties that are not in the spec can only be used by the type itself.
TEST(SpecTest, PropertiesFromOutside) {
    const string spec = "spec class A { var shown: int; var pos: P; } spec struct P { var x: int; }\n";
    const string code = "class A { var shown: int; var hidden: int; var pos: P; constructor() { this.shown = 0; this.hidden = 0; this.pos = P(); } }\n"
                        "struct P { var x: int; var y: int; constructor() { this.x = 0; this.y = 0; } }\n"
                        "impl A { func same(o: A) -> int { return this.hidden + o.hidden; } }\n";
    expect_ok(spec, code + "func f(a: A) -> int { return a.shown + a.pos.x; } func main() { let a = A(); return a.shown; }");
    const string error = "error[property.access]: ";
    expect_error(spec, code + "func f(a: A) -> int { return a.hidden; }", error + "f refers to A.hidden, which is not in the spec of A at ");
    expect_error(spec, code + "func f(a: A) -> int { return a.pos.y; }", error + "f refers to P.y");
    expect_error(spec, code + "func main() { let a = A(); return a.hidden; }", error + "main refers to A.hidden");
    expect_error(spec, code + "class B { } impl B { func f(a: A) -> int { return a.hidden; } }", error + "B.f refers to A.hidden");
    // `writes` does not make a property visible.
    expect_error(spec + "spec func f(a: A) { writes A.hidden; }", code + "func f(a: A) { a.hidden = 1; return 0; }", error + "f refers to A.hidden");
    expect_error(spec + "example \"e\" { let a: A = A(); expect a.hidden == 0; }", code, "refers to A.hidden");
    // The contracts of other code are outside too; those of the type are not.
    expect_error(spec + "spec func f(a: A) { requires a.hidden == 0; }", code + "func f(a: A) { return 0; }", "refers to A.hidden");
    expect_ok("spec class A { constructor() { ensures this.hidden == 0; } }",
              "class A { var hidden: int; constructor() { this.hidden = 0; } }");
}

// A design can be written before any of its types exist.
TEST(SpecTest, TypesKnownOnlyFromTheirSpec) {
    const string spec = "spec class A { var b: B; func go(b: B) -> int; example \"e\" { let a: A = A(); expect a.go(a.b); } }\n"
                        "spec struct B { var n: int; }\nspec func f(a: A) -> B;\nspec impl T for A { }\ntrait T { func t(); }";
    string error = compile(spec, "impl A { func go(b: B) -> int { return b.n; } } impl T for A { func t() { } }").error;
    for (string text : {"unimplemented: class A", "unimplemented: struct B", "unimplemented: func f(a: A) -> B"})
        EXPECT_NE(error.find(text), string::npos) << text << " got: " << error;
    EXPECT_EQ(error.find("impl T for A"), string::npos) << error; // it exists; only its type is missing
}

TEST(SpecTest, UsesOnly) {
    const string code = "import \"stdio.h\"; func helper() { return 0; }\n"
                        "impl Other { func f(a: Account) -> int { let i = a.balance; helper(); puts(\"\"); return i; } }";
    expect_ok(kData + "spec class Other { uses only {\nAccount\nhelper\nputs\n} }", code);
    expect_error(kData + "spec class Other { uses only {\nhelper\nputs\n} }", code, "Other.f uses 'Account'");
    expect_error(kData + "spec class Other { uses only {\nAccount\nputs\n} }", code, "Other.f uses 'helper'");
    expect_error(kData + "spec class Other { uses only {\nAccount\nhelper\n} }", code, "error[uses.violation]: Other.f uses 'puts'");
    // Inferred types count, and a stereotype stands for the types that have it.
    const string inferred = "func make() -> Account { return Account(1); } impl Other { func f() -> int { let a = make(); return a.balance; } }";
    expect_error(kData + "spec class Other { uses only make; }", inferred, "Other.f uses 'Account'");
    expect_ok(kData + "stereotype D { uses only {\nD\nmake\nPoint\n} } spec class Account as D { var balance: int; } spec class Other as D { }",
              "func make() -> int { return 1; } impl Other { func f(a: Account) -> int { return a.balance; } }");
}

TEST(SpecTest, UsesWarnings) {
    auto result = compile(kData + "spec class Other { uses only {\nAccount\nfopen\n} }", "import \"stdio.h\";");
    EXPECT_EQ(result.error, "");
    EXPECT_EQ(result.warnings.size(), 2u);
    expect_error(kData + "spec class Other { uses only Acount; }", "", "error[constraint.unknown]");
    expect_error(kData + "spec func go() { uses only none; }", "func go() { let o = Other(); return 0; }", "go uses 'Other'");
}

TEST(SpecTest, Writes) {
    const string outside = "func poke(a: Account) { a.balance = 1; return 0; }";
    expect_ok(kData, outside);
    expect_error(kData + "spec class Account { }", outside, "error[writes.violation]: poke writes Account.balance");
    expect_ok(kData + "spec class Account { var balance: int; } spec func poke(a: Account) { writes Account.balance; }", outside);
    expect_error(kData + "spec class Account { }", "func f(a: Account) { a.log.push(1); return 0; }", "f writes Account.log");
    expect_error(kData + "spec class Account { }", "func f(a: Account) { a.log[0] = 1; return 0; }", "f writes Account.log");
    expect_error(kData + "spec class Account { }", "func f(a: Account) { a.pos.x = 1; return 0; }", "f writes Account.pos");
    expect_ok(kData + "spec class Account { }", "impl Account { func f() { this.pos.x = 1; } }");
    expect_error(kData + "spec class Other { }", "impl Other { " + outside + " }", "Other.poke writes Account.balance");
    // Methods: calls on `this` count.
    expect_ok(kData + "spec class Account { func withdraw(n: int) -> int { writes {\nthis.balance\nthis.log\n} } }", kImpl);
    expect_error(kData + "spec class Account { func withdraw(n: int) -> int { writes this.balance; } }", kImpl,
                 "Account.note (called by withdraw) writes this.log");
    expect_error(kData + "spec class Account { func withdraw(n: int) -> int { writes none; } }", kImpl, "writes this.balance");
    expect_error(kData + "spec class Account { func withdraw(n: int) -> int { writes this.balanse; } }", kImpl, "error[constraint.unknown]");
}

TEST(SpecTest, ExposesOnly) {
    const string user = "func f(a: Account) { a.withdraw(1); return 0; }";
    expect_ok(kData + "spec class Account { exposes only withdraw; }", kImpl + user);
    expect_error(kData + "spec class Account { exposes only note; }", kImpl + user, "error[exposes.call]: f calls Account.withdraw");
    const string shape = "impl Shape for Account { func area() -> int { return 1; } }";
    expect_error(kData + "spec class Account { exposes only none; }", shape, "error[exposes.trait]");
    expect_ok(kData + "spec class Account { exposes only impl Shape; }", shape + "func f(s: any Shape) { return s.area(); }");
}

TEST(SpecTest, Stereotypes) {
    const string shape = "impl Shape for Other { func area() -> int { return 1; } }";
    expect_ok(kData + "stereotype S { exposes only impl Shape; } spec class Other as S { }", shape);
    expect_error(kData + "stereotype S { exposes only impl Shape; } spec class Other as S { }", "", "unimplemented: impl Shape for Other");
    expect_error(kData + "spec class Other as Missing { }", "", "error[stereotype.unknown]");
    expect_error(kData + "stereotype Other { }", "", "redefinition of type");
    // Both must allow it: a stereotype is an upper bound, and does not grant a write.
    const string poke = "impl Other { func f(a: Account) { a.balance = 1; } }";
    expect_error(kData + "stereotype S { writes Account.balance; } spec class Other as S { }", poke, "error[writes.violation]");
    expect_error(kData + "stereotype S { writes Account.log; } spec class Other as S { writes Account.balance; }", poke,
                 "which stereotype S does not allow");
    expect_ok(kData + "stereotype S { writes Account.balance; } spec class Other as S { writes Account.balance; }", poke);
    expect_error(kData + "stereotype S { uses only none; } spec class Other as S { uses only Account; writes Account.balance; }", poke,
                 "Other.f uses 'Account'");
}

TEST(SpecTest, StereotypeKind) {
    expect_ok(kData + "stereotype S for struct { } spec struct Point as S { }", "");
    expect_ok(kData + "stereotype C for class { uses only none; } spec class Other as C { }", "");
    expect_error("class Other { }\nstereotype S for struct { }\nspec class Other as S { }", "",
                 "s.spec.dorothy:3:21: error[stereotype.kind]: class Other cannot have stereotype S, which is for a struct at ");
    expect_error(kData + "stereotype C for class { } spec struct Point as C { }", "", "error[stereotype.kind]: struct Point");
    expect_error("stereotype S for struct { } spec class Later as S { }", "", "error[stereotype.kind]"); // before it is implemented
    expect_error("stereotype S for trait { }", "", "expected 'class' or 'struct' after 'for'");
}

TEST(SpecTest, StereotypeProperties) {
    const string role = kData + "stereotype S { var x: int; } ";
    // The property is a part of the spec of each type, so other code can refer to it.
    expect_ok(role + "spec class Other as S { } spec struct Point as S { }",
              "func f(o: Other, p: Point) -> int { return o.x + p.x; }");
    expect_ok(role + "spec class Other as S { var x: int; }", "");
    expect_error(role + "spec class Account as S { }", "", "unimplemented: Account: var x: int (stereotype S)");
    expect_error(kData + "stereotype S { var x: long; } spec class Other as S { }", "",
                 "error[spec.signature]: 'var x: long' of stereotype S at ");
    expect_error(kData + "stereotype S { weak var x: Account?; } spec class Other as S { }", "", "error[spec.signature]");
    expect_error(role + "spec class Other as S { } spec class Account { }", "func f(a: Account) -> int { return a.balance; }",
                 "error[property.access]");
    expect_error("stereotype S { var x: int; var x: int; }", "", "error[spec.duplicate]");
    expect_error("stereotype S for struct { weak var x: int; }", "", "'weak' cannot be used in a struct");
}

TEST(SpecTest, StereotypeWithoutProperties) {
    const string role = "class Other { var x: int; constructor() { this.x = 0; } }\nstereotype S { var none; }\n";
    expect_ok(role + "spec class Other as S { }", "");
    expect_error(role + "spec class Other as S {\nvar x: int; }", "",
                 "s.spec.dorothy:4:1: error[stereotype.property]: Other cannot have the property 'x'");
    expect_error("stereotype S { var none; var x: int; }", "", "'var none' cannot be used together with a property");
    expect_error("stereotype S { var none; var none; }", "", "can only be written once");
    // `none` is still a name.
    expect_ok("class N { var none: int; constructor() { this.none = 0; } } stereotype S { var none: int; } spec class N as S { }", "");
    expect_error(kData + "spec class Other { var none; }", "", "expected ':'");
}

TEST(SpecTest, StereotypeMethods) {
    const string role = kData + "stereotype S { func area() -> int; } spec class Other as S { }";
    expect_ok(role, "impl Other { func area() -> int { return 1; } func more() { } }");
    expect_ok(role, "impl Shape for Other { func area() -> int { return 1; } }"); // the method of a trait counts
    expect_error(role, "", "unimplemented: Other: func area() -> int (stereotype S)");
    expect_error(role, "impl Other { func area(n: int) -> int { return n; } }",
                 "error[spec.signature]: 'func area() -> int' of stereotype S at ");
    expect_error("stereotype S { func f() { } }", "", "expected ';'; a stereotype only gives the signature");
    expect_error("stereotype S { func f(); func f(); }", "", "error[spec.duplicate]");
    expect_error("stereotype S { requires 1; }", "", "'requires' cannot be used here");
    expect_error("stereotype S { invariant 1; }", "", "'invariant' cannot be used here");
}

TEST(SpecTest, UsedOnlyBy) {
    const string role = kData + "stereotype Store { used only by {\nService\nmain\n} }\n"
                        "stereotype Service { }\nspec class Account as Store { var balance: int; }\n";
    const string with_boot = kData + "stereotype Store { used only by {\nboot\nmain\n} } spec class Account as Store { var balance: int; }";
    const string service = "impl Other { func f() -> int { let a = Account(1); return a.balance; } }";
    expect_ok(role + "spec class Other as Service { }", service);
    expect_error(role + "spec class Other { }", service,
                 "error[used.violation]: Other.f uses 'Account', but is not in 'used only by' of stereotype Store at ");
    // Another type of the same stereotype is not an exception, but the type itself is.
    expect_error(role + "spec class Other as Store { }", service, "error[used.violation]");
    expect_ok(role, "impl Account { func copy() -> Account { return Account(this.balance); } }");
    expect_ok(with_boot, "func boot() -> Account { return Account(1); } func main() -> int { return boot().balance; }");
    expect_error(role, "func other(a: Account) { }", "other uses 'Account'");
    expect_error(with_boot, "func boot() -> Account { return Account(1); } func other() -> int { return boot().balance; }",
                 "other uses 'Account'"); // the type is inferred
    expect_error(role, "class Holder { var a: Account; constructor(a: Account) { this.a = a; } }", "Holder.constructor uses 'Account'");
    // Neither an example nor a use through a trait counts.
    expect_ok(role, "example \"e\" { expect Account(1).balance == 1; }");
    expect_ok(role, "impl Shape for Account { func area() -> int { return 1; } } func f(s: any Shape) -> int { return s.area(); }");
    // Both sides must allow it.
    expect_error(role + "spec class Other as Service { uses only none; }", service, "error[uses.violation]");

    for (string name : {"Missing", "Shape", "puts"})
        expect_error(kData + "stereotype S { used only by " + name + "; }", "import \"stdio.h\"; func g() { puts(\"\"); }",
                     "error[constraint.unknown]: '" + name + "' is not a class, struct, function or stereotype");
    expect_error("stereotype S { used only by none; }", "", "'none' cannot be used here");
    expect_error("stereotype S { used only by { } }", "", "expected a name");
    expect_error("stereotype S { used only A; }", "", "expected 'by' after 'used only'");
    expect_error("stereotype S { used by A; }", "", "expected 'only' after 'used'");
    expect_error("stereotype S { used only by A; used only by B; }", "", "can only be written once");
    expect_error(kData + "spec class Other { used only by Account; }", "", "'used' cannot be used here");
}

namespace {
// A program with settings. `.git` keeps the search for them inside the folder.
struct Project {
    std::filesystem::path root = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()) / scratch().filename();
    Project() {
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "app" / ".git");
    }
    ~Project() { std::filesystem::remove_all(root); }
    void write(const string &path, const string &text) const {
        std::filesystem::create_directories((root / path).parent_path());
        std::ofstream(root / path) << text;
    }
    void settings(const string &text) const { write("app/.dorothy/settings.json", text); }
    void require(const string &kinds) const { settings("{\"architecture\": {\"requireStereotype\": {" + kinds + "}}}"); }

    // What a build reports. `dorothy check`, with and without --json, must report the same.
    string error() const {
        string file = (root / "app/main.dorothy").string(), message;
        Parser parser;
        vector<Diagnostic> found;
        try {
            parser.parse_file(file);
        } catch (const SpecError &e) {
            message = e.what();
            found = e.diagnostics;
        } catch (const std::exception &e) {
            message = e.what();
            found = Diagnostic::parse(message);
        }
        string text, json;
        for (auto &d : found) {
            text += d.text() + "\n";
            json += d.json() + "\n";
        }
        for (bool as_json : {false, true}) {
            CheckOptions options;
            options.json = as_json;
            std::ostringstream out, err;
            EXPECT_EQ(run_check(file, options, out, err), found.empty() ? 0 : 1);
            const string shown = out.str(); // the lines about Z3 and the summary of the contracts are no findings
            EXPECT_EQ(shown.substr(0, std::min(shown.find("{\"code\":\"contract.z3\""), shown.find("{\"code\":\"contract.summary\""))), as_json ? json : text);
        }
        return message;
    }
};
bool contains(const string &text, const string &part) { return text.find(part) != string::npos; }
} // namespace

TEST(SpecTest, RequiredStereotypes) {
    Project project;
    project.write("app/main.dorothy", "import \"s.spec.dorothy\";\nclass Enemy { } struct Position { } class Player { } func main() { return 0; }\n");
    project.write("app/s.spec.dorothy",
                  "stereotype State { writes none; }\nspec class Player as State { }\nspec class Enemy { }\nspec struct Position { }\n");
    const string enemy = "s.spec.dorothy:3:1: error[stereotype.required]: class Enemy requires a stereotype\n  required by ";
    const string position = "s.spec.dorothy:4:1: error[stereotype.required]: struct Position requires a stereotype\n  required by ";
    EXPECT_EQ(project.error(), ""); // no settings

    for (string text : {"{}", "{\"lint\": [1]}", "{\"architecture\": {}}", "{\"architecture\": {\"requireStereotype\": {}}}"}) {
        project.settings(text);
        EXPECT_EQ(project.error(), "") << text;
    }
    project.require("\"class\": false, \"struct\": false");
    EXPECT_EQ(project.error(), "");
    project.require("\"class\": true");
    string error = project.error();
    EXPECT_TRUE(contains(error, enemy)) << error;
    EXPECT_TRUE(contains(error, "settings.json (architecture.requireStereotype.class)")) << error;
    EXPECT_FALSE(contains(error, "Position") || contains(error, "Player")) << error;
    project.require("\"class\": false, \"struct\": true");
    error = project.error();
    EXPECT_TRUE(contains(error, position)) << error;
    EXPECT_FALSE(contains(error, "Enemy")) << error;
    project.require("\"class\": true, \"struct\": true");
    error = project.error();
    EXPECT_TRUE(contains(error, enemy) && contains(error, position)) << error;

    // The other rules stay: an unknown stereotype and a missing spec.
    project.write("app/s.spec.dorothy", "stereotype State { writes none; }\nspec class Player as Stat { }\nspec struct Position as State { }\n");
    error = project.error();
    EXPECT_TRUE(contains(error, "error[stereotype.unknown]: 'Stat'")) << error;
    EXPECT_TRUE(contains(error, "error[spec.required]: class Enemy")) << error;
    EXPECT_FALSE(contains(error, "stereotype.required")) << error;
    project.write("app/s.spec.dorothy", "stereotype State { }\nspec class Player as State { }\nspec class Enemy as State { }\n"
                                        "spec struct Position as State { }\n");
    EXPECT_EQ(project.error(), "");
}

TEST(SpecTest, RequiredStereotypeIsReportedAsJson) {
    Project project;
    project.write("app/main.dorothy", "import \"s.spec.dorothy\";\nclass Enemy { }\n");
    project.write("app/s.spec.dorothy", "spec class Enemy { }");
    project.require("\"class\": true");
    std::ostringstream out, err;
    CheckOptions options;
    options.json = true;
    EXPECT_EQ(run_check((project.root / "app/main.dorothy").string(), options, out, err), 1);
    for (string part : {"{\"code\":\"stereotype.required\",\"severity\":\"error\",\"target\":\"Enemy\"", "s.spec.dorothy:1:1\"",
                        "\"related\":[", "settings.json:1:50\"]"})
        EXPECT_TRUE(contains(out.str(), part)) << part << " got: " << out.str();
}

// A file follows the settings nearest to it, wherever the program is started and
// whatever imports it.
TEST(SpecTest, LibrariesFollowTheirOwnSettings) {
    Project project;
    project.write("app/main.dorothy", "import \"../lib/lib.dorothy\";\nimport \"vendor/v.dorothy\";\n");
    project.write("lib/.git/HEAD", "");
    project.write("lib/lib.dorothy", "import \"lib.spec.dorothy\"; class Lib { } struct LibValue { }");
    project.write("lib/lib.spec.dorothy", "spec class Lib { } spec struct LibValue { }");
    project.write("app/vendor/v.dorothy", "import \"v.spec.dorothy\"; class Vendored { }");
    project.write("app/vendor/v.spec.dorothy", "spec class Vendored { }");
    project.require("\"class\": true");
    auto before = std::filesystem::current_path();
    for (auto directory : {before, project.root, project.root / "app", project.root / "lib"}) {
        std::filesystem::current_path(directory);
        string error = project.error();
        EXPECT_TRUE(contains(error, "class Vendored requires")) << directory << error;
        EXPECT_FALSE(contains(error, "class Lib ") || contains(error, "LibValue")) << directory << error;
    }
    std::filesystem::current_path(before);
    project.write("app/vendor/.dorothy/settings.json", "{}");
    EXPECT_EQ(project.error(), "");
    project.write("lib/.dorothy/settings.json", "{\"architecture\": {\"requireStereotype\": {\"struct\": true}}}");
    string error = project.error();
    EXPECT_TRUE(contains(error, "struct LibValue requires")) << error;
    EXPECT_FALSE(contains(error, "class Lib ")) << error;
}

TEST(SpecTest, MistakesInTheSettings) {
    Project project;
    project.write("app/main.dorothy", "func main() { return 0; }\n"); // nothing depends on the settings
    const vector<std::pair<string, string>> cases = {
        {"{\n  \"architecture\": {\n", "settings.json:3:1: error[settings.syntax]: expected a key in double quotes, but the file ends"},
        {"[]", "settings.json:1:1: error[settings.value]: the settings must be an object"},
        {"{\"architecture\": 1}", "settings.json:1:18: error[settings.value]: 'architecture' must be an object, not a number"},
        {"{\"architecture\": {\"requireStereotype\": true}}", "'architecture.requireStereotype' must be an object, not true"},
        {"{\"architecture\": {\"requireStereotype\": {\"class\": \"yes\"}}}",
         "'architecture.requireStereotype.class' must be true or false, not a string"},
        {"{\"architecture\": {\"requireStereotype\": {\"struct\": null}}}",
         "'architecture.requireStereotype.struct' must be true or false, not null"},
        {"{\"architecture\": {\"requireStereotype\": {\"clas\": true}}}", "has no key 'clas'; it can have 'class', 'struct'"},
        {"{\"architecture\": {\"requireStereotypes\": {}}}", "'architecture' has no key 'requireStereotypes'"},
    };
    for (auto &entry : cases) {
        project.settings(entry.first);
        string error = project.error();
        EXPECT_TRUE(contains(error, entry.second)) << entry.second << " got: " << error;
    }
}

// Several names are written in a block, one on each line.
TEST(SpecTest, ListsAreBlocksWithOneNamePerLine) {
    auto rejects = [](const string &list, const string &text) {
        expect_error(kData + "spec class Other { " + list + " }", "", text);
    };
    for (string list : {"uses only Account, puts;", "exposes only f, impl Shape;", "writes this.a, this.b;",
                        "uses only {\nAccount,\nputs\n}", "writes {\nthis.a,\n}"})
        rejects(list, "',' cannot be used here");
    rejects("uses only { Account puts }", "expected a new line");
    rejects("uses only {\nAccount;\nputs;\n}", "';' cannot be used here");
    rejects("uses only { }", "write 'none' to allow nothing");
    rejects("writes {\nnone\n}", "'none' cannot be used in a block");
    rejects("uses only {\nAccount\n} uses only puts;", "can only be written once");
    expect_ok(kData + "spec class Account { exposes only { withdraw } }", kImpl);
}

// Every class, struct and function needs a spec, in all files. `main`, traits
// and C functions do not.
TEST(SpecTest, EverythingNeedsASpec) {
    auto dir = scratch();
    std::filesystem::create_directories(dir);
    auto error_of = [&](const string &spec, const string &code) -> string {
        std::ofstream(dir / "a.spec.dorothy") << spec;
        std::ofstream(dir / "other.dorothy") << "class Other { } func other() -> int { return 1; }\n";
        std::ofstream(dir / "a.dorothy") << code;
        Parser parser;
        try {
            parser.parse_file((dir / "a.dorothy").string());
        } catch (const std::exception &e) {
            return e.what();
        }
        return "";
    };
    const string code = "import \"other.dorothy\"; import \"stdio.h\";\n"
                        "class A { } struct S { var x: int; constructor() { this.x = 0; } } trait T { func t(); }\n"
                        "func f() -> int { return 0; } func main() { puts(\"\"); return 0; }\n";
    string missing = error_of("", code); // also without importing a .spec.dorothy file
    for (string text : {"a.dorothy:2:7: error[spec.required]: class A has no spec", "struct S has no spec",
                        "function f has no spec", "class Other has no spec", "function other has no spec"})
        EXPECT_NE(missing.find(text), string::npos) << text << " got: " << missing;
    for (string text : {"main has", "T has", "puts has"})
        EXPECT_EQ(missing.find(text), string::npos) << text << " got: " << missing;
    const string import = "import \"a.spec.dorothy\"; ", specs = "spec class A { } spec struct S { } spec func f() -> int; ";
    string others = error_of(specs, import + code);
    EXPECT_NE(others.find("class Other has no spec"), string::npos) << others;
    EXPECT_EQ(others.find("class A"), string::npos) << others;
    EXPECT_EQ(error_of(specs + "spec class Other { } spec func other() -> int;", import + code), "");
    EXPECT_EQ(error_of("", "func main() { return 0; }"), "");
    std::filesystem::remove_all(dir);
}

// The examples show code that compiles, so they have a spec too.
TEST(SpecTest, ExamplesHaveSpecs) {
    for (auto &entry : std::filesystem::recursive_directory_iterator("example")) {
        string file = entry.path().generic_string();
        if (entry.path().extension() != ".dorothy" || entry.path().stem().extension() == ".spec") continue;
        Parser parser;
        EXPECT_NO_THROW(parser.parse_file(file)) << file;
    }
}

// Every class and function of the frameworks has a spec, and its contracts are proved.
TEST(SpecTest, FrameworksFollowTheirDesigns) {
    for (string module : {"glinda/audio", "glinda/raster", "glinda/region", "munchkin/check", "munchkin/screen"}) {
        Parser parser;
        EXPECT_NO_THROW(parser.parse_file("frameworks/" + module + ".dorothy")) << module;
        for (auto &warning : parser.getWarnings()) EXPECT_EQ(warning, "") << module;
    }
}

// Games refer to these properties of the frameworks, so the specs must list them.
TEST(SpecTest, FrameworksShowWhatGamesUse) {
    EXPECT_EQ(plain_error(R"(
import "frameworks/glinda/audio.dorothy";
import "frameworks/glinda/raster.dorothy";
import "frameworks/glinda/region.dorothy";
import "frameworks/munchkin/check.dorothy";
import "frameworks/munchkin/screen.dorothy";
func raster(r: GlindaRaster) {
    let math: GlindaMath = r.math; let width: int = r.width; let height: int = r.height;
    let pixels: pointer = r.pixels; let depth: pointer = r.depth; let beam: pointer = r.beam;
    let camX: double = r.camX; let camY: double = r.camY; let camZ: double = r.camZ;
    let cy: double = r.cy; let sy: double = r.sy; let cp: double = r.cp; let sp: double = r.sp;
    let focal: double = r.focal; let near: double = r.near;
}
func model(m: GlindaModel) {
    let math: GlindaMath = m.math; let points: GlindaBuffer = m.points;
    let materials: Array<GlindaMaterial> = m.materials;
    let flipZ: int = m.flipZ; let tones: Array<double> = m.tones;
}
func audio(a: GlindaAudio) {
    let rate: int = a.rate; let samples: Array<pointer> = a.samples; let bus: pointer = a.bus;
}
func region(r: GlindaRegionMap) { let math: GlindaMath = r.math; }
func text(t: GlindaText) {
    let words: Array<string> = t.words; let keys: Array<int> = t.keys; let textures: Array<pointer> = t.textures;
}
func checker(c: MunchkinScriptChecker) {
    let names: Array<string> = c.names; let event: string = c.event;
    let paramNames: Array<string> = c.paramNames; let paramTypes: Array<string> = c.paramTypes;
    let setOwners: Array<string> = c.setOwners; let setKeys: Array<string> = c.setKeys;
    let setLines: Array<int> = c.setLines;
}
func runtime(r: MunchkinRuntime) {
    let cmdNames: Array<string> = r.cmdNames; let scriptCmdNames: Array<string> = r.scriptCmdNames;
    let handlers: Array<any MunchkinCommand> = r.scriptCmdHandlers; let pending: string = r.pendingScript;
}
func command(c: CommandContext) { let i: int = c.stateInt; let f: double = c.stateFloat; }
func program(p: MunchkinProgramImage) { let codeLine: Array<int> = p.codeLine; }
func value(v: MunchkinValue) { let intVal: int = v.intVal; }
func main() -> int { return 0; }
)"), "");
}
