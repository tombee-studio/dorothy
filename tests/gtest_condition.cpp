#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <random>

#include "../include/condition_text.hpp"
#include "../include/linear_prover.hpp"

using namespace proof;
using linear::combine;
using linear::number;
using linear::scaled;
using linear::value_in;

// The conditions are written by hand, without any code behind them.
namespace {
// With DOROTHY_TEST_CONDITIONS=<file>, the conditions of all tests are written to this file, to
// compare two provers with them. See docs/spec/selfhost-compare.md.
const bool kWritesConditions = [] {
    const char *file = std::getenv("DOROTHY_TEST_CONDITIONS");
    if (!file) return false;
    static std::ofstream out(file); // the rest is written when the program ends
    condition_log = &out;
    return true;
}();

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

TEST(ConditionTest, AddsTheLimitsOfLong) {
    // 0 <= x < y and y <= INT_MAX, so x + 1 fits. The sum of the limits does not fit in `long`.
    Facts known;
    known.le = {scaled(var(X), -1), plus(minus(var(X), var(Y)), 1), minus(var(X), var(Y))};
    EXPECT_EQ(ask(in_range(known, plus(var(X), 1), LLONG_MIN, LLONG_MAX)).kind, Verdict::PROVED);
    EXPECT_EQ(ask(at_most_zero(known, plus(var(X), 1LL - INT_MAX))).kind, Verdict::PROVED);
}

// With rows that are equalities, and others that say less than one with the same factors.
TEST(ConditionTest, SolvesLikeTryingAllNumbers) {
    std::mt19937 random(290);
    auto pick = [&](int low, int high) { return low + (int)(random() % (high - low + 1)); };
    const int most = 3;
    int answers[3] = {};
    for (int round = 0; round < 3000; ++round) {
        vector<Lin> rows, different;
        for (int id = 0; id < 3; ++id) for (int sign : {1, -1}) rows.push_back(plus(scaled(var(id), sign), -most));
        for (int i = pick(1, 5); i > 0; --i) {
            Lin l = number(pick(-4, 4));
            for (int id = 0; id < 3; ++id) l = combine(l, var(id), pick(-2, 2));
            const int kind = pick(0, 3);
            (kind == 3 ? different : rows).push_back(l);
            if (kind == 0) rows.push_back(scaled(l, -1));
            if (kind == 1) rows.push_back(plus(l, pick(-2, 2)));
        }
        bool possible = false;
        linear::Model m;
        auto fits = [&] {
            for (auto &l : rows) if (value_in(l, m) > 0) return false;
            for (auto &l : different) if (value_in(l, m) == 0) return false;
            return true;
        };
        for (m[0] = -most; m[0] <= most; ++m[0]) for (m[1] = -most; m[1] <= most; ++m[1]) for (m[2] = -most; m[2] <= most; ++m[2]) possible = possible || fits();
        const auto answer = linear::solve(rows, different, m);
        answers[answer]++;
        if (answer == linear::IMPOSSIBLE) EXPECT_FALSE(possible) << round;
        if (answer == linear::POSSIBLE) EXPECT_TRUE(fits()) << round;
    }
    EXPECT_GT(answers[linear::IMPOSSIBLE], 500);
    EXPECT_GT(answers[linear::POSSIBLE], 500);
    EXPECT_LT(answers[linear::UNSURE], 200);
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
    known.le.change()[0].constant--;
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

// ===== Elements of arrays =====

namespace {
ElementAccess read(const Lin &array, const Lin &index, const Lin &value) { return {ElementAccess::READ, array, index, value}; }
ElementAccess write(const Lin &array, const Lin &index, const Lin &value) { return {ElementAccess::WRITE, array, index, value}; }
ElementAccess lose(const Lin &array) { return {ElementAccess::LOSE, array, {}, {}}; }

// Whether the elements can have had these values.
bool consistent(const Accesses &accesses, const Model &model) {
    std::map<std::tuple<int, long long, long long>, long long> elements;
    for (auto &access : accesses) {
        const long long array = value_in(access.array, model), index = value_in(access.index, model), value = value_in(access.value, model);
        if (access.kind == ElementAccess::LOSE) {
            for (auto it = elements.begin(); it != elements.end();) it = std::get<0>(it->first) == access.memory && std::get<1>(it->first) == array ? elements.erase(it) : std::next(it);
        } else if (access.kind == ElementAccess::WRITE) {
            elements[{access.memory, array, index}] = value;
        } else if (elements.insert({{access.memory, array, index}, value}).first->second != value) {
            return false;
        }
    }
    return true;
}
} // namespace

TEST(ElementConditionTest, TellsTheCasesApart) {
    const int A = 0, I = 1, J = 2, R = 3; // R is what was read
    const vector<Atom> atoms = {{"", 1, kNoHigh}, {"", INT_MIN, INT_MAX}, {"", INT_MIN, INT_MAX}, {"not known", INT_MIN, INT_MAX}};
    Facts known;
    known.elements = std::make_shared<Accesses>(Accesses{write(var(A), var(I), number(5)), read(var(A), var(J), var(R))});
    auto other = [&] { Condition c(atoms, known); c.against.ne.push_back(plus(var(R), -5)); return c; }; // R == 5?
    EXPECT_EQ(LinearProver().prove(other()).kind, Verdict::VIOLATED);
    EXPECT_EQ(ask(other()).reason, "not known");
    known.le = {minus(var(I), var(J)), minus(var(J), var(I))};
    EXPECT_EQ(ask(other()).kind, Verdict::PROVED);
    known.elements = std::make_shared<Accesses>(Accesses{write(var(A), var(I), number(5)), lose(var(A)), read(var(A), var(J), var(R))});
    EXPECT_EQ(ask(other()).kind, Verdict::UNPROVED);
    // Elements that the question does not depend on do not make it less certain.
    Condition c(atoms, known);
    c.against.le.push_back(plus(var(I), 1));
    EXPECT_EQ(ask(c).kind, Verdict::VIOLATED);
}

// Every answer for random accesses agrees with trying all small numbers.
TEST(ElementConditionTest, AgreesWithTryingAllNumbers) {
    std::mt19937 random(186);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    const int kCount = 7, kMost = 2; // A, B: arrays; I, J: indices; the others: values
    const vector<Atom> atoms(kCount, Atom{"", 0, kMost});
    std::map<int, int> answers;
    for (int n = 0; n < 4000; ++n) {
        Accesses accesses;
        int values = 4;
        auto array = [&] { return pick(0, 4) ? var(pick(0, 1)) : number(pick(0, 1)); };
        auto index = [&] { return pick(0, 4) ? plus(var(pick(2, 3)), pick(0, 1)) : number(pick(0, 2)); };
        for (int count = pick(2, 6); count > 0; --count) {
            const int kind = pick(0, 9);
            if (kind == 0) accesses.push_back(lose(array()));
            else if (kind < 6 || values == kCount) accesses.push_back(write(array(), index(), pick(0, 2) ? number(pick(0, 2)) : var(pick(4, 6))));
            else accesses.push_back(read(array(), index(), var(values++)));
        }
        if (pick(0, 1) && values < kCount) accesses.push_back(read(array(), index(), var(values++)));
        for (auto &access : accesses) access.memory = pick(0, 7) == 0;
        Facts known;
        for (int count = pick(0, 2); count > 0; --count)
            (pick(0, 1) ? known.le : known.ne).push_back(plus(minus(var(pick(0, kCount - 1)), var(pick(0, kCount - 1))), pick(-1, 1)));
        known.elements = std::make_shared<Accesses>(accesses);
        Condition c(atoms, known);
        for (int id = 0; id < kCount; ++id) c.subject.insert(id); // so that an example has all of them
        (pick(0, 1) ? c.against.le : c.against.ne).push_back(plus(minus(var(pick(4, 6)), var(pick(0, 6))), pick(-1, 1)));

        auto holds = [&](const Model &model) {
            for (auto facts : std::initializer_list<const Facts *>{&known, &c.against}) {
                for (auto &l : facts->le) if (value_in(l, model) > 0) return false;
                for (auto &l : facts->ne) if (value_in(l, model) == 0) return false;
            }
            return consistent(accesses, model);
        };
        bool any = false;
        Model model;
        for (int code = 0; code < 2187 && !any; ++code) { // 3 ^ kCount
            for (int id = 0, rest = code; id < kCount; ++id, rest /= 3) model[id] = rest % 3;
            any = holds(model);
        }
        const auto verdict = LinearProver().prove(c);
        answers[verdict.kind]++;
        if (verdict.kind == Verdict::PROVED) { ASSERT_FALSE(any) << n; }
        if (verdict.kind == Verdict::VIOLATED) { ASSERT_TRUE(holds(verdict.example)) << n; }
    }
    EXPECT_GT(answers[Verdict::PROVED], 300);
    EXPECT_GT(answers[Verdict::VIOLATED], 300);
    EXPECT_LT(answers[Verdict::UNPROVED], 30);
}

// ===== Facts about all numbers of a range =====

// Random conditions agree with trying all small numbers and elements.
TEST(UniversalConditionTest, AgreesWithTryingAllNumbers) {
    std::mt19937 random(187);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    const int I = 0, J = 1, X = 2, kRead = 3, kOwn = 7; // kRead and after: what was read; kOwn and after: of universal facts
    const int kMost = 2;
    std::map<int, int> answers;
    for (int n = 0; n < 3000; ++n) {
        vector<Atom> atoms(kOwn, Atom{"", 0, kMost});
        auto index = [&] { return pick(0, 3) ? var(pick(I, J)) : number(pick(0, kMost)); };
        int values = kRead;
        Accesses accesses;
        Facts known;
        auto add_universal = [&] {
            auto fact = std::make_shared<Universal>();
            const int b = fact->first = (int)atoms.size(), e = b + 1;
            atoms.insert(atoms.end(), 2, kAny);
            const Lin low = pick(0, 1) ? number(0) : index(), high = pick(0, 1) ? number(kMost + 1) : plus(index(), pick(0, 1));
            fact->bound = {b};
            fact->ranges = {{low, high}};
            for (int cases = pick(1, 2); cases > 0; --cases) {
                Universal::Case one;
                one.le = {minus(low, var(b)), plus(minus(var(b), high), 1)};
                Lin value = var(e);
                if (pick(0, 5)) one.reads = {read(number(1), var(b), var(e))}; else value = var(b);
                if (pick(0, 4) == 0) one.ne.push_back(minus(var(b), var(pick(I, J))));
                const Lin l = plus(pick(0, 1) ? minus(value, var(pick(I, X))) : value, pick(-1, 1));
                if (pick(0, 2)) one.le.push_back(pick(0, 1) ? l : minus(number(0), l)); else one.ne.push_back(l);
                fact->never.push_back(one);
            }
            for (int id : {I, J, X}) fact->outer.insert(id);
            known.universals.push_back({fact, accesses.size(), pick(0, 9) != 0});
        };
        for (int count = pick(1, 5); count > 0; --count) {
            if (pick(0, 2) == 0 && known.universals.size() < 2) add_universal();
            if (pick(0, 2) == 0) accesses.push_back(write(number(1), index(), pick(0, 1) ? var(X) : number(pick(0, kMost))));
            else if (values < kOwn) accesses.push_back(read(number(1), index(), var(values++)));
        }
        if (known.universals.empty()) add_universal();
        if (pick(0, 2) == 0) known.le.push_back(plus(minus(var(pick(I, J)), var(pick(I, J))), pick(-1, 1)));
        known.elements = std::make_shared<Accesses>(accesses);
        Condition c(atoms, known);
        for (int id = 0; id < values; ++id) c.subject.insert(id);
        (pick(0, 2) ? c.against.le : c.against.ne).push_back(plus(minus(var(pick(0, values - 1)), pick(0, 1) ? var(pick(0, values - 1)) : number(1)), pick(-1, 1)));

        // All numbers and elements from 0 to kMost. What is read follows from them.
        auto holds = [&](Model &model, vector<long long> elements) {
            auto all = [&](const vector<Lin> &le, const vector<Lin> &ne) {
                for (auto &l : le) if (value_in(l, model) > 0) return false;
                for (auto &l : ne) if (value_in(l, model) == 0) return false;
                return true;
            };
            for (size_t i = 0; i <= accesses.size(); ++i) {
                for (auto &universal : known.universals) {
                    if (universal.position != i || !universal.usable) continue;
                    for (int b = 0; b <= kMost; ++b)
                        for (auto &one : universal.fact->never) {
                            model[universal.fact->first] = b;
                            model[universal.fact->first + 1] = elements[b];
                            if (all(one.le, one.ne)) return false;
                        }
                }
                if (i == accesses.size()) break;
                const long long value = value_in(accesses[i].value, model);
                auto &element = elements.at(value_in(accesses[i].index, model));
                if (accesses[i].kind == ElementAccess::WRITE) element = value; else model[accesses[i].value.terms.begin()->first] = element;
            }
            return all(known.le, known.ne) && all(c.against.le, c.against.ne);
        };
        bool any = false;
        for (int code = 0; code < 729 && !any; ++code) {
            vector<long long> numbers;
            for (int i = 0, rest = code; i < 6; ++i, rest /= 3) numbers.push_back(rest % 3);
            Model model{{I, numbers[0]}, {J, numbers[1]}, {X, numbers[2]}};
            any = holds(model, {numbers[3], numbers[4], numbers[5]});
        }
        const auto verdict = LinearProver().prove(c);
        answers[verdict.kind]++;
        if (verdict.kind == Verdict::PROVED) { ASSERT_FALSE(any) << n; }
        if (verdict.kind == Verdict::VIOLATED) { ASSERT_TRUE(any) << n; }
        if (verdict.kind == Verdict::UNPROVED && !any) answers[-1]++;
    }
    EXPECT_GT(answers[Verdict::PROVED], 300);
    EXPECT_GT(answers[Verdict::VIOLATED], 100);
    EXPECT_LT(answers[-1], 200); // not proved, but true for these numbers
}

// ===== Products of elements =====

TEST(ElementConditionTest, MultipliesElements) {
    // X was written to the element at I, and R was read from the one at J.
    const int I = 0, J = 1, X = 2, R = 3, S = 4, RR = 5, RS = 6;
    vector<Atom> atoms(5, kAny);
    atoms[R].tag = "not known";
    for (auto &factors : vector<vector<int>>{{R, R}, {R, S}}) atoms.push_back(product(factors));
    Facts known;
    known.elements = std::make_shared<Accesses>(Accesses{write(number(1), var(I), var(X)), read(number(1), var(J), var(R))});
    Condition square(atoms, known);
    square.against.le = {plus(var(RR), 1)};
    EXPECT_EQ(ask(square).kind, Verdict::PROVED);
    // R * S >= 0 needs the signs of S and X, and that the indices are the same.
    Condition c(atoms, known);
    c.against.le = {plus(var(RS), 1)};
    known.le = {plus(scaled(var(X), -1), 1), scaled(var(S), -1)};
    EXPECT_EQ(LinearProver().prove(c).kind, Verdict::VIOLATED);
    EXPECT_EQ(ask(c).reason, "not known");
    known.le.push_back(minus(var(I), var(J)));
    known.le.push_back(minus(var(J), var(I)));
    for (bool wanted : {true, false}) {
        c.wants_example = wanted;
        EXPECT_EQ(ask(c).kind, Verdict::PROVED);
    }
}

TEST(ElementConditionTest, AgreesWithTryingAllNumbersForProducts) {
    std::mt19937 random(194186);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    const int kPlain = 6, kLow = -2, kSize = 5; // I, J, then values from -2 to 2
    vector<Atom> atoms(kPlain, Atom{"", kLow, kLow + kSize - 1});
    atoms[0] = atoms[1] = {"", 0, 1};
    for (auto &factors : vector<vector<int>>{{2, 2}, {2, 3}, {3, 4}, {4, 4}, {4, 5}}) atoms.push_back(product(factors));
    std::map<int, int> answers;
    for (int n = 0; n < 1500; ++n) {
        Accesses accesses;
        int values = 3;
        auto index = [&] { return pick(0, 3) ? var(pick(0, 1)) : number(pick(0, 1)); };
        for (int count = pick(2, 5); count > 0; --count) {
            if (pick(0, 1) && values < kPlain) accesses.push_back(read(number(1), index(), var(values++)));
            else if (pick(0, 7) == 0) accesses.push_back(lose(number(1)));
            else accesses.push_back(write(number(1), index(), pick(0, 2) ? var(pick(2, (int)atoms.size() - 1)) : number(pick(-2, 2))));
        }
        auto any = [&] { return plus(minus(var(pick(2, (int)atoms.size() - 1)), pick(0, 1) ? var(pick(0, kPlain - 1)) : number(0)), pick(-3, 3)); };
        Facts known;
        for (int count = pick(0, 2); count > 0; --count) (pick(0, 1) ? known.le : known.ne).push_back(any());
        known.elements = std::make_shared<Accesses>(accesses);
        Condition c(atoms, known);
        for (int id = 0; id < kPlain; ++id) c.subject.insert(id);
        if (n % 3) (pick(0, 1) ? c.against.le : c.against.ne).push_back(any()); else c.range = Range{any(), pick(-3, 0), pick(0, 3)};
        auto complete = [&](Model &model) {
            for (int id = kPlain; id < (int)atoms.size(); ++id) model[id] = model[atoms[id].factors[0]] * model[atoms[id].factors[1]];
        };
        auto holds = [&](const Model &model) {
            for (auto facts : std::initializer_list<const Facts *>{&known, &c.against}) {
                for (auto &l : facts->le) if (value_in(l, model) > 0) return false;
                for (auto &l : facts->ne) if (value_in(l, model) == 0) return false;
            }
            if (c.range) { const long long value = value_in(c.range->e, model); if (value >= c.range->low && value <= c.range->high) return false; }
            return consistent(accesses, model);
        };
        auto verdict = LinearProver().prove(c);
        answers[verdict.kind]++;
        if (verdict.kind == Verdict::VIOLATED) { complete(verdict.example); ASSERT_TRUE(holds(verdict.example)) << n; }
        if (verdict.kind != Verdict::PROVED) continue;
        Model model;
        for (int code = 0; code < 4 * kSize * kSize * kSize * kSize; ++code) {
            int rest = code / 4;
            model[0] = code % 2; model[1] = code / 2 % 2;
            for (int id = 2; id < kPlain; ++id, rest /= kSize) model[id] = kLow + rest % kSize;
            complete(model);
            ASSERT_FALSE(holds(model)) << n;
        }
    }
    EXPECT_GT(answers[Verdict::PROVED], 200);
    EXPECT_GT(answers[Verdict::VIOLATED], 200);
}

// ----- Shared -----

TEST(SharedTest, CopiesAreTheSameObjectUntilOneChanges) {
    Shared<std::map<string, int>> a;
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(a.find(string("x")), a.end());
    a.change()["x"] = 1;
    auto b = a;
    EXPECT_EQ(&a.get(), &b.get());
    b.change()["y"] = 2;
    EXPECT_NE(&a.get(), &b.get());
    EXPECT_EQ(a.size(), 1u);
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b.at(string("x")), 1);
    const auto *own = &b.get();
    b.change()["x"] = 3; // no other copy has it
    EXPECT_EQ(own, &b.get());
    EXPECT_EQ(a.at(string("x")), 1);
    auto c = b;
    c.clear();
    EXPECT_TRUE(c.empty());
    EXPECT_EQ(b.size(), 2u);
}
TEST(SharedTest, FactsOfACopyAreItsOwn) {
    Facts first;
    first.le.push_back(var(X));
    first.ne = {var(Y), var(C)};
    Facts second = first;
    second.le.push_back(var(Y));
    second.ne.change()[0] = number(1);
    EXPECT_EQ(first.le.size(), 1u);
    EXPECT_EQ(second.le.size(), 2u);
    EXPECT_TRUE(first.ne[0] == var(Y));
    EXPECT_TRUE(second.ne[0] == number(1));
    EXPECT_TRUE(second.ne[1] == var(C));
}
