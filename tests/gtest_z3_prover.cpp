/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The tests that need Z3 are skipped when there is none, unless DOROTHY_TEST_Z3 is
// the version that there has to be. See tests/gtest_z3.cpp.
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include "../include/check.hpp"
#include "../include/linear_prover.hpp"
#include "../include/settings.hpp"
#include "../include/z3_prover.hpp"

using namespace proof;
using linear::atom;
using linear::combine;
using linear::number;

namespace {
struct Z3Off { // also when there is one
    string before;
    bool had = false;
    Z3Off() {
        if (auto old = getenv("DOROTHY_Z3")) { had = true; before = old; }
        setenv("DOROTHY_Z3", "off", 1);
    }
    ~Z3Off() { if (had) setenv("DOROTHY_Z3", before.c_str(), 1); else unsetenv("DOROTHY_Z3"); }
};

struct Checked { int code; string out, err; };
Checked check(const string &spec, const string &code, bool json = false) {
    auto info = ::testing::UnitTest::GetInstance()->current_test_info();
    auto dir = std::filesystem::temp_directory_path() / (string("dorothy_z3_prover_") + info->name());
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "s.spec.dorothy") << spec;
    std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\"; import \"stdlib.h\";\n" << code << " func main() { return 0; }";
    CheckOptions options;
    options.json = json;
    std::ostringstream out, err;
    int status = run_check((dir / "main.dorothy").string(), options, out, err);
    std::filesystem::remove_all(dir);
    return {status, out.str(), err.str()};
}
bool contains(const string &text, const string &part) { return text.find(part) != string::npos; }

// Fractions satisfy such conditions, so the built-in prover cannot tell whether integers do.
string outside(const string &low) {
    return "!(11 * x + 13 * y >= 27 && 11 * x + 13 * y <= 45 && 7 * x - 9 * y >= " + low + " && 7 * x - 9 * y <= 4)";
}
const string kNone = outside("-10"), kOne = outside("-11"); // the one is x = 1, y = 2
string ensures(const string &clause) { return "spec func f(x: int, y: int) -> int { ensures " + clause + "; }"; }
const string kF = "func f(x: int, y: int) -> int { return 0; }";

const vector<Atom> kAtoms(4, Atom{"", kNoLow, kNoHigh});
Lin sum(long long constant, std::initializer_list<long long> factors) {
    Lin l = number(constant);
    int id = 0;
    for (auto factor : factors) { if (factor) l.terms[id] = factor; ++id; }
    return l;
}

Wide exact(const Lin &l, const Model &model) { // without a limit
    Wide value = l.constant;
    for (auto &term : l.terms) value += (Wide)term.second * model.at(term.first);
    return value;
}

class Z3ProverTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto solver = z3::find();
        const char *needed = getenv("DOROTHY_TEST_Z3");
        if (needed && *needed) {
            ASSERT_EQ(solver.version, needed) << solver.text();
        }
        if (!solver.ready()) GTEST_SKIP() << solver.text();
    }
};
} // namespace

// ===== Programs =====

TEST(Z3ProverOffTest, LeavesTheResultsAsTheyAre) {
    Z3Off off;
    for (auto &clause : {kNone, kOne}) {
        auto result = check(ensures(clause), kF);
        EXPECT_EQ(result.code, 0);
        EXPECT_TRUE(contains(result.out, "warning[contract.unproved]")) << result.out;
        EXPECT_TRUE(contains(result.out, "because the condition is too complex")) << result.out;
        EXPECT_TRUE(contains(result.err, "\nZ3 is turned off by DOROTHY_Z3; the built-in prover left 1 condition open\n")) << result.err;
    }
    EXPECT_TRUE(contains(check(ensures("result == 0"), kF).err, "\nZ3 is turned off by DOROTHY_Z3\n"));
    EXPECT_FALSE(contains(check("", "func {").err, "Z3"));
}

TEST(Z3ProverOffTest, LeavesSomeProductsToRunTime) {
    Z3Off off;
    auto result = check("spec func f(x: int, y: int) -> long { ensures result != 49; }", "func f(x: int, y: int) -> long { return x * x; }");
    EXPECT_EQ(result.code, 0);
    EXPECT_TRUE(contains(result.out, "warning[contract.unproved]")) << result.out;
    EXPECT_TRUE(contains(result.out, "because it multiplies two values that are not constant")) << result.out;
}

TEST_F(Z3ProverTest, ProvesMore) {
    auto result = check(ensures(kNone), kF);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(contains(result.err, "contracts: 1 proved, 0 unproved, ")) << result.err;
    EXPECT_TRUE(contains(result.err, ") settled 1 of 1 condition that the built-in prover left open\n")) << result.err;
    EXPECT_TRUE(contains(check(ensures("result == 0"), kF).err, ") was not needed\n"));
}

// Whether a path can be taken is a question for Z3 as well.
const string kPath = "func f(x: int, y: int) -> int { if (!" ;
TEST_F(Z3ProverTest, FindsPathsThatAreImpossible) {
    EXPECT_EQ(check(ensures("result == 0"), kPath + kNone + ") return 1; return 0; }").out, "");
    auto one = check(ensures("result == 0"), kPath + kOne + ") return 1; return 0; }");
    EXPECT_TRUE(contains(one.out, "error[contract.ensures]: 'result == 0' in f does not hold when result = 1")) << one.out;
}
TEST(Z3ProverOffTest, LeavesPathsThatMayBeImpossibleToRunTime) {
    Z3Off off;
    for (auto &path : {kNone, kOne}) {
        auto result = check(ensures("result == 0"), kPath + path + ") return 1; return 0; }");
        EXPECT_EQ(result.code, 0);
        EXPECT_TRUE(contains(result.out, "warning[contract.unproved]")) << result.out;
        EXPECT_TRUE(contains(result.out, "because the condition is too complex")) << result.out;
    }
}

// What the built-in prover cannot tell about products.
TEST_F(Z3ProverTest, MultipliesValues) {
    EXPECT_EQ(check("spec func f(x: int, y: int) -> long { requires x > -1000 && x < 1000 && y > -1000 && y < 1000; ensures x * x + y * y >= 2 * (x * y); }",
                    "func f(x: int, y: int) -> long { return 0; }").out, "");
    auto index = check("spec func g(x: int, y: int, w: int, h: int) -> long { requires x >= 0 && x < w && y >= 0 && y < h; ensures result >= 0 && result < w * h; }",
                       "func g(x: int, y: int, w: int, h: int) -> long { return y * w + x; }");
    EXPECT_EQ(index.out, "");
    auto wrong = check("spec func f(x: int, y: int) -> long { ensures result != 49; }", "func f(x: int, y: int) -> long { return x * x; }");
    EXPECT_TRUE(contains(wrong.out, "error[contract.ensures]: 'result != 49' in f does not hold when result = 49")) << wrong.out;
    const string sum = "spec func f(n: int, s: long) -> long { requires n >= 0 && n < 1000 && s > 0 && s < 1000000 && s * 2 == n * (n + 1); ensures result * 2 == (n + 1) * (n + 2); }";
    EXPECT_EQ(check(sum, "func f(n: int, s: long) -> long { return s + n + 1; }").out, "");
    auto large = check("spec func f(x: long, y: long) -> long { requires x > 4000000000 && y == x + 1; ensures result == x * y; }",
                       "func f(x: long, y: long) -> long { return x * y; }");
    EXPECT_TRUE(contains(large.out, "[overflow.range]: 'x * y' in f does not fit in long when x = ")) << large.out;
}

TEST_F(Z3ProverTest, ShowsTheCounterexampleWithTheNamesOfVariables) {
    auto result = check(ensures(kOne), kF);
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(contains(result.out, "error[contract.ensures]")) << result.out;
    EXPECT_TRUE(contains(result.out, "does not hold when x = 1, y = 2")) << result.out;
}

// What Z3 finds for values that are not known does not show that the program is wrong.
TEST_F(Z3ProverTest, ACounterexampleWithUnknownValuesIsNoViolation) {
    const string g = "func g(x: int, y: int) -> int { return 0; } func f(s: string, t: string) -> int "
                     "{ let x: int = atoi(s); let y: int = atoi(t); return g(x, y); }";
    const string spec = "; } spec func f(s: string, t: string) -> int { ensures result == 0; }";
    auto open = check("spec func g(x: int, y: int) -> int { requires " + kOne + spec, g);
    EXPECT_EQ(open.code, 0) << open.out;
    EXPECT_TRUE(contains(open.out, "warning[contract.unproved]")) << open.out;
    EXPECT_TRUE(contains(open.out, "because it depends on the C function 'atoi'")) << open.out;
    EXPECT_TRUE(contains(open.err, " settled 1 of 1 condition")) << open.err;
    // But nothing can be wrong when there is no counterexample at all.
    EXPECT_EQ(check("spec func g(x: int, y: int) -> int { requires " + kNone + spec, g).out, "");
}

TEST(Z3ProverOffTest, AddsALineToTheJson) {
    Z3Off off;
    auto result = check(ensures(kNone), kF, true);
    EXPECT_EQ(result.err, "");
    size_t start = result.out.find("{\"code\":\"contract.z3\""), end = result.out.find('\n', start);
    ASSERT_NE(start, string::npos) << result.out;
    EXPECT_EQ(result.out.find("{\"code\":\"contract.summary\""), end + 1) << "the summary is still the last line";
    auto line = parse_json(result.out.substr(start, end - start), "line.json");
    auto z3 = line.get("z3", JsonValue::OBJECT, "z3");
    ASSERT_TRUE(z3);
    EXPECT_EQ(z3->get("state", JsonValue::STRING, "state")->text, "off");
    EXPECT_EQ(z3->get("open", JsonValue::NUMBER, "open")->number, 1);
}

// ===== Conditions =====

TEST(Z3ProverOffTest, WritesConditions) {
    const vector<Atom> atoms = {{"", kNoLow, kNoHigh}, {"", kNoLow, kNoHigh}, {"", -5, kNoHigh, LLONG_MIN, 7}};
    Facts known;
    known.le = {combine(atom(0), atom(2), -3)};
    known.ne = {atom(1)}; // has nothing to do with the question
    Condition c(atoms, known);
    c.range = Range{atom(2), LLONG_MIN, 10};
    std::set<int> ids;
    EXPECT_EQ(to_smt(c, ids),
              "(declare-const a0 Int)\n"
              "(assert (>= a0 (- 9223372036854775808)))\n(assert (<= a0 9223372036854775807))\n"
              "(declare-const a1 Int)\n(assert (<= a1 7))\n"
              "(assert (<= (+ 0 (* 1 a0) (* (- 3) a1)) 0))\n(assert (<= (+ (- 5) (* (- 1) a1)) 0))\n"
              "(assert (or (< (+ 0 (* 1 a1)) (- 9223372036854775808)) (> (+ 0 (* 1 a1)) 10)))\n");
    EXPECT_EQ(ids, (std::set<int>{0, 2}));
}

// The same value is written at many places, which may be that of the element.
namespace {
Facts many_elements(int count, vector<Atom> &atoms) {
    atoms.assign(count + 4, Atom{"", 1, INT_MAX});
    const int array = count, index = count + 1, before = count + 2, after = count + 3;
    Accesses accesses{{ElementAccess::READ, atom(array), atom(index), atom(before)}};
    for (int i = 0; i < count; ++i) accesses.push_back({ElementAccess::WRITE, atom(array), atom(i), atom(before)});
    accesses.push_back({ElementAccess::READ, atom(array), atom(index), atom(after)});
    Facts known;
    known.elements = std::make_shared<Accesses>(accesses);
    return known;
}
} // namespace

TEST(Z3ProverOffTest, WritesElements) {
    const vector<Atom> atoms(3, Atom{"", 0, 9});
    Facts known;
    known.elements = std::make_shared<Accesses>(Accesses{{ElementAccess::WRITE, number(1), atom(0), number(5)},
                                                         {ElementAccess::LOSE, atom(0), {}, {}},
                                                         {ElementAccess::READ, number(1), atom(1), atom(2)},
                                                         {ElementAccess::WRITE, number(1), atom(1), number(6)}}); // after the last read
    Condition c(atoms, known);
    c.against.ne.push_back(atom(2));
    std::set<int> ids;
    const string script = to_smt(c, ids), type = "(Array Int (Array Int Int))";
    EXPECT_TRUE(contains(script, "(declare-const m0 " + type + ")\n"
                                 "(define-fun m1 () " + type + " (store m0 1 (store (select m0 1) (+ 0 (* 1 a0)) 5)))\n"
                                 "(declare-const l2 (Array Int Int))\n(define-fun m2 () " + type + " (store m1 (+ 0 (* 1 a0)) l2))\n"
                                 "(assert (= (select (select m2 1) (+ 0 (* 1 a1))) (+ 0 (* 1 a2))))\n")) << script;
    EXPECT_FALSE(contains(script, "m3")) << script;
    EXPECT_EQ(ids, (std::set<int>{0, 1, 2}));
    c.against.ne = {atom(0)}; // nothing depends on what was read
    EXPECT_FALSE(contains(to_smt(c, ids), "m0"));
}

namespace {
// In the array 1, all elements from 0 up to but not including a0 were larger than 4. Then the
// one at a1 was changed to 9. a2 is what the one at a0 - 1 is now.
Facts large_elements(vector<Atom> &atoms) {
    atoms = {{"", 1, 99}, {"", 0, 99}, {"", kNoLow, kNoHigh}, {"", kNoLow, kNoHigh}, {"", kNoLow, kNoHigh}};
    auto fact = std::make_shared<Universal>();
    fact->first = 3;
    fact->bound = {3};
    fact->ranges = {{number(0), atom(0)}};
    fact->outer = {0};
    fact->never = {{{combine(number(0), atom(3), -1), combine(combine(atom(3), atom(0), -1), number(1), 1), combine(atom(4), number(4), -1)}, {},
                    {{ElementAccess::READ, number(1), atom(3), atom(4)}}}};
    Facts known;
    known.universals = {{fact, 0, true}};
    known.elements = std::make_shared<Accesses>(Accesses{{ElementAccess::WRITE, number(1), atom(1), number(9)},
                                                         {ElementAccess::READ, number(1), combine(atom(0), number(1), -1), atom(2)}});
    return known;
}
} // namespace

TEST(Z3ProverOffTest, WritesUniversalFacts) {
    vector<Atom> atoms;
    Facts known = large_elements(atoms);
    Condition c(atoms, known);
    c.against.le = {combine(atom(2), number(4), -1)};
    std::set<int> ids;
    const string script = to_smt(c, ids);
    const size_t at = script.find("(assert (forall ((b0 Int)) (not (and true"), change = script.find("(define-fun m1 ");
    EXPECT_NE(at, string::npos) << script;
    EXPECT_LT(at, change) << script; // it is about the elements before the change
    EXPECT_TRUE(contains(script, "(select (select m0 1) (+ 0 (* 1 b0)))")) << script;
    EXPECT_EQ(ids, (std::set<int>{0, 1, 2}));
    EXPECT_EQ(LinearProver().prove(c).kind, Verdict::PROVED);
    known.universals[0].usable = false;
    EXPECT_FALSE(contains(to_smt(c, ids), "forall"));
    EXPECT_EQ(LinearProver().prove(c).kind, Verdict::UNPROVED);
}

TEST_F(Z3ProverTest, UsesUniversalFacts) {
    vector<Atom> atoms;
    Facts known = large_elements(atoms);
    Z3Usage usage;
    Z3Prover prover(usage);
    Condition c(atoms, known);
    c.against.le = {combine(atom(2), number(4), -1)};
    EXPECT_EQ(prover.prove(c).kind, Verdict::PROVED);
    // There is an example, but it is not known whether the fact rules it out.
    c.against.le = {combine(atom(2), number(5), -1)};
    EXPECT_EQ(prover.prove(c).kind, Verdict::UNPROVED);
    known.universals[0].usable = false;
    EXPECT_EQ(prover.prove(c).kind, Verdict::UNPROVED);
    EXPECT_EQ(usage.violated, 0);
}

TEST_F(Z3ProverTest, ProvesMoreAboutElements) {
    for (int count : {3, 20}) {
        vector<Atom> atoms;
        const Facts known = many_elements(count, atoms);
        Condition c(atoms, known);
        c.against.ne.push_back(combine(atom(count + 2), atom(count + 3), -1));
        Z3Usage usage;
        EXPECT_EQ(LinearProver().prove(c).kind, count == 3 ? Verdict::PROVED : Verdict::UNPROVED);
        EXPECT_EQ(Z3Prover(usage).prove(c).kind, Verdict::PROVED);
        c.against.ne = {combine(atom(0), atom(count + 3), -1)};
        EXPECT_EQ(Z3Prover(usage).prove(c).kind, Verdict::VIOLATED);
    }
}

TEST_F(Z3ProverTest, MultipliesElements) {
    // X is written to the element at I, and R is read from the one at J.
    vector<Atom> atoms(6, Atom{"", kNoLow, kNoHigh});
    const int I = 0, J = 1, X = 2, R = 3, XX = 4, RR = 5;
    atoms[XX].factors = {X, X};
    atoms[RR].factors = {R, R};
    Facts known;
    known.elements = std::make_shared<Accesses>(Accesses{{ElementAccess::WRITE, number(1), atom(I), atom(X)}, {ElementAccess::READ, number(1), atom(J), atom(R)}});
    Condition c(atoms, known);
    c.against.ne = {combine(atom(XX), atom(RR), -1)};
    c.subject = {I, J};
    Z3Usage usage;
    auto wrong = Z3Prover(usage).prove(c);
    ASSERT_EQ(wrong.kind, Verdict::VIOLATED);
    EXPECT_NE(wrong.example.at(I), wrong.example.at(J));
    known.le = {combine(atom(I), atom(J), -1), combine(atom(J), atom(I), -1)};
    EXPECT_EQ(Z3Prover(usage).prove(c).kind, Verdict::PROVED);
    EXPECT_NE(LinearProver().prove(c).kind, Verdict::VIOLATED);
}

TEST_F(Z3ProverTest, CountsWithoutALimit) {
    const Facts none;
    Condition c(kAtoms, none);
    for (long long n : {1, -1}) { // the largest or smallest `long` does not fit
        c.range = Range{sum(n, {1}), LLONG_MIN, LLONG_MAX};
        Z3Usage usage;
        auto verdict = Z3Prover(usage).prove(c);
        ASSERT_EQ(verdict.kind, Verdict::VIOLATED);
        EXPECT_EQ(verdict.example.at(0), n > 0 ? LLONG_MAX : LLONG_MIN);
    }
    c.range = Range{sum(0, {1}), LLONG_MIN, LLONG_MAX};
    Z3Usage usage;
    EXPECT_EQ(Z3Prover(usage).prove(c).kind, Verdict::PROVED);
}

// Both provers agree where the built-in one has an answer, and each
// counterexample is one.
TEST_F(Z3ProverTest, AgreesWithTheBuiltInProver) {
    std::mt19937 random(197);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    std::map<int, int> answers;
    Z3Usage usage;
    const Z3Prover z3(usage);
    for (int i = 0; i < 150; ++i) {
        Facts known;
        auto any = [&] { return sum(pick(-40, 40), {pick(-9, 9), pick(-9, 9), pick(-9, 9)}); };
        if (i % 2) for (auto l : {sum(0, {1}), sum(0, {0, 1}), sum(0, {0, 0, 1})}) // each from -5 to 5
            for (int sign : {1, -1}) known.le.push_back(combine(number(-5), l, sign));
        for (int n = pick(1, 5); n > 0; --n) known.le.push_back(any());
        for (int n = pick(0, 2); n > 0; --n) known.ne.push_back(any());
        Condition c(kAtoms, known);
        c.subject = {0, 1, 2};
        if (i % 3 == 0) c.range = Range{any(), pick(-50, 0), pick(0, 50)};
        else c.against.le.push_back(any());
        const auto expected = LinearProver().prove(c), got = z3.prove(c);
        answers[got.kind]++;
        ASSERT_NE(got.kind, Verdict::UNPROVED);
        if (expected.kind != Verdict::UNPROVED) { ASSERT_EQ(got.kind, expected.kind) << i; }
        if (got.kind != Verdict::VIOLATED) continue;
        for (auto list : {&known.le, &c.against.le}) for (auto &l : *list) EXPECT_TRUE(exact(l, got.example) <= 0);
        for (auto &l : known.ne) EXPECT_TRUE(exact(l, got.example) != 0);
        if (c.range) {
            auto value = exact(c.range->e, got.example);
            EXPECT_TRUE(value < c.range->low || value > c.range->high);
        }
    }
    EXPECT_GT(answers[Verdict::PROVED], 20);
    EXPECT_GT(answers[Verdict::VIOLATED], 20);
}

TEST(Z3ProverOffTest, WritesProducts) {
    vector<Atom> atoms(3, Atom{"", kNoLow, kNoHigh});
    atoms[2].factors = {0, 0, 1};
    const Facts none;
    Condition c(atoms, none);
    c.against.le = {atom(2)};
    std::set<int> ids;
    const string limits = " (- 9223372036854775808)))\n(assert (<= ";
    EXPECT_EQ(to_smt(c, ids), "(declare-const a0 Int)\n(assert (>= a0" + limits + "a0 9223372036854775807))\n"
                              "(declare-const a1 Int)\n(assert (>= a1" + limits + "a1 9223372036854775807))\n"
                              "(define-fun a2 () Int (* a0 a0 a1))\n(assert (<= (+ 0 (* 1 a2)) 0))\n");
    EXPECT_EQ(ids, (std::set<int>{0, 1, 2}));
}

// ===== Limits =====

namespace {
// A question that is another one for each number.
Verdict ask(const Prover &prover, int number) {
    const Facts none;
    Condition c(kAtoms, none);
    c.against.le = {sum(number, {1})};
    return prover.prove(c);
}
} // namespace

TEST_F(Z3ProverTest, StopsAtTheLimit) {
    Z3Usage usage;
    usage.most_asked = 2;
    const Z3Prover prover(usage);
    EXPECT_EQ(ask(prover, 1).kind, Verdict::VIOLATED);
    EXPECT_EQ(ask(prover, 2).kind, Verdict::VIOLATED);
    EXPECT_EQ(ask(prover, 3).kind, Verdict::UNPROVED);
    EXPECT_EQ(ask(prover, 1).kind, Verdict::VIOLATED); // its answer is known
    EXPECT_EQ(usage.open, 3);
    EXPECT_EQ(usage.skipped, 1);
    EXPECT_TRUE(contains(usage.text(), " settled 2 of 3 conditions that the built-in prover left open; it was not asked about 1 because of the limits")) << usage.text();

    Z3Usage other;
    other.most_unknown = 0;
    EXPECT_EQ(ask(Z3Prover(other), 1).kind, Verdict::UNPROVED);
    EXPECT_EQ(other.skipped, 1);
}

TEST(Z3ProverOffTest, StopsWhenZ3DoesNotWork) {
    Z3Usage usage;
    usage.solver = z3::Solver();
    usage.solver->state = z3::Solver::READY;
    usage.solver->version = "4.16.0";
    usage.solver->path = "/nothing/here/z3";
    const Z3Prover prover(usage);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(ask(prover, i).kind, Verdict::UNPROVED);
    EXPECT_EQ(usage.unknown, 1);
    EXPECT_EQ(usage.skipped, 2);
    EXPECT_TRUE(contains(usage.text(), "; it was not asked about 2 because it stopped working")) << usage.text();
}

TEST(Z3ProverOffTest, ThePairAsksTheSecondOnlyWhenTheFirstCannotTell) {
    struct Fixed : Prover {
        Verdict verdict;
        mutable int asked = 0;
        Fixed(Verdict::Kind kind, const string &reason) { verdict.kind = kind; verdict.reason = reason; }
        Verdict prove(const Condition &) const override { asked++; return verdict; }
    };
    for (auto first : {Verdict::PROVED, Verdict::VIOLATED, Verdict::UNPROVED})
        for (auto second : {Verdict::PROVED, Verdict::VIOLATED, Verdict::UNPROVED}) {
            Fixed a(first, "first"), b(second, "second");
            auto verdict = ask(ProverPair(a, b), 1);
            const bool open = first == Verdict::UNPROVED;
            EXPECT_EQ(b.asked, open ? 1 : 0);
            EXPECT_EQ(verdict.kind, open ? second : first);
            EXPECT_EQ(verdict.second, open && second != Verdict::UNPROVED);
            EXPECT_EQ(verdict.reason, open && second != Verdict::UNPROVED ? "second" : "first");
        }
}
