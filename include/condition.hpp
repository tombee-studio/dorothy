/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Verification conditions: what verify.cpp asks, and what a prover answers.
// See docs/spec/verification-conditions.md.
//
// verify.cpp turns code and contracts into conditions, and does not know how
// they are proved. A prover sees nothing but the condition.
#pragma once

#include <climits>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "./linear.hpp"
#include "./real.hpp"
#include "./shared.hpp"

namespace proof {

using linear::Lin;
using linear::Model;
using std::string;
using std::vector;

typedef __int128 Wide; // for sums of any numbers
const long long kNoLow = LLONG_MIN / 4, kNoHigh = LLONG_MAX / 4; // an atom without a limit

// An integer that is not known: a number, or the id of an object, where null is 0.
// Or a floating-point number, see real.hpp.
struct Atom {
    string tag; // why this analysis does not know it, or "" if it can really be anything
    long long low, high;
    // What is known without `low` and `high`. A prover may ignore these.
    long long least = LLONG_MIN, greatest = LLONG_MAX;
    // If this is a product: two or more atoms that are not products, in order,
    // such as {2, 2, 5}. A product is an integer without a limit, so none of
    // the limits here are used for it. See limits_of().
    vector<int> factors = {};
    // If this is a floating-point number. It is never part of a `Lin` in the
    // facts, and the limits are not used.
    Real real = {};
    Wide lowest() const { return low > kNoLow ? low : least; }
    Wide highest() const { return high < kNoHigh ? high : greatest; }
};

// The smallest and largest value. A `low` of -kUnlimited or a `high` of
// kUnlimited says nothing.
struct Limits { Wide low, high; };
const Wide kUnlimited = ((Wide)1 << 63) + 1; // the product of two of them fits in a `Wide`

// What happened to an element of an array: its value was read, or changed. After
// LOSE, which has no index and value, nothing is known about the whole array.
struct ElementAccess {
    enum Kind { READ, WRITE, LOSE } kind;
    Lin array, index, value;
    int memory = 0; // arrays of accesses with different numbers are never the same
    // For verify.cpp. Provers ignore these.
    int width = 0;    // bytes of an element
    int overflow = 0; // see Value::overflow
};
typedef vector<ElementAccess> Accesses;

// For no numbers in the place of the atoms in `bound`, and of the others that only
// belong to this fact, do all facts of one of the cases hold. This is how `forall`
// is known: `forall i in l..h : a[i] > 0` is the case l <= i, i < h, a[i] <= 0. The
// elements are those of one moment in the list of accesses; see Assumption.
struct Universal {
    struct Case {
        vector<Lin> le, ne;
        Accesses reads; // what the atoms for elements stand for
    };
    vector<int> bound; // the first one is the variable itself
    vector<std::pair<Lin, Lin>> ranges; // for each of them, from the first number up to but not including the second
    vector<Case> never;
    int first = 0;       // atoms before this one do not belong to the fact
    std::set<int> outer; // the others that it is about, including products of them
    // Whether an atom belongs to the fact, so that it has another value for each number.
    bool owns(const vector<Atom> &atoms, int id) const {
        if (id < first) return false;
        if (atoms[id].factors.empty()) return true;
        for (int factor : atoms[id].factors) if (factor >= first) return true;
        return false;
    }
};
// A fact that is known, and when: before the access at `position`. Without `usable`,
// it is only known that something holds unless the range of the variable is empty.
struct Assumption {
    std::shared_ptr<const Universal> fact;
    size_t position = 0;
    bool usable = true;
};

// Facts that hold together. The atoms are indices of Condition::atoms.
struct Facts {
    Shared<vector<Lin>> le, ne; // each <= 0, and each != 0. See State in verify.cpp for `Shared`
    vector<RealFact> reals; // only in `known`; their atoms are in `subject` if the question is about them
    // In the order of the program, for all arrays together. Null if there are
    // none. Shared, as states are copied much more often than this changes.
    std::shared_ptr<const Accesses> elements;
    vector<Assumption> universals;
};

// Whether a number without a limit is from `low` to `high`.
struct Range {
    Lin e;
    long long low, high;
};

// What a condition comes from, for its diagnostic.
struct Origin {
    string location, target, text;
    vector<string> related = {}; // other locations
};

// The question whether `known` proves something. That is given by its opposite:
// it is proved when `known`, `against` and, if there is a `range`, a number
// outside of it are impossible together. Without `against` and `range`, the
// question is whether `known` is impossible.
struct Condition {
    const vector<Atom> &atoms;
    const Facts &known;
    Facts against;
    std::optional<Range> range;
    std::set<int> subject; // other atoms that the question is about
    std::set<int> shown;   // atoms that only the counterexample needs

    // Why a counterexample may not be real. See conclude().
    bool wants_example = true; // whether VIOLATED is worth looking for
    bool ignores_universals = false; // whether an answer without Facts::universals is enough; not for VIOLATED
    bool brief = false; // whether to give up early, as there were many questions already
    string vague;                             // why `known` is not exact, or ""
    string doubt;                             // why `known` may never happen, or ""
    const std::set<int> *replaced = nullptr;  // atoms that are written as others, whose tags do not matter

    Origin origin;

    Condition(const vector<Atom> &atoms, const Facts &known) : atoms(atoms), known(known) {}
};

struct Verdict {
    enum Kind { PROVED, VIOLATED, UNPROVED } kind = UNPROVED;
    Model example;          // VIOLATED: a counterexample, without the products
    string reason;          // UNPROVED: why
    std::set<int> involved; // unless PROVED: the atoms that the answer depends on
    bool second = false;    // the answer is from the second prover of a ProverPair
};

class Prover {
public:
    virtual ~Prover() {}
    // VIOLATED if the numbers of the example satisfy the condition, even if the
    // condition itself is not exact. Always gives the same answer for the same
    // condition, and throws nothing.
    virtual Verdict prove(const Condition &) const = 0;
};

// What the answer of a prover means for the program: a counterexample that
// depends on something unknown may be impossible, so nothing is proved by it.
Verdict conclude(const Condition &, Verdict);

// The atoms of `against`, `range` and `subject`.
std::set<int> atoms_about(const Condition &);
// The limits of a product, given those of all atoms that are its factors.
Limits limits_of(const vector<int> &factors, const std::function<Limits(int)> &limits);
// Selects the facts of `known` and `against` that have something to do with the
// atoms in `ids`, and adds their atoms to it, and the factors of products.
void relevant(const Condition &, std::set<int> &ids, vector<Lin> &rows, vector<Lin> &different);
// Selects the accesses that may tell more about the atoms in `ids` than
// relevant() does, and adds their atoms. If there are any, relevant() has to be
// called again with these. A read that is left out can have any value.
Accesses relevant_accesses(const Condition &, std::set<int> &ids);

} // namespace proof
