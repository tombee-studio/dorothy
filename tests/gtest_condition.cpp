#include <gtest/gtest.h>

#include <random>

#include "../include/linear_prover.hpp"

using namespace proof;
using linear::combine;
using linear::number;
using linear::scaled;
using linear::value_in;

// The conditions are written by hand, without any code behind them.
namespace {
const int X = 0, Y = 1, C = 2; // C is the result of a C function
const vector<Atom> kAtoms = {{"", kNoLow, kNoHigh}, {"", INT_MIN, INT_MAX}, {"it is not known", kNoLow, kNoHigh}};
Lin var(int id) { return linear::atom(id); }
Lin plus(const Lin &l, long long n) { return combine(l, number(n), 1); }
Lin minus(const Lin &a, const Lin &b) { return combine(a, b, -1); }

Verdict ask(const Condition &c) { return conclude(c, LinearProver().prove(c)); }
// Whether `known` proves that l <= 0.
Condition at_most_zero(const Facts &known, const Lin &l) {
    Condition c(kAtoms, known);
    c.against.le.push_back(combine(number(1), l, -1));
    return c;
}
Condition in_range(const Facts &known, const Lin &l, long long low, long long high) {
    Condition c(kAtoms, known);
    c.range = Range{l, low, high};
    return c;
}
} // namespace

TEST(ConditionTest, GivesOneOfThreeAnswers) {
    Facts known;
    known.le.push_back(minus(var(X), var(Y))); // x <= y
    EXPECT_EQ(ask(at_most_zero(known, minus(var(X), plus(var(Y), 1)))).kind, Verdict::PROVED);

    auto wrong = ask(at_most_zero(known, plus(minus(var(X), var(Y)), 1))); // x < y
    ASSERT_EQ(wrong.kind, Verdict::VIOLATED);
    EXPECT_EQ(value_in(var(X), wrong.example), value_in(var(Y), wrong.example));
    EXPECT_EQ(wrong.involved, (std::set<int>{X, Y}));

    auto open = ask(at_most_zero(known, var(C)));
    EXPECT_EQ(open.kind, Verdict::UNPROVED);
    EXPECT_EQ(open.reason, "it is not known");
}

TEST(ConditionTest, AsksWhetherTheFactsArePossible) {
    Facts known;
    known.le = {var(X), combine(Lin(), var(X), -1)}; // x == 0
    Condition c(kAtoms, known);
    c.subject = {X};
    EXPECT_EQ(ask(c).kind, Verdict::VIOLATED);
    known.ne = {var(X)};
    EXPECT_EQ(ask(c).kind, Verdict::PROVED);
}

TEST(ConditionTest, UsesTheLimitsOfAtoms) {
    const Facts none;
    EXPECT_EQ(ask(at_most_zero(none, plus(var(Y), -(long long)INT_MAX))).kind, Verdict::PROVED);
    EXPECT_EQ(ask(at_most_zero(none, plus(var(X), -(long long)INT_MAX))).kind, Verdict::VIOLATED);
}

TEST(ConditionTest, ChecksRangesUpToTheLimitsOfLong) {
    Facts known;
    EXPECT_EQ(ask(in_range(known, var(X), LLONG_MIN, LLONG_MAX)).kind, Verdict::PROVED);
    EXPECT_EQ(ask(in_range(known, plus(var(Y), 1), LLONG_MIN, LLONG_MAX)).kind, Verdict::PROVED);
    auto above = ask(in_range(known, plus(var(X), 1), LLONG_MIN, LLONG_MAX));
    ASSERT_EQ(above.kind, Verdict::VIOLATED);
    EXPECT_EQ(above.example.at(X), LLONG_MAX);
    auto below = ask(in_range(known, plus(var(X), -1), LLONG_MIN, LLONG_MAX));
    ASSERT_EQ(below.kind, Verdict::VIOLATED);
    EXPECT_EQ(below.example.at(X), LLONG_MIN);
    known.le.push_back(var(X)); // x <= 0
    EXPECT_EQ(ask(in_range(known, plus(var(X), 1), LLONG_MIN, LLONG_MAX)).kind, Verdict::PROVED);
}

TEST(ConditionTest, DoesNotTrustACounterexampleThatMayBeImpossible) {
    const Facts none;
    auto c = at_most_zero(none, minus(var(X), var(C)));
    EXPECT_EQ(LinearProver().prove(c).kind, Verdict::VIOLATED); // a prover does not care
    EXPECT_EQ(ask(c).reason, "it is not known");
    c.doubt = "a loop may end before that";
    EXPECT_EQ(ask(c).reason, "it is not known");
    const std::set<int> replaced{C};
    c.replaced = &replaced;
    EXPECT_EQ(ask(c).reason, "a loop may end before that");
    c.vague = "it depends on a pointer";
    EXPECT_EQ(ask(c).reason, "it depends on a pointer");
    c.vague = c.doubt = "";
    EXPECT_EQ(ask(c).kind, Verdict::VIOLATED);
    // None of this matters for what is proved.
    auto proved = at_most_zero(none, number(0));
    proved.vague = "it depends on a pointer";
    EXPECT_EQ(ask(proved).kind, Verdict::PROVED);
}

TEST(ConditionTest, GivesUpInsteadOfThrowing) {
    Facts known; // the numbers become too large
    known.le.push_back(plus(combine(combine(Lin(), var(X), LLONG_MAX), var(Y), LLONG_MAX - 1), 1));
    auto c = at_most_zero(known, combine(combine(Lin(), var(X), LLONG_MAX - 2), var(Y), LLONG_MAX - 4));
    Verdict v;
    EXPECT_NO_THROW(v = ask(c));
    EXPECT_EQ(v.kind, Verdict::UNPROVED);
    EXPECT_EQ(v.reason, "the condition is too complex");
}

// ===== Products =====

namespace {
const int A = 0, B = 1, AA = 2, AB = 3, AAB = 4;
const Atom kAny{"", kNoLow, kNoHigh};
Atom product(const vector<int> &factors) { Atom a = kAny; a.factors = factors; return a; }
const vector<Atom> kProducts = {kAny, kAny, product({A, A}), product({A, B}), product({A, A, B})};
long long number_of(int id, long long a, long long b) { return id == A ? a : id == B ? b : id == AA ? a * a : id == AB ? a * b : a * a * b; }
long long number_of(const Lin &l, long long a, long long b) {
    long long sum = l.constant;
    for (auto &term : l.terms) sum += term.second * number_of(term.first, a, b);
    return sum;
}
}

TEST(ProductConditionTest, GivesOneOfThreeAnswers) {
    Facts known;
    Condition c(kProducts, known);
    c.against.le = {plus(var(AA), 1)}; // a * a < 0
    EXPECT_EQ(ask(c).kind, Verdict::PROVED);
    c.against.le = {plus(var(AB), 1)};
    auto wrong = ask(c);
    ASSERT_EQ(wrong.kind, Verdict::VIOLATED);
    EXPECT_LT(wrong.example[A] * wrong.example[B], 0);
    c.wants_example = false;
    EXPECT_EQ(ask(c).kind, Verdict::UNPROVED);
    // A fact about a product is one about its factors.
    known.le = {scaled(var(A), -1), scaled(var(B), -1)};
    EXPECT_EQ(ask(c).kind, Verdict::PROVED);
    known.le = {plus(var(AB), 1), scaled(var(A), -1)};
    Condition b(kProducts, known);
    b.against.le = {scaled(var(B), -1)}; // a * b < 0 and a >= 0, so b < 0
    EXPECT_EQ(ask(b).kind, Verdict::PROVED);
}

TEST(ProductConditionTest, ChecksRangesUpToTheLimitsOfLong) {
    Facts known;
    Condition c(kProducts, known);
    c.range = Range{var(AA), LLONG_MIN, LLONG_MAX};
    EXPECT_EQ(ask(c).kind, Verdict::VIOLATED);
    known.le = {plus(var(A), -3037000499LL), plus(scaled(var(A), -1), -3037000499LL)}; // the root of the limit
    EXPECT_EQ(ask(c).kind, Verdict::PROVED);
    known.le[0].constant--;
    EXPECT_EQ(ask(c).kind, Verdict::VIOLATED);
    c.range = Range{var(AAB), LLONG_MIN, LLONG_MAX}; // it does not even fit in 128 bits
    known.le.clear();
    EXPECT_NE(ask(c).kind, Verdict::PROVED);
}

// Compares the answers with what all small numbers say.
TEST(ProductConditionTest, IsNeverWrong) {
    std::mt19937 random(194);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    std::map<int, int> answers;
    for (int i = 0; i < 2000; ++i) {
        Facts known;
        auto any = [&] {
            Lin l = number(pick(-20, 20));
            for (int id : {A, B, AA, AB, AAB}) if (pick(0, 2) == 0) l.terms[id] = pick(0, 1) ? pick(1, 4) : -pick(1, 4);
            return l;
        };
        const int low = pick(-6, 2), high = pick(3, 6);
        for (int id : {A, B}) { known.le.push_back(plus(var(id), -high)); known.le.push_back(plus(scaled(var(id), -1), low)); }
        for (int n = pick(0, 2); n > 0; --n) known.le.push_back(any());
        if (pick(0, 2) == 0) known.ne.push_back(any());
        Condition c(kProducts, known);
        c.subject = {A, B};
        if (i % 2) c.against.le.push_back(any()); else c.range = Range{any(), pick(-40, 0), pick(0, 40)};
        auto holds = [&](long long a, long long b) { // the opposite of what is to be proved
            for (auto list : {&known.le, &c.against.le}) for (auto &l : *list) if (number_of(l, a, b) > 0) return false;
            for (auto &l : known.ne) if (number_of(l, a, b) == 0) return false;
            const long long value = c.range ? number_of(c.range->e, a, b) : 0;
            return !c.range || value < c.range->low || value > c.range->high;
        };
        auto verdict = LinearProver().prove(c);
        answers[verdict.kind]++;
        if (verdict.kind == Verdict::VIOLATED) { EXPECT_TRUE(holds(verdict.example[A], verdict.example[B])) << i; }
        if (verdict.kind != Verdict::PROVED) continue;
        for (int a = low; a <= high; ++a) for (int b = low; b <= high; ++b) ASSERT_FALSE(holds(a, b)) << i << ": " << a << ", " << b;
    }
    EXPECT_GT(answers[Verdict::PROVED], 200);
    EXPECT_GT(answers[Verdict::VIOLATED], 200);
}
