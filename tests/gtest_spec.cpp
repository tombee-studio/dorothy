#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/cpu.hpp"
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
    map<string, int> vars, functions;
    vector<Code> codes;
    for (auto function : program) function->compile(codes, vars, functions, 4);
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
    EXPECT_NE(plain_error("class A { } spec A { }").find("error[spec.location]"), string::npos);
    EXPECT_NE(plain_error("stereotype S { }").find("error[spec.location]"), string::npos);
    expect_error("func f() { return 0; }", "", "error[spec.implementation]");
    expect_error("class A { } impl A { }", "", "error[spec.implementation]");
    EXPECT_EQ(plain_error("func f(spec: int, example: int, only: int) -> int { let uses: int = spec; return uses + only; }"), "");
}

TEST(SpecTest, SignaturesAndMissingImplementations) {
    expect_ok(kData + "spec Account { constructor(i: int) { } func withdraw(n: int) -> int; func note(); }\n"
                      "spec func go(a: Account) -> int;",
              kImpl + "func go(x: Account) -> int { return 1; }");
    auto missing = compile(kData + "spec Account { exposes only {\nwithdraw\nimpl Shape\n} func withdraw(n: int) -> int; }\n"
                                   "spec Ghost { }\nspec func go();\nspec impl Shape for Other { }", "").error;
    for (string text : {"unimplemented: Account: func withdraw(n: int) -> int", "unimplemented: impl Shape for Account",
                        "unimplemented: type Ghost", "unimplemented: func go() -> long", "unimplemented: impl Shape for Other"})
        EXPECT_NE(missing.find(text), string::npos) << text << " got: " << missing;
    EXPECT_NE(missing.find("s.spec.dorothy:9:1: "), string::npos) << missing;
    expect_error(kData + "spec Account { func withdraw(n: long) -> int; }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec Account { constructor() { } }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec trait Shape { func area() -> string { } }", kImpl, "error[spec.signature]");
    expect_error(kData + "spec Account { } spec Account { }", kImpl, "error[spec.duplicate]");
    expect_error(kData + "spec Other { func area() -> int; }", "impl Shape for Other { func area() -> int { return 1; } }",
                 "error[spec.trait_method]");
}

TEST(SpecTest, UsesOnly) {
    const string code = "import \"stdio.h\"; func helper() { return 0; }\n"
                        "impl Other { func f(a: Account) -> int { let i = a.balance; helper(); puts(\"\"); return i; } }";
    expect_ok(kData + "spec Other { uses only {\nAccount\nhelper\nputs\n} }", code);
    expect_error(kData + "spec Other { uses only {\nhelper\nputs\n} }", code, "Other.f uses 'Account'");
    expect_error(kData + "spec Other { uses only {\nAccount\nputs\n} }", code, "Other.f uses 'helper'");
    expect_error(kData + "spec Other { uses only {\nAccount\nhelper\n} }", code, "error[uses.violation]: Other.f uses 'puts'");
    // Inferred types count, and a stereotype stands for the types that have it.
    const string inferred = "func make() -> Account { return Account(1); } impl Other { func f() -> int { let a = make(); return a.balance; } }";
    expect_error(kData + "spec Other { uses only make; }", inferred, "Other.f uses 'Account'");
    expect_ok(kData + "stereotype D { uses only {\nD\nmake\nPoint\n} } spec Account as D { } spec Other as D { }",
              "func make() -> int { return 1; } impl Other { func f(a: Account) -> int { return a.balance; } }");
}

TEST(SpecTest, UsesWarnings) {
    auto result = compile(kData + "spec Other { uses only {\nAccount\nfopen\n} }", "import \"stdio.h\";");
    EXPECT_EQ(result.error, "");
    EXPECT_EQ(result.warnings.size(), 2u);
    expect_error(kData + "spec Other { uses only Acount; }", "", "error[constraint.unknown]");
    expect_error(kData + "spec func go() { uses only none; }", "func go() { let o = Other(); return 0; }", "go uses 'Other'");
}

TEST(SpecTest, Writes) {
    const string outside = "func poke(a: Account) { a.balance = 1; return 0; }";
    expect_ok(kData, outside);
    expect_error(kData + "spec Account { }", outside, "error[writes.violation]: poke writes Account.balance");
    expect_ok(kData + "spec Account { } spec func poke(a: Account) { writes Account.balance; }", outside);
    expect_error(kData + "spec Account { }", "func f(a: Account) { a.log.push(1); return 0; }", "f writes Account.log");
    expect_error(kData + "spec Account { }", "func f(a: Account) { a.log[0] = 1; return 0; }", "f writes Account.log");
    expect_error(kData + "spec Account { }", "func f(a: Account) { a.pos.x = 1; return 0; }", "f writes Account.pos");
    expect_ok(kData + "spec Account { }", "impl Account { func f() { this.pos.x = 1; } }");
    expect_error(kData + "spec Other { }", "impl Other { " + outside + " }", "Other.poke writes Account.balance");
    // Methods: calls on `this` count.
    expect_ok(kData + "spec Account { func withdraw(n: int) -> int { writes {\nthis.balance\nthis.log\n} } }", kImpl);
    expect_error(kData + "spec Account { func withdraw(n: int) -> int { writes this.balance; } }", kImpl,
                 "Account.note (called by withdraw) writes this.log");
    expect_error(kData + "spec Account { func withdraw(n: int) -> int { writes none; } }", kImpl, "writes this.balance");
    expect_error(kData + "spec Account { func withdraw(n: int) -> int { writes this.balanse; } }", kImpl, "error[constraint.unknown]");
}

TEST(SpecTest, ExposesOnly) {
    const string user = "func f(a: Account) { a.withdraw(1); return 0; }";
    expect_ok(kData + "spec Account { exposes only withdraw; }", kImpl + user);
    expect_error(kData + "spec Account { exposes only note; }", kImpl + user, "error[exposes.call]: f calls Account.withdraw");
    const string shape = "impl Shape for Account { func area() -> int { return 1; } }";
    expect_error(kData + "spec Account { exposes only none; }", shape, "error[exposes.trait]");
    expect_ok(kData + "spec Account { exposes only impl Shape; }", shape + "func f(s: any Shape) { return s.area(); }");
}

TEST(SpecTest, Stereotypes) {
    const string shape = "impl Shape for Other { func area() -> int { return 1; } }";
    expect_ok(kData + "stereotype S { exposes only impl Shape; } spec Other as S { }", shape);
    expect_error(kData + "stereotype S { exposes only impl Shape; } spec Other as S { }", "", "unimplemented: impl Shape for Other");
    expect_error(kData + "spec Other as Missing { }", "", "error[stereotype.unknown]");
    expect_error(kData + "stereotype Other { }", "", "redefinition of type");
    // Both must allow it: a stereotype is an upper bound, and does not grant a write.
    const string poke = "impl Other { func f(a: Account) { a.balance = 1; } }";
    expect_error(kData + "stereotype S { writes Account.balance; } spec Other as S { }", poke, "error[writes.violation]");
    expect_error(kData + "stereotype S { writes Account.log; } spec Other as S { writes Account.balance; }", poke,
                 "which stereotype S does not allow");
    expect_ok(kData + "stereotype S { writes Account.balance; } spec Other as S { writes Account.balance; }", poke);
    expect_error(kData + "stereotype S { uses only none; } spec Other as S { uses only Account; writes Account.balance; }", poke,
                 "Other.f uses 'Account'");
}

// Several names are written in a block, one on each line.
TEST(SpecTest, ListsAreBlocksWithOneNamePerLine) {
    auto rejects = [](const string &list, const string &text) {
        expect_error(kData + "spec Other { " + list + " }", "", text);
    };
    for (string list : {"uses only Account, puts;", "exposes only f, impl Shape;", "writes this.a, this.b;",
                        "uses only {\nAccount,\nputs\n}", "writes {\nthis.a,\n}"})
        rejects(list, "',' cannot be used here");
    rejects("uses only { Account puts }", "expected a new line");
    rejects("uses only {\nAccount;\nputs;\n}", "';' cannot be used here");
    rejects("uses only { }", "write 'none' to allow nothing");
    rejects("writes {\nnone\n}", "'none' cannot be used in a block");
    rejects("uses only {\nAccount\n} uses only puts;", "can only be written once");
    expect_ok(kData + "spec Account { exposes only { withdraw } }", kImpl);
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
    const string import = "import \"a.spec.dorothy\"; ", specs = "spec A { } spec S { } spec func f() -> int; ";
    string others = error_of(specs, import + code);
    EXPECT_NE(others.find("class Other has no spec"), string::npos) << others;
    EXPECT_EQ(others.find("class A"), string::npos) << others;
    EXPECT_EQ(error_of(specs + "spec Other { } spec func other() -> int;", import + code), "");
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
