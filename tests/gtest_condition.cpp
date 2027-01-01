#include <gtest/gtest.h>
#include "../include/linear_prover.hpp"

using namespace proof;
using linear::combine;
using linear::number;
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
