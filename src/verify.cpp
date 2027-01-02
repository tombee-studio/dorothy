/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Runs each function on symbolic values, following every path. Integers and
// references are linear expressions over unknowns ("atoms"). What has to be
// proved is written as conditions (condition.hpp), which a prover answers.
//
// An atom with a `tag` stands for something this analysis does not know, such
// as the result of a C function. A counterexample that involves one is not
// reported, as it may be impossible; the clause is left to run time instead.
#include "../include/verify.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <tuple>

#include "../include/condition.hpp"
#include "../include/condition_text.hpp"
#include "../include/linear_prover.hpp"
#include "../include/real_prover.hpp"

using namespace linear;
using namespace proof;

// The file in "file:line:column", where the file may start with "C:", or "".
static string file_of(const string &location) {
    size_t end = location.rfind(':');
    if (end != string::npos && end > 0) end = location.rfind(':', end - 1);
    return end == string::npos ? "" : location.substr(0, end);
}

namespace {

// ===== Linear relations =====

// `of`, over the numbers of some variables, always equals `is`, over atoms.
struct Relation { Lin of, is; };

// The expressions that `rows` (each <= 0) force to be 0.
vector<Lin> equalities(const vector<Lin> &rows) {
    std::set<Lin> known(rows.begin(), rows.end());
    vector<Lin> out;
    for (auto &l : known) {
        Lin opposite = scaled(l, -1);
        if (!l.is_constant() && l < opposite && known.count(opposite)) out.push_back(l);
    }
    return out;
}

// Gaussian elimination without fractions. Every row is an expression together
// with the relation that it came from.
class Elimination {
    struct Row { int pivot; Lin l; Relation from; };
    vector<Row> rows;

    static long long factor(const Lin &l, int pivot) { // -1 stands for the constant
        if (pivot < 0) return l.constant;
        auto it = l.terms.find(pivot);
        return it == l.terms.end() ? 0 : it->second;
    }
    static void shorten(vector<Lin *> parts) {
        long long divisor = 0;
        for (auto part : parts) {
            divisor = std::gcd(divisor, part->constant);
            for (auto &term : part->terms) divisor = std::gcd(divisor, term.second);
        }
        if (divisor < 2) return;
        for (auto part : parts) {
            part->constant /= divisor;
            for (auto &term : part->terms) term.second /= divisor;
        }
    }

public:
    // Rewrites `l` without the pivots, and multiplies `from` in the same way.
    void reduce(Lin &l, Relation &from) const {
        for (auto &row : rows) {
            long long mine = factor(l, row.pivot), pivot = factor(row.l, row.pivot);
            if (!mine) continue;
            l = combine(scaled(l, pivot), row.l, -mine);
            from.of = combine(scaled(from.of, pivot), row.from.of, -mine);
            from.is = combine(scaled(from.is, pivot), row.from.is, -mine);
            shorten({&l, &from.of, &from.is});
        }
    }
    // Returns false if `l` is a combination of the rows. `from` is then the
    // same combination of the relations.
    bool insert(Lin l, Relation &from) {
        reduce(l, from);
        if (l.is_constant() && !l.constant) {
            shorten({&from.of, &from.is});
            return false;
        }
        rows.push_back({l.terms.empty() ? -1 : l.terms.begin()->first, l, from});
        return true;
    }
    explicit Elimination(const vector<Lin> &zeros) {
        Relation none;
        for (auto &l : zeros) insert(l, none);
    }
};

// ===== Termination =====

// One round of a loop or one recursive call, from the unit `from` to `to`. Each
// of them has some measures: numbers that matter only while they are >= 0. An
// arc (i, j) says that measure j after the step is at most measure i before it.
struct Step {
    string from, to;
    map<pair<int, int>, bool> arcs; // whether it is also less, and measure i was >= 0
    bool operator<(const Step &o) const { return std::tie(from, to, arcs) < std::tie(o.from, o.to, o.arcs); }
};

Step followed_by(const Step &a, const Step &b) {
    Step both{a.from, b.to, {}};
    for (auto &x : a.arcs)
        for (auto &y : b.arcs)
            if (x.first.second == y.first.first) {
                bool &less = both.arcs[{x.first.first, y.first.second}];
                less = less || x.second || y.second;
            }
    return both;
}

// Whether the steps cannot be taken forever, because in every endless sequence
// of them some measure would become less again and again (the "size-change
// principle"). Returns false if it cannot tell.
bool must_end(const vector<Step> &steps) {
    const size_t kMostSteps = 100;
    std::set<Step> known(steps.begin(), steps.end());
    vector<Step> all(known.begin(), known.end());
    for (size_t i = 0; i < all.size(); ++i)
        for (size_t j = 0; j <= i; ++j)
            for (auto order : {pair<size_t, size_t>{i, j}, {j, i}}) {
                if (all[order.first].to != all[order.second].from) continue;
                Step both = followed_by(all[order.first], all[order.second]);
                if (known.insert(both).second) all.push_back(both);
                if (all.size() > kMostSteps) return false;
            }
    for (auto &step : all) {
        if (step.from != step.to || followed_by(step, step) < step || step < followed_by(step, step)) continue;
        bool less = false;
        for (auto &arc : step.arcs) less = less || (arc.first.first == arc.first.second && arc.second);
        if (!less) return false;
    }
    return true;
}

// ===== States =====

const size_t kMostWork = 60000; // for one method; well under a second
const size_t kMostInference = 30000; // the same, for relations between variables
const size_t kMostRelated = 12; // variables of one loop
const char *const kUnclear = "it depends on a contract with several cases";
const char *const kFloating = "it uses floating-point numbers";
const int kMostCalculations = 16; // in one floating-point number; Z3 could not tell anything about more
const int kExactRounds = 3; // see follow_exactly()
const size_t kMostAccesses = 24; // elements of arrays that a state remembers
const size_t kMostCompared = 6;  // of those, how many one access is compared with by asking the prover
const size_t kMostQuantified = 400; // questions of one method that may use what is known about all numbers of a range
const size_t kMostNumbers = 50000000; // that the solver goes through for one pass over a method, for each of two kinds of questions
const size_t kMostFilling = 30000;  // like kMostInference, for what loops do to the elements of arrays
const size_t kMostFillings = 32;    // facts about elements that are tried for one loop
const long long kMostExpanded = 8; // numbers of a quantifier that are followed one by one
const long long kFarFromLimits = 1LL << 40; // see may_wrap()
const size_t kQuestion = 10;        // the work for a question to the prover, while following recursive functions
const int kMostLevels = 2;          // how often the definition of a recursive function replaces a call
const int kMostNested = 16;         // the same if the arguments are constant
const size_t kMostUnfolded = 200;   // of both, for one method
const size_t kMostInductions = 12;  // attempts for one method
const size_t kMostInductive = 6000; // work for one attempt
const char *const kQuantified = "it depends on a 'forall' or 'exists'";
const long long kNewObject = 1LL << 40; // ids of objects made by the code
const long long kLiteral = 1LL << 50;   // ids of the contents of strings

struct Value {
    Lin e;                         // the number, or the id of what is referred to; null is 0
    VarType base = VarType::LONG;  // INFERRED: a number that may be an integer or not, such as the result of a C function that no header declares
    string type;                   // class, trait or struct
    string prefix;                 // STRUCT: the path inside object `e`, such as "pos."
    string holder;                 // STRUCT: the class of object `e`, or ""
    TypeInfo info;                 // ARRAY: the element type
    bool shared = false;           // a variable that a pointer may refer to
    int overflow = 0;              // the calculation that `e` is only right for if it did not wrap around, as an index of `sites` + 1
};

struct Slot { // a field
    Lin object;
    string owner, path;
    bool operator<(const Slot &o) const { return std::tie(owner, path, object) < std::tie(o.owner, o.path, o.object); }
};

// A call of a function in Verifier::defined. Its result only depends on the
// arguments, so the same call has the same result. Also a division by a positive
// constant, with the name "/"; see Verifier::by_induction().
struct Application {
    string name;
    vector<Lin> args;
    Value result;
};

// What is known on a path. It is copied at every expression, so the large parts are
// shared with the copies until one of them changes. What is usually empty is not.
struct State : Facts {
    Shared<map<string, Value>> vars, entry; // entry: the parameters when the function was called
    Shared<map<Slot, Value>> heap;
    Shared<std::set<int>> replaced_; // atoms that are now written as others
    Shared<std::set<Lin>> implied;   // those of the facts that follow from others; see same_fields()
    Shared<map<pair<string, string>, string>> lost; // fields that a call or loop may have changed, with the reason
    Shared<std::set<Lin>> valid; // objects whose invariants are already assumed
    string vague;        // why the path is not known exactly, or ""
    int overflow = 0;    // the same for what is known here; the first one
    bool returned = false;
    bool uncertain = false; // in an iteration that may never happen, or behind one
    string doubt;           // why this path may never be taken, or ""
    std::set<int> unclear;  // atoms about which more is known than the facts say; see assumed()
    std::set<string> needs; // recursive calls that have returned, by the name of the unit
    vector<Application> applied;
    Value result;
};
typedef vector<State> States;
typedef vector<pair<State, Value>> Results;

std::set<int> atoms_in(const Lin &l) {
    std::set<int> ids;
    for (auto &term : l.terms) ids.insert(term.first);
    return ids;
}
bool is_float_value(const Value &v) { return v.base == VarType::FLOAT || v.base == VarType::DOUBLE; }
// Whether Value::e says nothing about the number, because it may not be an integer.
bool no_integer(const Value &v) { return is_float_value(v) || v.base == VarType::INFERRED; }
bool is_reference(VarType t) {
    return t == VarType::CLASS || t == VarType::ARRAY || t == VarType::STRING || t == VarType::POINTER;
}
string source_name(const string &name) { return name.substr(0, name.find('$')); }

class Verifier {
    struct Role { // what an atom is used for
        bool loop = false; // a number that a loop changes
        int site = 0;      // what it is the result of, if that may have wrapped around; see State::overflow
        bool chosen = false; // it can be any number for which the facts about it hold, such as a quotient
    };
    // A calculation whose result may not fit in its type, where it wraps around.
    struct Site {
        Origin origin;
        string type;
        bool described = false, certain = false; // certain: for `values`
        string reason;
        vector<pair<string, string>> values;
    };
    struct Written { // `arrays` is for their lengths
        std::set<pair<string, string>> fields;
        bool arrays = false, elements = false;
        void add(const Written &more) {
            fields.insert(more.fields.begin(), more.fields.end());
            arrays = arrays || more.arrays;
            elements = elements || more.elements;
        }
    };

    const VerifyInput &in;
    // `quick` is for the many questions that decide how the code is followed, and
    // `prover` for those whose answers are reported.
    const Prover &quick, &prover;
    bool helped = false, unaided = false; // whether `prover` changed how the code is followed, and must not
    mutable vector<Atom> atoms;
    mutable vector<Role> roles; // of the atoms
    mutable map<vector<int>, int> products; // the atoms that are products, by factors
    map<Lin, int> same_arrays; // the atoms of same_array(), by the difference of the references
    map<std::tuple<int, bool, uint64_t, int, int, Lin>, int> reals; // floating-point atoms, by what they are made of
    map<string, long long> literals;
    long long objects = kNewObject;
    map<string, const Function *> functions;
    vector<string> c_headers;
    const Expression *ignored = nullptr; // a statement, whose value nothing uses
    map<string, string> labels; // of the examples
    map<string, pair<const Statement *, vector<DeclVar *>>> bodies;
    map<string, vector<const CodeFact *>> facts;
    map<string, Written> written_by;
    mutable size_t work = 0;
    size_t most_work = kMostWork;
    size_t inference = 0; // the work spent on relations
    size_t filling = 0;   // the work spent on the elements of arrays in loops
    bool filled_in = false; // what loops do to them was looked for, and may leave a violation uncertain
    mutable size_t quantified = 0; // questions with universal facts
    mutable size_t path_numbers = 0, report_numbers = 0; // numbers that the solver used, see answer()
    bool thorough = false; // whether to look for relations between loop variables
    bool strict = false;   // a number that may wrap around is not known
    bool exact = false;    // follow only what certainly can happen; see confirm()
    bool doubted = false;  // a clause does not hold on a path that may never be taken
    vector<Site> sites;
    mutable int relied = 0; // State::overflow where a clause was proved or a path was left out
    string statement;      // the location of the one that is executed
    map<string, VarType> narrow; // the units that return an int, a char or a floating-point number
    bool relating = false, simple = false; // what loop_invariants() looks for in inner loops
    bool loops = false;    // the unit has a loop, or a call that tell_all_apart() is for; a second look may prove more
    std::set<string> following; // the methods being followed
    map<string, std::set<string>> mentions; // what assigned() finds in a unit
    Universal *describing = nullptr; // see universal()
    size_t approximated = 0;         // how often a loop or a contract was used instead of what really happens
    std::set<string> weak; // methods called on `this` while its invariants may not hold
    struct Outcome {
        vector<Diagnostic> errors, warnings;
        std::set<string> reported;
        std::set<const ContractSt *> kept;
        std::set<string> kept_requires, kept_invariants; // by clause location, and by type
        vector<Diagnostic> risks; // array indices and divisors, and code that may not end
        // Clauses that are proved if the calculation does not wrap around. With
        // `strict`, clauses that are not proved without knowing its result.
        map<const ContractSt *, std::set<int>> assumed;
        map<int, vector<const ContractSt *>> overflows; // what is reported, by calculation
    } found;
    // A difference of two expressions, where null is 0.
    typedef vector<pair<const Expression *, const Expression *>> Differences;
    typedef vector<pair<int, Lin>> Measures; // the values of some of them, by index
    struct Ending { // what is known about whether a unit returns
        bool complete = false;
        map<string, bool> loops; // whether they end, by location
        vector<Step> calls;      // the recursive ones
        string call_site;        // of the first one
        vector<std::set<string>> paths; // State::needs for each way to return
        vector<Diagnostic> never;       // there is no doubt about these
    } ending;
    map<string, Ending> endings;
    map<string, std::set<string>> callees; // the units that a unit calls
    map<string, int> groups;               // recursive units; those with the same number call each other
    map<string, Differences> unit_measures;
    Measures measures_at_entry; // of the unit

    string unit, unit_type, location;
    int quiet = 0, depth = 0;
    template <class T> struct Kept { // another value until the end of the block
        T &now, before;
        Kept(T &now, T next) : now(now), before(now) { now = next; }
        ~Kept() { now = before; }
    };

    // How calls of the functions in `defined` are followed; see the part about
    // recursive functions. CONTRACT: like those of any other recursive function.
    enum Way { CONTRACT, UNFOLDING, INDUCTION } way = CONTRACT;
    std::set<string> defined, considered; // considered: it is known whether they are in `defined`
    std::set<string> unsure; // those of them whose `ensures` may not hold if nothing checks the calls in their code
    map<string, std::set<string>> reached; // by reachable(), from one unit
    // `requires` that may not hold because an integer wraps around, for calls in
    // the code and for calls in contracts, which nothing checks. With the
    // calculation, or 0 if that is not known.
    std::set<pair<int, const ContractSt *>> in_code, in_contracts;
    std::set<string> visited, open; // open: units with a clause that is not proved; see relies_on()
    struct Claim { // all of these facts never hold together
        vector<Lin> le, ne;
        vector<Application> others, fixed; // the result is an atom; `fixed` has the same arguments for all numbers
    };
    // That the facts of none of the claims hold, for all arguments of a function.
    struct Hypothesis {
        string name;
        vector<int> params; // atoms
        int result = -1;
        vector<Claim> claims;
    };
    const Hypothesis *hypothesis = nullptr; // for the calls that are followed
    map<string, std::set<string>> contract_calls; // the units that a contract calls
    bool supposing = false; // following what may not happen, for a proof by induction
    string root;            // the unit that is checked
    int level = 0, nested = 0, wrapped_at = 0; // wrapped_at: the last answer of may_wrap() that is not 0
    size_t unfolded = 0, inductions = 0;
    // What is being evaluated. A clause may not be there when the program runs,
    // so nothing can be concluded from an array index or a division in it.
    enum Checking { CODE, OWN_CLAUSE, OTHER_CLAUSE } checking = CODE;
    struct Evaluating {
        Checking &now, before;
        Evaluating(Checking &now, Checking next) : now(now), before(now) { now = next; }
        ~Evaluating() { now = before; }
    };

    // ----- Values -----

    int new_atom(const string &tag, long long low, long long high) const {
        atoms.push_back({tag, low, high});
        roles.push_back({});
        return (int)atoms.size() - 1;
    }
    // The atom for the product of two atoms. The same product is the same atom.
    int product_atom(int a, int b) const {
        vector<int> factors;
        for (int id : {a, b}) {
            auto &more = atoms[id].factors;
            if (more.empty()) factors.push_back(id); else factors.insert(factors.end(), more.begin(), more.end());
        }
        if (factors.size() > 4) throw TooComplex();
        std::sort(factors.begin(), factors.end());
        auto known = products.find(factors);
        if (known != products.end()) return known->second;
        const int id = new_atom("", kNoLow, kNoHigh);
        for (int factor : factors) {
            if (atoms[id].tag.empty()) atoms[id].tag = atoms[factor].tag;
            roles[id].loop = roles[id].loop || roles[factor].loop;
        }
        atoms[id].factors = factors;
        return products[factors] = id;
    }
    // Multiplies as if there were no limit. Returns false if that is too complex.
    bool multiply(const Lin &x, const Lin &y, Lin &out) const {
        if (x.terms.size() * y.terms.size() > 16) return false;
        try {
            Lin rest = x;
            rest.constant = 0;
            out = combine(scaled(y, x.constant), rest, y.constant);
            for (auto &a : x.terms)
                for (auto &b : y.terms) out = combine(out, scaled(atom(product_atom(a.first, b.first)), a.second), b.second);
            return true;
        } catch (const TooComplex &) { return false; }
    }
    bool is_product(int id) const { return !atoms[id].factors.empty(); }
    bool has_atom(const Lin &l, int id) const { // also inside of products
        for (auto &term : l.terms) {
            const auto &factors = atoms[term.first].factors;
            if (term.first == id || std::find(factors.begin(), factors.end(), id) != factors.end()) return true;
        }
        return false;
    }
    // Writes the value instead of the atom, also inside of products.
    Lin rewritten(const Lin &l, int id, const Lin &value) const {
        Lin out = replaced(l, id, value);
        for (auto &term : l.terms) {
            const auto factors = atoms[term.first].factors;
            if (std::find(factors.begin(), factors.end(), id) == factors.end()) continue;
            Lin product = number(1), next;
            bool possible = true;
            for (int factor : factors) {
                possible = possible && multiply(product, factor == id ? value : atom(factor), next);
                product = next;
            }
            try { if (possible) out = replaced(out, term.first, product); } catch (const TooComplex &) {} // it is still true
        }
        return out;
    }
    Value unknown(VarType base, const string &type, bool nullable, const string &tag, const TypeInfo &info = {}) {
        Value v;
        v.base = base; v.type = type; v.info = info;
        long long low = kNoLow, high = kNoHigh;
        if (base == VarType::CHAR) { low = -128; high = 127; }
        if (base == VarType::INT) { low = INT_MIN; high = INT_MAX; }
        if (is_reference(base)) {
            low = nullable ? 0 : 1;
            high = tag.empty() && base != VarType::STRING ? kNewObject - 1 : kNoHigh;
        }
        if (base == VarType::STRUCT) v.e = number(objects++);
        else v.e = atom(new_atom(is_float_value(v) ? kFloating : tag, low, high));
        if (is_float_value(v)) atoms.back().real.kind = Real::ANY;
        return v;
    }
    Value unknown(const TypeInfo &t, const string &tag) {
        return unknown(t.base_type, t.type_name, t.is_nullable, tag, t);
    }
    static TypeInfo declared(const DeclVar *d) {
        auto t = d->getTypeInfo();
        t.base_type = d->getType();
        if (t.type_name.empty() || t.base_type == VarType::CLASS) t.type_name = d->getStructName();
        t.is_nullable = d->isNullable();
        return t;
    }
    static Value integer(const Lin &e) { Value v; v.e = e; return v; }

    // ----- Floating-point numbers -----
    //
    // The value of one is always a single atom, whose Atom::real tells how it is
    // made. The same calculation with the same operands is the same atom.

    int real_atom(const Real &r) {
        uint64_t bits;
        std::memcpy(&bits, &r.value, sizeof(bits));
        auto known = reals.insert({{(int)r.kind, r.single, bits, r.a, r.b, r.integer}, 0});
        if (!known.second) return known.first->second;
        const int id = known.first->second = new_atom(kFloating, kNoLow, kNoHigh);
        atoms[id].real = r;
        return id;
    }
    int real_constant(double value) {
        Real r;
        r.kind = Real::CONSTANT; r.value = value;
        return real_atom(r);
    }
    static Value real_value(int id, VarType type = VarType::DOUBLE, int overflow = 0) {
        Value v;
        v.base = type; v.e = atom(id); v.overflow = overflow;
        return v;
    }
    // One that is certainly rounded to `float` if its type is that. Memory that a
    // pointer may refer to can hold any `double` in the VM.
    Value rounded_unknown(Value v) {
        if (v.base == VarType::FLOAT) atoms[v.e.terms.begin()->first].real.single = true;
        return v;
    }
    int rounded(int id) { // to `float`
        const Real &from = atoms[id].real;
        if (from.kind == Real::CONSTANT) return real_constant((double)(float)from.value);
        if (from.kind == Real::ROUNDED || from.single) return id;
        Real r;
        r.kind = Real::ROUNDED; r.a = id; r.size = from.size;
        return real_atom(r);
    }
    // The atom for a number, which is converted if it is an integer. Returns -1
    // for something that is no number.
    int real_of(const Value &v, bool single = false) {
        if (is_float_value(v)) { const int id = v.e.terms.begin()->first; return single ? rounded(id) : id; }
        if (is_reference(v.base) || v.base == VarType::STRUCT) return -1;
        if (v.base == VarType::INFERRED) return real_of(unknown(VarType::DOUBLE, "", false, ""), single);
        if (v.e.is_constant()) return real_constant(single ? (double)(float)v.e.constant : (double)v.e.constant);
        Real r;
        r.kind = Real::INTEGER; r.single = single; r.integer = v.e;
        return real_atom(r);
    }
    // The result of arithmetic where at least one operand is a floating-point number.
    Value calculated(const Expression *e, const Value &x, const Value &y) {
        // -x is -0.0 - x, which changes the sign of every number. 0.0 - 0.0 would not.
        auto difference = dynamic_cast<const SubExp *>(e);
        const int a = difference && difference->negates ? real_constant(-0.0) : real_of(x), b = real_of(y);
        Real r;
        r.kind = dynamic_cast<const AddExp *>(e) ? Real::ADD : dynamic_cast<const SubExp *>(e) ? Real::SUB :
                 dynamic_cast<const MulExp *>(e) ? Real::MUL : dynamic_cast<const DivExp *>(e) ? Real::DIV : Real::ANY;
        const int size = a < 0 || b < 0 ? 0 : atoms[a].real.size + atoms[b].real.size + 1;
        if (a < 0 || b < 0 || r.kind == Real::ANY || size > kMostCalculations) return unknown(VarType::DOUBLE, "", false, "");
        const int overflow = x.overflow ? x.overflow : y.overflow;
        if (atoms[a].real.kind == Real::CONSTANT && atoms[b].real.kind == Real::CONSTANT) {
            const double m = atoms[a].real.value, n = atoms[b].real.value;
            return real_value(real_constant(r.kind == Real::ADD ? m + n : r.kind == Real::SUB ? m - n : r.kind == Real::MUL ? m * n : m / n),
                              VarType::DOUBLE, overflow);
        }
        r.a = a; r.b = b; r.size = size;
        return real_value(real_atom(r), VarType::DOUBLE, overflow);
    }
    // A floating-point number that is stored as an integer, or the opposite, or `double` as `float`.
    Value converted_real(const Value &v, const TypeInfo &t) {
        if (!is_float_type(t.base_type)) { // what does not fit has no defined value
            return unknown(t, kFloating);
        }
        const int id = real_of(v, t.base_type == VarType::FLOAT);
        return id < 0 ? unknown(t, kFloating) : real_value(id, t.base_type, v.overflow);
    }
    string tag_of(const Value &v) const { return v.e.terms.empty() ? "" : atoms[v.e.terms.begin()->first].tag; }
    // A number that is used as an integer.
    Value whole(const Value &v) { return v.base == VarType::INFERRED ? unknown(VarType::LONG, "", true, tag_of(v)) : v; }
    // The value of an assignment to memory that is not followed.
    Value stored(const Value &v, TypeInfo t) {
        if (!is_float_value(v) && !is_float_type(t.base_type)) return v;
        if (is_float_type(t.base_type)) t.base_type = VarType::DOUBLE; // any value of a `float` is one
        Value n = converted_real(unknown(VarType::DOUBLE, "", false, ""), t);
        if (n.base == VarType::LONG) n.base = VarType::INFERRED; // also where the type is not known
        return n;
    }
    // Follows a comparison with a floating-point number. `op` is as in split().
    void split_real(const State &s, const Value &a, const Value &b, int op, States &yes, States &no) {
        const int x = real_of(a), y = real_of(b);
        string why = kFloating;
        for (auto v : {&a, &b}) if (v->base == VarType::INFERRED) why = tag_of(*v);
        for (bool holds : {true, false}) {
            State state = s;
            blur(state, why); // what is found here is never certain
            rely(state, a); rely(state, b);
            const auto kind = op == 3 ? RealFact::LT : op == 4 ? RealFact::LE : RealFact::EQ;
            if (x >= 0 && y >= 0 && !assume_real(state, {kind, x, y, holds != (op == 2)})) continue;
            (holds ? yes : no).push_back(state);
        }
    }
    bool assume_real(State &s, const RealFact &fact) const {
        if (std::find(s.reals.begin(), s.reals.end(), fact) != s.reals.end()) return true;
        s.reals.push_back(fact);
        return possible(s, combine(atom(fact.a), atom(fact.b), 1)) || left_out(s);
    }

    // What the variable `name` of the unit holds. Writes through pointers are
    // not followed, so one whose address is taken anywhere in the unit has
    // another unknown value each time it is read.
    Value local(const string &name, Value v) {
        auto &names = mentioned(unit);
        v.shared = names.count("&" + name) || (v.base == VarType::STRUCT && names.count("&" + name + "."));
        return v;
    }

    // ----- Constraints -----

    Condition condition(const State &s) const { return Condition(atoms, s); }
    // For questions that decide how the code is followed. There can be very many.
    Verdict ask(Condition c) const {
        count_question(c);
        if (!c.known.universals.empty() && ++quantified > kMostQuantified) c.ignores_universals = true;
        return answer(quick, c, path_numbers);
    }
    // For those whose answers are reported.
    Verdict report(Condition c) const { return answer(prover, c, report_numbers); }
    // The two do not use up the numbers of each other.
    Verdict answer(const Prover &prover, Condition &c, size_t &used) const {
        const size_t before = linear::numbers_used();
        c.brief = used > kMostNumbers;
        const auto verdict = prover.prove(c);
        used += linear::numbers_used() - before;
        return verdict;
    }
    // Following recursive functions can take more questions than other work, and those with products are slow.
    void count_question(const Condition &c) const {
        if (way == CONTRACT) return;
        size_t products = 0;
        for (auto &l : c.known.le) for (auto &term : l.terms) products += is_product(term.first);
        work += kQuestion * (1 + std::min<size_t>(products, 10));
    }
    // Whether the state is possible, as far as the facts about the atoms of `about` tell.
    bool possible(const State &s, const Lin &about) const {
        auto c = condition(s);
        c.subject = atoms_in(about);
        c.wants_example = false;
        return ask(c).kind != Verdict::PROVED;
    }
    // Two objects may become the same one, which has each field only once. `twice`
    // gets both values of such fields.
    void substitute(State &s, int id, const Lin &value, vector<pair<Value, Value>> *twice = nullptr) const {
        auto has = [&](const Lin &l) { return has_atom(l, id); };
        auto change = [&](Value &v) { if (has(v.e)) v.e = rewritten(v.e, id, value); };
        // Only what has the atom is changed, so that the rest stays shared with other states.
        for (auto values : {&s.vars, &s.entry})
            if (std::any_of(values->begin(), values->end(), [&](auto &v) { return has(v.second.e); }))
                for (auto &v : values->change()) change(v.second);
        change(s.result);
        if (std::any_of(s.heap.begin(), s.heap.end(), [&](auto &entry) { return has(entry.first.object) || has(entry.second.e); })) {
            map<Slot, Value> heap;
            for (auto &entry : s.heap) {
                Slot slot = entry.first;
                slot.object = rewritten(slot.object, id, value);
                auto place = heap.emplace(slot, entry.second);
                Value &now = place.first->second;
                if (!place.second) {
                    if (twice && !(slot.object == Lin())) twice->push_back({now, entry.second}); // null has no fields
                    now = entry.second;
                }
                change(now);
            }
            s.heap = heap;
            if (twice) for (auto &both : *twice) change(both.second);
        }
        if (std::any_of(s.valid.begin(), s.valid.end(), has)) {
            std::set<Lin> valid;
            for (auto &l : s.valid) valid.insert(rewritten(l, id, value));
            s.valid = valid;
        }
        for (auto facts : {&s.le, &s.ne})
            if (std::any_of(facts->begin(), facts->end(), has))
                for (auto &l : facts->change()) if (has(l)) l = rewritten(l, id, value);
        std::shared_ptr<Accesses> elements; // a copy, if something changes
        for (size_t i = 0; s.elements && i < s.elements->size(); ++i)
            for (auto part : {&ElementAccess::array, &ElementAccess::index, &ElementAccess::value}) {
                const Lin &l = (*s.elements)[i].*part, changed = rewritten(l, id, value);
                if (changed == l) continue;
                if (!elements) elements = std::make_shared<Accesses>(*s.elements);
                (*elements)[i].*part = changed;
            }
        if (elements) s.elements = elements;
        for (auto &call : s.applied) {
            for (auto &arg : call.args) arg = rewritten(arg, id, value);
            change(call.result);
        }
    }
    // These return false when the state becomes impossible.
    bool assume_le(State &s, const Lin &l) const {
        if (l.is_constant()) return l.constant <= 0 || left_out(s);
        s.le.push_back(l);
        return possible(s, l) || left_out(s);
    }
    bool assume_ne(State &s, const Lin &l) const {
        if (l.is_constant()) return l.constant != 0 || left_out(s);
        s.ne.push_back(l);
        return possible(s, l) || left_out(s);
    }
    bool assume_eq(State &s, const Lin &l) const { return can_equal(s, l) || left_out(s); }
    bool left_out(const State &s) const {
        if (s.overflow && !relied) relied = s.overflow;
        return false;
    }
    bool can_equal(State &s, const Lin &l) const {
        if (l.is_constant()) return l.constant == 0;
        // An iteration may skip the number that it is compared with, so the
        // variable must stay something that is not known.
        for (auto &term : l.terms)
            if (s.uncertain && roles[term.first].loop) {
                s.le.push_back(l);
                return assume_le(s, scaled(l, -1));
            }
        int chosen = -1;
        std::set<int> inside; // factors, which cannot be written as something with themselves
        for (auto &term : l.terms) inside.insert(atoms[term.first].factors.begin(), atoms[term.first].factors.end());
        for (bool product : {false, true}) // prefer to get rid of what is not known
            for (auto &term : l.terms)
                if (chosen < 0 || (is_product(chosen) == product && atoms[chosen].tag.empty()))
                    if (std::abs(term.second) == 1 && is_product(term.first) == product && !inside.count(term.first)) chosen = term.first;
        if (chosen < 0) {
            s.le.push_back(l);
            return assume_le(s, scaled(l, -1));
        }
        Lin rest = l;
        long long sign = rest.terms.at(chosen);
        rest.terms.erase(chosen);
        Lin value = scaled(rest, -sign);
        vector<pair<Value, Value>> twice;
        substitute(s, chosen, value, &twice);
        // Values computed before this still use the atom.
        Lin same = combine(atom(chosen), value, -1);
        s.le.push_back(same);
        s.le.push_back(scaled(same, -1));
        s.replaced_.change().insert(chosen);
        if (atoms[chosen].low > kNoLow) s.le.push_back(combine(number(atoms[chosen].low), value, -1));
        if (atoms[chosen].high < kNoHigh) s.le.push_back(combine(number(-atoms[chosen].high), value, 1));
        if (value.is_constant() && (value.constant < atoms[chosen].lowest() || value.constant > atoms[chosen].highest())) return false;
        return possible(s, value.is_constant() ? l : value) && same_fields(s, twice);
    }
    // Assumes that the two values of each field are the same. They are fields of one object, so
    // this is not something that a clause assumes: judge() leaves these facts out.
    bool same_fields(State &s, const vector<pair<Value, Value>> &twice) const {
        for (auto &both : twice) {
            if (no_integer(both.first) || no_integer(both.second)) continue;
            Lin difference;
            try { difference = combine(both.first.e, both.second.e, -1); } catch (const TooComplex &) { continue; }
            if (difference == Lin()) continue;
            rely(s, both.first); rely(s, both.second);
            const size_t before = s.le.size();
            if (!can_equal(s, difference)) return false;
            for (size_t i = before; i < s.le.size(); ++i) s.implied.change().insert(s.le[i]);
        }
        return true;
    }
    bool always_le(const State &s, const Lin &l) const {
        if (l.is_constant()) return l.constant <= 0;
        auto c = condition(s); // only a question, which does not depend on State::overflow
        c.against.le.push_back(combine(number(1), l, -1));
        c.wants_example = false;
        return ask(c).kind == Verdict::PROVED;
    }
    bool always_zero(const State &s, const Lin &l) const { return always_le(s, l) && always_le(s, scaled(l, -1)); }
    // What is known to be 0 among the constraints on the atoms of `about`.
    vector<Lin> zeros(const State &s, const vector<Lin> &about) const {
        auto c = condition(s);
        for (auto &l : about) for (auto &term : l.terms) c.subject.insert(term.first);
        auto ids = c.subject;
        vector<Lin> rows, unused;
        relevant(c, ids, rows, unused);
        return equalities(rows);
    }
    // The constant that an expression is equal to, or the expression itself.
    Lin settled(const State &s, const Lin &l) const {
        if (l.is_constant() || !s.uncertain) return l;
        Lin rest = l;
        Relation scale{atom(0), Lin()};
        Elimination(zeros(s, {l})).reduce(rest, scale);
        long long factor = scale.of.terms.at(0);
        return rest.is_constant() && rest.constant % factor == 0 ? number(rest.constant / factor) : l;
    }
    static void blur(State &s, const string &why) { if (s.vague.empty()) s.vague = why; }

    // ----- The size of integers -----

    static long long most(VarType type) { return type == VarType::INT ? INT_MAX : type == VarType::CHAR ? 127 : LLONG_MAX; }
    // Whether the number always fits in the type.
    Condition fits(const State &s, const Lin &e, VarType type) const {
        auto c = condition(s);
        c.range = Range{e, -most(type) - 1, most(type)};
        return c;
    }
    // Where an expression is, and its source text.
    void locate(const Expression *e, string &location, string &text) const {
        auto take = [&](auto x) { if (x) { location = x->location; text = x->text; } };
        take(dynamic_cast<const AddExp *>(e)); take(dynamic_cast<const SubExp *>(e)); take(dynamic_cast<const MulExp *>(e));
        take(dynamic_cast<const DivExp *>(e)); take(dynamic_cast<const ModExp *>(e));
        if (text.empty() && e) text = path_of(e);
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) text = x->getId() + "()";
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) text = x->getMethodName() + "()";
        if (location.empty() && checking == CODE) location = statement;
    }
    static bool same_site(const Site &a, const Site &b) {
        return a.origin.location == b.origin.location && a.origin.text == b.origin.text && a.type == b.type &&
               (a.origin.target == b.origin.target || !a.origin.location.empty());
    }
    // Returns 0 if the number always fits in the type. Otherwise returns the
    // calculation as an index of `sites` + 1.
    int may_wrap(State &s, const Lin &e, VarType type, const Expression *from) {
        auto c = fits(s, e, type);
        auto verdict = relating || simple ? ask(c) : answer(unaided ? quick : prover, c, report_numbers);
        if (verdict.kind == Verdict::PROVED) {
            helped = helped || verdict.second;
            return 0;
        }
        // Near the limits of `long`, the numbers are often too large for the prover.
        if (type == VarType::LONG && verdict.kind == Verdict::UNPROVED) {
            auto smaller = c;
            smaller.range = Range{e, -kFarFromLimits, kFarFromLimits};
            if (ask(smaller).kind == Verdict::PROVED) return 0;
        }
        Site site;
        site.origin.target = label_of(unit);
        site.type = type == VarType::INT ? "int" : type == VarType::CHAR ? "char" : "long";
        locate(from, site.origin.location, site.origin.text);
        size_t at = 0;
        while (at < sites.size() && !same_site(sites[at], site)) at++;
        if (at == sites.size()) sites.push_back(site);
        wrapped_at = (int)at + 1;
        // What is assumed about a loop while looking for its invariants may be wrong.
        if (!sites[at].certain && !relating && !simple && !exact && !supposing) {
            describe(c, s);
            verdict = concluded(c, s, verdict);
            if (verdict.kind == Verdict::VIOLATED) {
                vector<pair<string, Value>> values;
                sites[at].certain = true;
                if (from) show(s, values, from);
                for (auto &v : values) {
                    if (no_integer(v.second) || is_reference(v.second.base)) continue;
                    const string n = number_in(v.second, verdict.example);
                    if (!n.empty()) sites[at].values.push_back({v.first, n});
                }
            } else if (!sites[at].described) {
                sites[at].reason = verdict.reason;
            }
            sites[at].described = true;
        }
        return (int)at + 1;
    }
    // The result of such a calculation, when nothing is assumed about it.
    Value wrapped(int site, const TypeInfo &t, string tag) {
        auto &at = sites[site - 1];
        if (tag.empty()) tag = (at.origin.text.empty() ? "a number" : "'" + at.origin.text + "'") + " may not fit in " + at.type;
        Value v = unknown(t, tag);
        roles[v.e.terms.begin()->first].site = site;
        return v;
    }
    // A value stored in a variable or field of a type, or returned as one.
    Value converted(State &s, Value v, const TypeInfo &t, const Expression *from = nullptr) {
        if (is_float_value(v) || is_float_type(t.base_type)) return converted_real(v, t);
        if (t.base_type == VarType::INFERRED) { // the variable may hold integers only, or not
            const string tag = v.base == VarType::INFERRED ? tag_of(v) : "";
            return unknown(t, tag.empty() ? "the type of the result of a C function is not known" : tag);
        }
        if (v.base == VarType::INFERRED && (t.base_type == VarType::INT || t.base_type == VarType::CHAR || t.base_type == VarType::LONG))
            return unknown(t, tag_of(v)); // it is an integer from here on
        if (t.base_type == VarType::INT || t.base_type == VarType::CHAR) {
            string tag;
            for (auto &term : v.e.terms) if (tag.empty() && !s.replaced_.count(term.first)) tag = atoms[term.first].tag;
            // A loop variable is like a parameter: only the calculation can be too large.
            bool counted = thorough;
            for (auto &term : v.e.terms) counted = counted && roles[term.first].loop;
            if (v.e.terms.size() == 1 && v.e == atom(v.e.terms.begin()->first) && !tag.empty() && !counted) {
                if (ask(fits(s, v.e, t.base_type)).kind != Verdict::PROVED) return unknown(t, tag);
            } else if (!v.overflow) { // otherwise this is not the first one
                int site = may_wrap(s, v.e, t.base_type, from);
                if (site && strict) return wrapped(site, t, tag);
                v.overflow = site;
            }
        }
        if (t.base_type == VarType::STRUCT) return copied(s, v);
        v.base = t.base_type;
        if (t.base_type == VarType::CLASS || t.base_type == VarType::ARRAY) { v.type = t.type_name; v.info = t; }
        return v;
    }
    // Numbers are combined as `long`, whatever their types are.
    Value arithmetic(State &s, const Value &a, const Value &b, const Lin &e, const Expression *from) {
        Value v = integer(e);
        v.overflow = a.overflow ? a.overflow : b.overflow;
        if (v.overflow) return v;
        v.overflow = may_wrap(s, e, VarType::LONG, from);
        if (!v.overflow || !strict) return v;
        TypeInfo t;
        t.base_type = VarType::LONG;
        return wrapped(v.overflow, t, "");
    }
    static void rely(State &s, const Value &v) { if (!s.overflow) s.overflow = v.overflow; }

    // ----- Fields -----

    static const vector<FieldInfo> *fields_of(const string &type) {
        auto s = g_struct_defs.find(type);
        if (s != g_struct_defs.end()) return &s->second.fields;
        auto c = g_class_defs.find(type);
        return c == g_class_defs.end() ? nullptr : &c->second.fields;
    }
    static TypeInfo field_type(const FieldInfo &f) {
        auto t = f.type_info;
        t.base_type = f.type; t.is_nullable = f.is_nullable;
        if (f.type == VarType::CLASS || f.type == VarType::STRUCT) t.type_name = f.struct_name;
        return t;
    }
    bool same_possible(const State &s, const Lin &a, const Lin &b) const {
        State equal = s;
        return can_equal(equal, combine(a, b, -1)) || (equal.overflow && !s.overflow); // it may only be impossible without a limit
    }
    // A struct value has no owner type: its slots belong to the object it is in.
    static Slot slot_of(const Value &object, const string &field) {
        return {object.e, object.base == VarType::STRUCT ? object.holder : object.type, object.prefix + field};
    }
    Value read_slot(State &s, const Slot &slot, const TypeInfo &t) {
        auto it = s.heap.find(slot);
        if (it != s.heap.end()) return it->second;
        string tag;
        for (auto &entry : s.heap)
            if (entry.first.path == slot.path && !(entry.first.object == slot.object) &&
                !(entry.first.owner.empty() && slot.owner.empty()) && same_possible(s, entry.first.object, slot.object))
                tag = "two references may be to the same object";
        auto lost = s.lost.find(pair<string, string>(slot.owner, slot.path.substr(0, slot.path.find('.'))));
        if (tag.empty() && lost != s.lost.end()) tag = lost->second;
        return s.heap.change()[slot] = unknown(t, tag);
    }
    Value read_field(State &s, const Value &object, const string &name) {
        auto fields = fields_of(object.type);
        if (fields) for (auto &f : *fields) {
            if (f.name != name) continue;
            auto t = field_type(f);
            if (f.type == VarType::STRUCT) {
                Value v;
                v.base = VarType::STRUCT; v.type = f.struct_name; v.e = object.e; v.prefix = object.prefix + name + ".";
                v.holder = object.base == VarType::STRUCT ? object.holder : object.type;
                return v;
            }
            if (f.is_weak) return unknown(t, "a weak reference can become null");
            return read_slot(s, slot_of(object, name), t);
        }
        throw TooComplex();
    }
    void write_slot(State &s, const Slot &slot, const Value &value) {
        map<Slot, Value> changed{{slot, value}};
        if (slot.object.is_constant() || !slot.owner.empty())
            for (auto &entry : s.heap)
                if (entry.first.path == slot.path && !(entry.first.object == slot.object) &&
                    !(entry.first.object.is_constant() && slot.object.is_constant()) &&
                    same_possible(s, entry.first.object, slot.object))
                    changed[entry.first] = unknown(entry.second.base, entry.second.type, true, "two references may be to the same object",
                                                   entry.second.info);
        for (auto &entry : changed) s.heap.change()[entry.first] = entry.second;
    }
    void write_field(State &s, const Value &object, const string &name, const Value &value) {
        auto fields = fields_of(object.type);
        if (fields) for (auto &f : *fields)
            if (f.name == name && f.type == VarType::STRUCT) {
                Value target = read_field(s, object, name);
                copy_fields(s, value, target);
                return;
            }
        write_slot(s, slot_of(object, name), value);
    }
    void copy_fields(State &s, const Value &from, const Value &to) {
        for (auto &f : *fields_of(from.type)) write_field(s, to, f.name, read_field(s, from, f.name));
    }
    // Nothing is known about the fields of a struct value, for the reason in the tag.
    void forget_fields(State &s, const Value &object, const string &tag) {
        auto fields = fields_of(object.type);
        if (!fields) throw TooComplex();
        for (auto &f : *fields) {
            if (f.type == VarType::STRUCT) forget_fields(s, read_field(s, object, f.name), tag);
            else s.heap.change()[slot_of(object, f.name)] = unknown(field_type(f), tag);
        }
    }
    Value copied(State &s, const Value &v) {
        Value copy = v;
        copy.e = number(objects++);
        copy.prefix.clear();
        copy.holder.clear();
        copy_fields(s, v, copy);
        return copy;
    }
    static Slot length_of(const Value &array) { return {array.e, "Array", "length"}; }
    // The size of a local array such as `int[10]`, which never changes.
    static Slot size_of(const Value &array) { return {array.e, "Array", "[size]"}; }
    Value read_length(State &s, const Value &array) {
        auto slot = length_of(array);
        if (!s.heap.count(slot)) {
            TypeInfo t;
            t.base_type = VarType::INT;
            auto v = read_slot(s, slot, t);
            assume_le(s, scaled(v.e, -1));
            return s.heap.change()[slot] = v;
        }
        return s.heap.at(slot);
    }
    // For code and clauses that use the length as a number. That there is no memory for more
    // elements is only assumed here, and not when the length changes: it has to do with whether
    // arrays are the same, and would leave violations uncertain that do not.
    Value used_length(State &s, const Value &array) {
        const Value v = read_length(s, array);
        const Lin most = combine(v.e, number(INT_MAX), -1);
        if (!v.e.is_constant() && (v.e.constant > 0 || v.e.terms.size() > 1) &&
            std::find(s.le.begin(), s.le.end(), most) == s.le.end()) s.le.push_back(most);
        return v;
    }
    // How a contract can name the array: a parameter, a field of `this`, or "".
    static string array_name(const State &s, const Lin &array) {
        for (auto &v : s.entry)
            if (v.second.base == VarType::ARRAY && v.second.e == array && v.first.find('$') == string::npos) return v.first;
        auto self = s.entry.find("this");
        if (self != s.entry.end())
            for (auto &entry : s.heap)
                if (entry.second.base == VarType::ARRAY && entry.second.e == array && entry.first.object == self->second.e &&
                    entry.first.owner == self->second.type) return "this." + entry.first.path;
        return "";
    }
    static Lin either_way(const Lin &difference) { return std::min(difference, scaled(difference, -1)); }
    // 1 if two arrays are the same one, and otherwise 0. The same question is the
    // same atom, so that both cases are told apart without following each of them.
    Lin same_array(const State &s, const Lin &a, const Lin &b) {
        const Lin d = combine(a, b, -1);
        auto known = same_arrays.insert({either_way(d), 0});
        if (known.second) {
            const string x = array_name(s, a), y = array_name(s, b);
            string tag = "two references may be to the same object";
            if (!x.empty() && !y.empty()) tag += ", unless a contract requires '" + std::min(x, y) + " != " + std::max(x, y) + "'";
            known.first->second = new_atom(tag, 0, 1);
        }
        return atom(known.first->second);
    }
    // The state where the difference of two references is 0, or is not. Returns false if that is impossible.
    bool assume_same(State &s, const Lin &difference, bool same) const {
        auto known = same_arrays.find(either_way(difference));
        if (known != same_arrays.end()) substitute(s, known->second, number(same)); // it follows, so this is no fact of its own
        return same ? assume_eq(s, difference) : assume_ne(s, difference);
    }
    // Whether two arrays may be the same one. If not, their lengths may be what shows it. They may
    // become equal later, so that is kept as a fact.
    bool may_be_same(State &s, const Lin &a, const Lin &b) const {
        if (a.is_constant() && b.is_constant()) return a == b;
        const Lin d = either_way(combine(a, b, -1));
        if (std::any_of(s.ne.begin(), s.ne.end(), [&](const Lin &l) { return either_way(l) == d; })) return false;
        if (same_possible(s, a, b)) return true;
        s.ne.push_back(d);
        s.implied.change().insert(d);
        return false;
    }
    // Whether two lengths can surely be equal, as nothing is known about them but that they are not
    // negative. Then all numbers in the difference can be 0, or one of them is the rest.
    bool surely_equal(const State &s, const Lin &difference) const {
        const long long rest = difference.constant;
        bool found = rest == 0;
        for (auto &term : difference.terms) {
            const Atom &a = atoms[term.first];
            if (is_product(term.first) || a.lowest() > 0 || a.highest() < 0) return false;
            found = found || (std::abs(term.second) == 1 && (term.second < 0) == (rest > 0) && a.highest() >= std::abs(rest));
        }
        auto about = [&](const Lin &l) {
            if (l.constant == 0 && l.terms.size() == 1 && l.terms.begin()->second < 0) return false;
            return std::any_of(difference.terms.begin(), difference.terms.end(), [&](auto &term) { return has_atom(l, term.first); });
        };
        return found && std::none_of(s.le.begin(), s.le.end(), about) && std::none_of(s.ne.begin(), s.ne.end(), about);
    }
    // Keeps which of the arrays are not the same one, before their lengths change.
    void tell_apart(State &s, const vector<pair<Lin, Lin>> &arrays) const { // and their lengths
        size_t questions = kMostCompared;
        for (size_t i = 0; i < arrays.size(); ++i)
            for (size_t j = 0; j < i && questions; ++j) {
                if (arrays[i].first.is_constant() && arrays[j].first.is_constant()) continue;
                if (surely_equal(s, combine(arrays[i].second, arrays[j].second, -1))) continue;
                may_be_same(s, arrays[i].first, arrays[j].first);
                --questions;
            }
    }
    // The same before a loop or a call, which may change all lengths. This takes time, so it is
    // left for when something is not proved without it; see check_unit().
    void tell_all_apart(State &s) {
        vector<pair<Lin, Lin>> arrays;
        for (auto &entry : s.heap)
            if (entry.first.owner == "Array" && entry.first.path == "length") arrays.push_back({entry.first.object, entry.second.e});
        if (arrays.size() < 2) return;
        loops = true;
        if (thorough) tell_apart(s, arrays);
    }
    // Adds `change` to the length of the array, and to those of others if they are the same one.
    void resize(State &s, const Value &array, const Lin &change) {
        map<Slot, Value> changed;
        vector<pair<Lin, Lin>> others; // and their lengths
        for (auto &entry : s.heap) {
            const Slot &other = entry.first;
            if (other.owner != "Array" || other.path != "length") continue;
            Lin more = change;
            if (!(other.object == array.e)) {
                if (!may_be_same(s, other.object, array.e)) continue;
                if (!multiply(same_array(s, other.object, array.e), change, more)) throw TooComplex();
                others.push_back({other.object, entry.second.e});
            }
            (changed[other] = entry.second).e = combine(entry.second.e, more, 1);
        }
        tell_apart(s, others);
        for (auto &entry : changed) s.heap.change()[entry.first] = entry.second;
    }

    // ----- Elements of arrays -----
    //
    // State::elements lists what was read and written. A value that the code
    // reads is taken from there if it is certainly the same element. Otherwise
    // it is a new atom, and the list lets a prover tell the cases apart.

    // Fractions and structs in arrays are not followed.
    static bool followed(const TypeInfo &element) {
        const VarType t = element.base_type;
        return t == VarType::CHAR || t == VarType::INT || t == VarType::LONG || is_reference(t);
    }
    // Arrays of references and of numbers cannot be converted into each other, and
    // neither can those of other kinds of references. Those of different integers
    // can only be the same through a pointer, such as a `pointer<long[]>` to a
    // variable of type `int[]`. Returns 0 if it is not known which elements the
    // array has.
    static int memory_of(const Value &array) {
        if (array.info.generic_args.empty()) return 0;
        const VarType t = array.info.get_element_type().base_type;
        return is_reference(t) ? 2 + (int)t : 1;
    }
    static int width_of(const TypeInfo &element) {
        return element.base_type == VarType::CHAR ? 1 : element.base_type == VarType::INT ? 4 : 8;
    }
    static bool has_reads(const Universal &fact) {
        for (auto &one : fact.never) if (!one.reads.empty()) return true;
        return false;
    }
    // Whether the fact never sees the same array with elements of another size.
    static bool same_width(const Universal &fact, const ElementAccess &access) {
        for (auto &one : fact.never) for (auto &read : one.reads) if (read.memory == access.memory && read.width != access.width) return false;
        return true;
    }
    static void remember(State &s, const ElementAccess &access) {
        auto elements = s.elements ? std::make_shared<Accesses>(*s.elements) : std::make_shared<Accesses>();
        for (auto &known : s.universals)
            if (access.kind != ElementAccess::LOSE && !same_width(*known.fact, access)) known.usable = false;
        if (elements->size() >= kMostAccesses) { // nothing is known from before the first one
            for (auto &known : s.universals) {
                if (known.position > 0) known.position--;
                else if (elements->front().kind != ElementAccess::READ && has_reads(*known.fact)) known.usable = false;
            }
            elements->erase(elements->begin());
        }
        elements->push_back(access);
        s.elements = elements;
    }
    static void lose(State &s, const pair<string, string> &field, const string &tag) {
        auto known = s.lost.find(field);
        if (known == s.lost.end() || known->second != tag) s.lost.change()[field] = tag;
    }
    // Nothing is known about any element, for the reason in the tag.
    static void forget_elements(State &s, const string &tag) {
        s.elements = nullptr;
        for (auto &known : s.universals) {
            known.position = 0;
            if (has_reads(*known.fact)) known.usable = false;
        }
        lose(s, {"Array", "[]"}, tag);
    }
    enum Place { SAME, DIFFERENT, UNCLEAR };
    Place compare(const State &s, const ElementAccess &access, const Lin &array, const Lin &index, size_t &questions) const {
        try {
            const Lin a = combine(array, access.array, -1);
            const Lin i = access.kind == ElementAccess::LOSE ? Lin() : combine(index, access.index, -1);
            if ((a.is_constant() && a.constant) || (i.is_constant() && i.constant)) return DIFFERENT;
            if (a.is_constant() && i.is_constant()) return SAME;
            if (!questions) return UNCLEAR;
            questions--;
            auto c = condition(s);
            c.against.le = {a, scaled(a, -1), i, scaled(i, -1)};
            // Another read only matters if it is certainly the same element.
            if (access.kind != ElementAccess::READ && ask(c).kind == Verdict::PROVED) return DIFFERENT;
            return always_zero(s, a) && always_zero(s, i) ? SAME : UNCLEAR;
        } catch (const TooComplex &) { return UNCLEAR; }
    }
    Value read_element(State &s, const Value &array, const Value &index, const TypeInfo &t, const string &text) {
        if (array.base != VarType::ARRAY || !followed(t) || !memory_of(array) || is_reference(index.base) || no_integer(index))
            return unknown(t, "the elements of arrays are not followed");
        ElementAccess read{ElementAccess::READ, array.e, index.e, {}, memory_of(array), width_of(t), array.overflow ? array.overflow : index.overflow};
        string tag;
        bool mixed = false;
        size_t questions = kMostCompared;
        const auto elements = s.elements;
        for (size_t i = elements ? elements->size() : 0; i-- > 0;) {
            const ElementAccess &access = (*elements)[i];
            if (access.memory != read.memory) continue;
            if (!tag.empty()) questions = 0; // the value is not known anyway
            const Place place = compare(s, access, array.e, index.e, questions);
            const bool found = place == SAME && access.kind != ElementAccess::LOSE && access.width == read.width && tag.empty() && !mixed;
            // Without a limit for integers, it may have been another element.
            if (!s.overflow) s.overflow = read.overflow || found ? read.overflow : access.overflow;
            if (place == DIFFERENT) continue;
            if (access.kind == ElementAccess::LOSE) {
                if (tag.empty()) tag = "'remove' may have moved the elements of an array";
                continue;
            }
            // Through a pointer, `int[]` may be used as `long[]`, with values that do not fit in an `int`.
            if (access.width != read.width) { mixed = true; continue; }
            if (found) {
                Value v;
                v.e = access.value; v.base = t.base_type; v.type = t.type_name; v.info = t; v.overflow = access.overflow;
                return v;
            }
            if (access.kind == ElementAccess::WRITE && tag.empty())
                tag = combine(array.e, access.array, -1) == Lin() ? "two indices of an array may be the same" : "two references may be to the same array";
        }
        auto reason = s.lost.find(pair<string, string>("Array", "[]"));
        if (mixed) tag = "the array is also used with elements of another type";
        if (tag.empty() && reason != s.lost.end()) tag = reason->second;
        if (tag.empty()) tag = text.empty() ? "the value of an element is not known" : "the value of '" + text + "' is not known";
        Value v = unknown(t, tag);
        if (mixed) { // and it may not even fit in the type
            auto &limits = atoms[v.e.terms.begin()->first];
            limits.low = kNoLow; limits.high = kNoHigh;
            return v;
        }
        read.value = v.e;
        remember(s, read);
        return v;
    }
    void write_element(State &s, const Value &array, const Value &index, const Value &value, const TypeInfo &t, const Expression *from) {
        if (t.base_type == VarType::FLOAT || t.base_type == VarType::DOUBLE || t.base_type == VarType::STRUCT) return;
        if (!followed(t) || !memory_of(array)) return forget_elements(s, "the type of the elements of an array is not known");
        if (is_reference(index.base) || no_integer(index)) return forget_elements(s, "the index of an element is not known");
        const Value v = converted(s, value, t, from);
        remember(s, {ElementAccess::WRITE, array.e, index.e, v.e, memory_of(array), width_of(t), array.overflow ? array.overflow : index.overflow ? index.overflow : v.overflow});
    }

    // Follow the case where the object is one whose field is already known, and
    // the case where it is another one. `pinned` is the variable that has it.
    void separate(const State &s, const string &pinned, const string &member, States &out) {
        const Value &object = s.vars.at(pinned);
        auto slot = slot_of(object, member);
        for (auto &entry : s.heap) {
            auto &other = entry.first;
            if (other.owner != slot.owner || other.object == slot.object || (slot.object.is_constant() && other.object.is_constant()) ||
                !(other.path == slot.path || other.path.compare(0, slot.path.size() + 1, slot.path + ".") == 0)) continue;
            Lin difference = combine(slot.object, other.object, -1);
            State same = s, different = s;
            if (!assume_eq(same, difference)) continue;
            for (auto &term : difference.terms) if (same.doubt.empty()) same.doubt = different.doubt = atoms[term.first].tag;
            separate(same, pinned, member, out);
            if (assume_ne(different, difference)) separate(different, pinned, member, out);
            return limit(out.size());
        }
        out.push_back(s);
    }
    // The state of an object that this unit can rely on.
    States with_invariants(State s, const Value &object) {
        if (object.base != VarType::CLASS && object.base != VarType::STRUCT) return {s};
        auto info = in.contracts.find(object.type + ".constructor");
        if (info == in.contracts.end() || info->second.exit.empty() || object.type == unit_type || !object.prefix.empty() ||
            s.valid.count(object.e)) return {s};
        s.valid.change().insert(object.e);
        return assuming({s}, info->second.exit, {{"this", object}});
    }

    // ----- Effects of calls -----

    vector<string> units_behind(const string &type, const string &name) const {
        if (type.empty() || g_struct_defs.count(type)) return {type.empty() ? name : type + "." + name};
        vector<string> units;
        for (auto &entry : g_class_defs) {
            auto &c = entry.second;
            if (c.is_trait || !(c.name == type || c.traits.count(type))) continue;
            auto method = c.getMethod(name);
            if (method) units.push_back(method->class_name + "." + name);
        }
        return units;
    }
    string label_of(const string &name) const { return labels.count(name) ? labels.at(name) : name; }
    // Using an object is not the same as making one.
    bool constructs(const string &name, const string &type) {
        auto body = bodies.find(name);
        if (body == bodies.end() || g_struct_defs.count(type)) return true;
        return mentioned(name).count("()" + type) > 0;
    }
    const std::set<string> &mentioned(const string &name) {
        auto known = mentions.find(name);
        if (known == mentions.end()) {
            known = mentions.insert({name, {}}).first;
            auto body = bodies.find(name);
            if (body != bodies.end()) assigned(body->second.first, known->second);
        }
        return known->second;
    }
    // Nothing but these methods changes the length of an array.
    static bool resizes(const std::set<string> &names) { return names.count("()push") || names.count("()remove"); }
    static bool stores(const std::set<string> &names) { return names.count("[]=") || resizes(names); }
    const Written &written(const string &start) {
        auto known = written_by.find(start);
        if (known != written_by.end()) return known->second;
        Written w;
        std::set<string> seen{start};
        vector<string> pending{start};
        while (!pending.empty()) {
            string name = pending.back();
            pending.pop_back();
            auto it = facts.find(name);
            if (it == facts.end()) continue;
            for (auto fact : it->second) {
                vector<string> next;
                if (fact->kind == CodeFact::WRITE_FIELD || fact->kind == CodeFact::FIELD_CALL) w.fields.insert({fact->type, fact->name});
                if (fact->kind == CodeFact::IMPURE && fact->name == "changes a field or an array") {
                    w.arrays = w.arrays || !bodies.count(name) || resizes(mentioned(name));
                    w.elements = w.elements || !bodies.count(name) || stores(mentioned(name));
                }
                // A C function may have a pointer to an element.
                if (fact->kind == CodeFact::USE_FUNCTION && !bodies.count(fact->name)) w.elements = true;
                if (fact->kind == CodeFact::USE_FUNCTION) next = {fact->name};
                if (fact->kind == CodeFact::CALL_METHOD) next = units_behind(fact->type, fact->name);
                if (fact->kind == CodeFact::USE_TYPE && constructs(name, fact->type)) next = {fact->type + ".constructor"};
                for (auto &n : next) if (seen.insert(n).second) pending.push_back(n);
            }
        }
        return written_by[start] = w;
    }
    // The part of what the unit writes that is written inside a loop. `names`
    // comes from assigned().
    Written written_in_loop(const std::set<string> &names) {
        Written w;
        w.elements = stores(names);
        auto it = facts.find(label_of(unit));
        if (it == facts.end()) return w;
        for (auto fact : it->second) {
            vector<string> called;
            bool here = names.count("()" + fact->name) > 0;
            if ((fact->kind == CodeFact::WRITE_FIELD && names.count("." + fact->name)) ||
                (fact->kind == CodeFact::FIELD_CALL && names.count(".()" + fact->name))) // of a struct, and not of an array
                w.fields.insert({fact->type, fact->name});
            if (fact->kind == CodeFact::IMPURE && fact->name == "changes a field or an array") w.arrays = w.arrays || resizes(names);
            if (fact->kind == CodeFact::USE_FUNCTION && here) called = {fact->name};
            if (fact->kind == CodeFact::USE_FUNCTION && here && !bodies.count(fact->name)) w.elements = true;
            if (fact->kind == CodeFact::CALL_METHOD && here) called = units_behind(fact->type, fact->name);
            if (fact->kind == CodeFact::USE_TYPE && (names.count("()" + fact->type) || g_struct_defs.count(fact->type)))
                called = {fact->type + ".constructor"};
            for (auto &name : called) w.add(written(name));
        }
        return w;
    }
    void forget(State &s, const Written &w, const Value *receiver, const string &tag, bool structs = false) {
        map<Slot, Value> changes;
        for (auto &entry : s.heap) {
            auto &slot = entry.first;
            string top = slot.path.substr(0, slot.path.find('.'));
            if (slot.path == "[size]") continue;
            bool changed = slot.owner == "Array" ? w.arrays : w.fields.count({slot.owner, top}) > 0;
            if (slot.owner.empty()) changed = structs;
            {
                if (receiver && receiver->base == VarType::STRUCT && slot.object == receiver->e)
                    for (auto &f : w.fields)
                        if (f.first == receiver->type && slot.path.compare(0, receiver->prefix.size() + f.second.size(),
                                                                           receiver->prefix + f.second) == 0) changed = true;
            }
            if (!changed) continue;
            const Value v = unknown(entry.second.base, entry.second.type, true, tag, entry.second.info);
            changes[slot] = v;
            if (slot.owner == "Array") s.le.push_back(scaled(v.e, -1));
        }
        for (auto &entry : changes) s.heap.change()[entry.first] = entry.second;
        for (auto &field : w.fields) lose(s, field, tag);
        if (w.arrays) lose(s, {"Array", "length"}, tag);
        if (w.elements) forget_elements(s, tag);
        s.valid.clear();
    }

    // ----- Conditions -----

    void branch(const Expression *e, const State &s, States &yes, States &no) {
        if (auto quantifier = dynamic_cast<const QuantifierExp *>(e)) return quantify(quantifier, s, yes, no);
        if (auto logical = dynamic_cast<const LogicalExp *>(e)) {
            States left_yes, left_no;
            branch(logical->getLeft(), s, left_yes, left_no);
            if (logical->getOp() == LogicalExp::NOT) {
                yes.insert(yes.end(), left_no.begin(), left_no.end());
                no.insert(no.end(), left_yes.begin(), left_yes.end());
                return;
            }
            bool both = logical->getOp() == LogicalExp::AND;
            auto &decided = both ? left_no : left_yes;
            (both ? no : yes).insert((both ? no : yes).end(), decided.begin(), decided.end());
            for (auto &state : both ? left_yes : left_no) branch(logical->getRight(), state, yes, no);
            return limit(yes.size() + no.size());
        }
        const Expression *left = nullptr, *right = nullptr;
        enum { NONE, EQ, NE, LT, LE } op = NONE;
        if (auto x = dynamic_cast<const EQExp *>(e)) { op = EQ; left = x->children()[0]; right = x->children()[1]; }
        if (auto x = dynamic_cast<const NEExp *>(e)) { op = NE; left = x->children()[0]; right = x->children()[1]; }
        if (auto x = dynamic_cast<const LTExp *>(e)) { op = LT; left = x->children()[0]; right = x->children()[1]; }
        if (auto x = dynamic_cast<const LEExp *>(e)) { op = LE; left = x->children()[0]; right = x->children()[1]; }
        if (auto x = dynamic_cast<const GTExp *>(e)) { op = LT; right = x->children()[0]; left = x->children()[1]; }
        if (auto x = dynamic_cast<const GEExp *>(e)) { op = LE; right = x->children()[0]; left = x->children()[1]; }
        if (op == NONE) {
            for (auto &r : eval(e, s)) split(r.first, r.second, integer(number(0)), NE, yes, no);
            return limit(yes.size() + no.size());
        }
        vector<Value> lefts;
        auto rights = eval_both(left, right, s, lefts);
        for (size_t i = 0; i < rights.size(); ++i) split(rights[i].first, lefts[i], rights[i].second, op, yes, no);
        limit(yes.size() + no.size());
    }
    // `op` is one of the operators of branch().
    void split(const State &s, const Value &a, const Value &b, int op, States &yes, States &no) {
        if (no_integer(a) || no_integer(b)) return split_real(s, a, b, op, yes, no);
        State t = s, f = s;
        rely(t, a); rely(t, b);
        f.overflow = t.overflow;
        Lin d = combine(a.e, b.e, -1);
        bool can_be = true, can_fail = true;
        if (op == 1 || op == 2) {
            bool equal = assume_same(op == 1 ? t : f, d, true), differs = assume_same(op == 1 ? f : t, d, false);
            can_be = op == 1 ? equal : differs; can_fail = op == 1 ? differs : equal;
        } else {
            // A number that is too large for the solver makes a path unknown.
            auto assume = [&](State &state, bool negated) {
                try {
                    return assume_le(state, negated ? combine(number(op == 3 ? 0 : 1), d, -1) : combine(d, number(op == 3 ? 1 : 0), 1));
                } catch (const TooComplex &) {
                    blur(state, "the condition is too complex");
                    return true;
                }
            };
            can_be = assume(t, false);
            can_fail = assume(f, true);
        }
        if (can_be && can_fail)
            for (auto &term : d.terms) if (t.doubt.empty()) t.doubt = f.doubt = s.unclear.count(term.first) ? kUnclear : atoms[term.first].tag;
        if (can_be) yes.push_back(t);
        if (can_fail) no.push_back(f);
    }
    void limit(size_t states) const { if (states > 256) throw TooComplex(); }

    // ----- Quantifiers -----
    //
    // `forall` is false if the body is for one number, which is a new atom like
    // any other value. That it is true is a fact about all numbers, which is kept
    // in State::universals. `exists` is the same the other way around.

    void quantify(const QuantifierExp *q, const State &s, States &yes, States &no) {
        vector<Value> lows;
        auto highs = eval_both(q->getLow(), q->getHigh(), s, lows);
        for (size_t i = 0; i < highs.size(); ++i) {
            State &state = highs[i].first;
            for (auto end : {&lows[i], &highs[i].second}) if (no_integer(*end)) *end = unknown(VarType::LONG, "", true, tag_of(*end));
            rely(state, lows[i]); rely(state, highs[i].second);
            // `all`: the body has the same result for all numbers. `some`: it does not for one of them.
            States all, some;
            if (!expanded(q, state, lows[i].e, highs[i].second.e, all, some) && !constant(q, state, lows[i].e, highs[i].second.e, all, some)) general(q, state, lows[i].e, highs[i].second.e, all, some);
            for (auto &end : all) { end.vars.change().erase(q->id); (q->all ? yes : no).push_back(end); }
            for (auto &end : some) (q->all ? no : yes).push_back(end); // with the number, for the message
        }
        limit(yes.size() + no.size());
    }
    // Follows each number of a short range. Returns false if it is not, or if there are too many cases.
    bool expanded(const QuantifierExp *q, const State &s, const Lin &low, const Lin &high, States &all, States &some) {
        const Lin length = combine(high, low, -1);
        if (!length.is_constant() || length.constant > kMostExpanded) return false;
        States now{s}, decided;
        now[0].vars.change()[q->id] = integer(low);
        try {
            for (long long i = 0; i < length.constant; ++i) {
                States next;
                for (auto &state : now) branch(q->getBody(), state, q->all ? next : decided, q->all ? decided : next);
                if (next.size() + decided.size() > 16) return false;
                for (auto &state : next) {
                    Value &number_ = state.vars.change().at(q->id);
                    number_.e = combine(number_.e, number(1), 1);
                }
                now = next;
            }
        } catch (const TooComplex &) {
            if (work > most_work) throw;
            return false;
        }
        all = now; some = decided;
        return true;
    }
    // The body is the same for all numbers, so it only matters whether there is one.
    bool constant(const QuantifierExp *q, const State &s, const Lin &low, const Lin &high, States &all, States &some) {
        if (uses_bound(q->getBody())) return false;
        State none = s, any = s;
        if (assume_le(none, combine(high, low, -1))) all.push_back(none);
        if (!assume_le(any, combine(combine(low, high, -1), number(1), 1))) return true;
        any.vars.change()[q->id] = integer(low);
        branch(q->getBody(), any, q->all ? all : some, q->all ? some : all);
        return true;
    }
    void general(const QuantifierExp *q, State s, const Lin &low, const Lin &high, States &all, States &some) {
        read_outside(q, q->getBody(), s);
        State one = s;
        const int chosen = new_atom("", kNoLow, kNoHigh);
        roles[chosen].chosen = true;
        if (!assume_le(one, combine(low, atom(chosen), -1)) || !assume_le(one, combine(combine(atom(chosen), high, -1), number(1), 1))) {
            all.push_back(s); // the range is empty
            return;
        }
        if (describing) { describing->bound.push_back(chosen); describing->ranges.push_back({low, high}); }
        one.vars.change()[q->id] = integer(atom(chosen));
        States same;
        branch(q->getBody(), one, q->all ? same : some, q->all ? some : same);
        for (auto list : {&same, &some}) for (auto &state : *list) if (!s.overflow) s.overflow = state.overflow;
        if (some.empty()) { all.push_back(s); return; }
        for (auto &state : some) if (state.doubt.empty()) state.doubt = kQuantified;
        if (s.doubt.empty()) s.doubt = kQuantified;
        Assumption known;
        known.position = s.elements ? s.elements->size() : 0;
        known.fact = universal(q, s, low, high);
        known.usable = !known.fact->never.empty();
        if (s.elements) for (auto &access : *s.elements)
            if (access.kind != ElementAccess::LOSE && !same_width(*known.fact, access)) known.usable = false;
        for (auto &other : s.universals) for (auto &one : other.fact->never) for (auto &read : one.reads)
            if (!same_width(*known.fact, read)) known.usable = false;
        s.universals.push_back(known);
        all.push_back(s);
    }
    // All expressions directly inside of one. children() leaves some of them out.
    static vector<Expression *> operands(const Expression *e) {
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return {x->getObject()};
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return {x->getPointer(), x->getIndex()};
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) return x->getArgs();
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) {
            auto parts = x->getArgs();
            parts.push_back(x->getObject());
            return parts;
        }
        return e->children();
    }
    // Whether the value may be another one for each number of a quantifier. children()
    // does not have the parts of all expressions, so the others may.
    static bool uses_bound(const Expression *e) {
        if (!e) return false;
        if (auto x = dynamic_cast<const Variable *>(e)) return QuantifierExp::binds(x->getVarName());
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return uses_bound(x->getPointer()) || uses_bound(x->getIndex());
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return uses_bound(x->getObject());
        if (dynamic_cast<const IntExp *>(e) || dynamic_cast<const FloatExp *>(e) || dynamic_cast<const StringExp *>(e) ||
            dynamic_cast<const NullExp *>(e) || dynamic_cast<const ThisExpr *>(e)) return false;
        const auto children = e->children();
        for (auto child : children) if (uses_bound(child)) return true;
        return children.empty();
    }
    // Fields and lengths in the body that are the same for all numbers get their
    // values here, so that the body only has to do with values that are there.
    void read_outside(const QuantifierExp *q, const Expression *e, State &s) {
        if (!e) return;
        if (!dynamic_cast<const MemberAccess *>(e) || uses_bound(e)) {
            for (auto child : operands(e)) read_outside(q, child, s);
            return;
        }
        Results r;
        Evaluating nothing(checking, OTHER_CLAUSE);
        quiet++;
        try { r = eval(e, s); } catch (const TooComplex &) {}
        quiet--;
        // What else was assumed is only true if the body gets here.
        if (r.size() != 1 || r[0].first.replaced_.size() != s.replaced_.size()) return;
        for (auto &entry : r[0].first.heap) {
            if (s.heap.count(entry.first)) continue;
            s.heap.change().insert(entry);
            if (entry.first.owner != "Array") continue;
            s.le.push_back(scaled(entry.second.e, -1));
        }
    }
    // What is known if the body has the same result for all numbers. A case that
    // cannot be written down without doubt is left out.
    std::shared_ptr<const Universal> universal(const QuantifierExp *q, const State &s, const Lin &low, const Lin &high) {
        auto fact = std::make_shared<Universal>();
        fact->first = (int)atoms.size();
        auto about = [&](const Lin &l) {
            for (auto &term : l.terms) {
                if (!fact->owns(atoms, term.first)) fact->outer.insert(term.first);
                for (int factor : atoms[term.first].factors) if (factor < fact->first) fact->outer.insert(factor);
            }
        };
        State inner = s;
        inner.elements = nullptr;
        inner.universals.clear();
        inner.vague.clear();
        const int variable = new_atom("", kNoLow, kNoHigh);
        fact->bound = {variable};
        fact->ranges = {{low, high}};
        inner.vars.change()[q->id] = integer(atom(variable));
        Universal *const outer = describing;
        const size_t before = approximated;
        States same, other;
        {
            Evaluating nothing(checking, OTHER_CLAUSE);
            quiet++;
            describing = fact.get();
            try {
                if (assume_le(inner, combine(low, atom(variable), -1)) && assume_le(inner, combine(combine(atom(variable), high, -1), number(1), 1)))
                    branch(q->getBody(), inner, q->all ? same : other, q->all ? other : same);
            } catch (const TooComplex &) { other.clear(); }
            describing = outer;
            quiet--;
        }
        for (auto &range : fact->ranges) { about(range.first); about(range.second); }
        if (before != approximated) return fact;
        for (auto &state : other) {
            Universal::Case one;
            if (!written_down(s, state, *fact, one)) continue;
            for (auto list : {&one.le, &one.ne}) for (auto &l : *list) about(l);
            for (auto &read : one.reads) { about(read.array); about(read.index); }
            fact->never.push_back(one);
        }
        return fact;
    }
    // The facts of `state` that `s` does not have. Returns false if they may hold
    // although the body does not have the other result.
    bool written_down(const State &s, const State &state, const Universal &fact, Universal::Case &out) const {
        // Nothing is written down about floating-point numbers, as they may be others for each number.
        if (!state.vague.empty() || state.reals.size() != s.reals.size() || !state.universals.empty() || state.le.size() < s.le.size() || state.ne.size() < s.ne.size()) return false;
        // substitute() keeps the order. The other facts are still true.
        out.le.assign(state.le.begin() + s.le.size(), state.le.end());
        out.ne.assign(state.ne.begin() + s.ne.size(), state.ne.end());
        std::set<int> allowed, seen; // `seen`: in the places of the elements up to this one
        for (int id = fact.first; id < (int)atoms.size(); ++id) if (roles[id].chosen) allowed.insert(id);
        allowed.insert(fact.bound.begin(), fact.bound.end());
        seen = allowed;
        auto own = [&](const Lin &l, std::set<int> &ids) {
            for (auto &term : l.terms) {
                if (!fact.owns(atoms, term.first)) continue;
                if (!is_product(term.first)) ids.insert(term.first);
                for (int factor : atoms[term.first].factors) if (factor >= fact.first) ids.insert(factor);
            }
        };
        if (state.elements) for (auto read : *state.elements) {
            if (read.kind != ElementAccess::READ) return false;
            own(read.array, seen); own(read.index, seen);
            auto usable = [&](int id) { return id >= fact.first && !is_product(id) && !seen.count(id); };
            int value = -1;
            if (read.value.terms.size() == 1 && read.value == atom(read.value.terms.begin()->first) && usable(read.value.terms.begin()->first))
                value = read.value.terms.begin()->first;
            // The atom may be written as something else now. Then there is an equation for it.
            for (int id : state.replaced_)
                if (value < 0 && usable(id) && !s.replaced_.count(id)) {
                    const Lin same = combine(atom(id), read.value, -1);
                    if (std::count(out.le.begin(), out.le.end(), same) && std::count(out.le.begin(), out.le.end(), scaled(same, -1))) value = id;
                }
            if (value < 0) return false;
            read.value = atom(value);
            seen.insert(value);
            allowed.insert(value);
            out.reads.push_back(read);
        }
        std::set<int> used;
        for (auto list : {&out.le, &out.ne}) for (auto &l : *list) own(l, used);
        for (auto &read : out.reads) { own(read.array, used); own(read.index, used); }
        return std::includes(allowed.begin(), allowed.end(), used.begin(), used.end());
    }

    // The states after assuming something in `s`, which may have several cases.
    // If some of them may be impossible, a violation in one is not certain. But
    // all values that the cases are not about are certain, so follow_exactly()
    // goes on without the cases.
    States assumed(const State &s, States yes) const {
        bool certain = true;
        for (auto &y : yes) certain = certain && y.doubt == s.doubt;
        auto add_universals = [&](const State &y, std::set<int> &ids) {
            for (size_t i = s.universals.size(); i < y.universals.size(); ++i) ids.insert(y.universals[i].fact->outer.begin(), y.universals[i].fact->outer.end());
            for (size_t i = s.reals.size(); i < y.reals.size(); ++i) { add_parts(atoms, y.reals[i].a, ids); add_parts(atoms, y.reals[i].b, ids); }
        };
        if (yes.size() == 1) yes[0].doubt = s.doubt; // it is a fact, not a choice
        else if (exact && !certain) {
            State open = s;
            std::set<Lin> known(s.le.begin(), s.le.end());
            known.insert(s.ne.begin(), s.ne.end());
            for (auto &y : yes) for (auto list : {&y.le, &y.ne}) for (auto &l : *list) if (!known.count(l)) for (int id : atoms_in(l)) open.unclear.insert(id);
            for (auto &y : yes) add_universals(y, open.unclear);
            yes = {open};
        }
        vector<Lin> rows, different;
        for (auto &y : yes) {
            if (y.unclear.empty()) continue;
            add_universals(y, y.unclear);
            relevant(condition(y), y.unclear, rows, different);
            if (!relevant_accesses(condition(y), y.unclear).empty()) relevant(condition(y), y.unclear, rows, different);
        }
        return yes;
    }
    States assuming(States states, const vector<ContractSt *> &clauses, const map<string, Value> &scope, Checking whose = OTHER_CLAUSE) {
        Evaluating clause_mode(checking, whose);
        for (auto clause : clauses) {
            States next;
            for (auto &s : states) {
                State inner = s;
                enter(inner, scope);
                States yes, no;
                branch(clause->getCond(), inner, yes, no);
                for (auto &y : assumed(inner, yes)) { next.push_back(y); leave(next.back()); }
            }
            states = next;
            limit(states.size());
        }
        return states;
    }
    // The names of a clause replace those of the code. The old ones are kept
    // under other names so that substitutions still reach them. They may not have
    // reached the scope, which is used for several clauses, but can_equal() adds
    // an equation for each of them.
    void enter(State &s, const map<string, Value> &scope) {
        map<string, Value> vars = scope;
        for (auto &v : vars) {
            const Lin given = v.second.e;
            for (auto &term : given.terms) {
                if (!s.replaced_.count(term.first)) continue;
                for (size_t i = 0; i + 1 < s.le.size(); ++i) {
                    auto now = s.le[i].terms.find(term.first);
                    if (now == s.le[i].terms.end() || now->second != 1 || !(s.le[i + 1] == scaled(s.le[i], -1))) continue;
                    v.second.e = rewritten(v.second.e, term.first, combine(atom(term.first), s.le[i], -1));
                    break;
                }
            }
        }
        string mark = "|";
        for (auto &v : s.vars) vars[mark + v.first] = v.second;
        s.vars = vars;
    }
    static void leave(State &s) {
        map<string, Value> vars;
        for (auto &v : s.vars) if (v.first[0] == '|') vars[v.first.substr(1)] = v.second;
        s.vars = vars;
    }

    // ----- Expressions -----

    // Keep a value up to date while other expressions are evaluated.
    static string pin(State &s, const Value &v) {
        string name = "#" + to_string(s.vars.size());
        while (s.vars.count(name)) name += "#";
        s.vars.change()[name] = v;
        return name;
    }
    static Value unpin(State &s, const string &name) {
        Value v = s.vars.at(name);
        s.vars.change().erase(name);
        return v;
    }
    Results eval_both(const Expression *a, const Expression *b, const State &s, vector<Value> &lefts) {
        Results out;
        for (auto &l : eval(a, s)) {
            string name = pin(l.first, l.second);
            for (auto &r : eval(b, l.first)) {
                lefts.push_back(unpin(r.first, name));
                out.push_back(r);
            }
        }
        return out;
    }
    typedef vector<pair<State, vector<Value>>> Lists;
    Lists eval_all(const vector<Expression *> &expressions, const State &s) {
        vector<pair<State, vector<string>>> partial{{s, {}}};
        for (auto e : expressions) {
            vector<pair<State, vector<string>>> next;
            for (auto &p : partial)
                for (auto &r : eval(e, p.first)) {
                    auto names = p.second;
                    names.push_back(pin(r.first, r.second));
                    next.push_back({r.first, names});
                }
            partial = next;
            limit(partial.size());
        }
        Lists out;
        for (auto &p : partial) {
            vector<Value> values;
            for (auto &name : p.second) values.push_back(unpin(p.first, name));
            out.push_back({p.first, values});
        }
        return out;
    }

    Results eval(const Expression *e, const State &start) {
        // Counted instead of timed, so that the outcome is always the same.
        work += 1 + (start.heap.size() + start.vars.size() + start.le.size()) / 8;
        if (work > most_work) throw TooComplex();
        State s = start;
        if (!e) return {{s, integer(number(0))}};
        if (auto x = dynamic_cast<const IntExp *>(e)) return {{s, integer(number(x->getValue()))}};
        if (dynamic_cast<const NullExp *>(e)) {
            Value v;
            v.base = VarType::POINTER;
            return {{s, v}};
        }
        if (auto x = dynamic_cast<const StringExp *>(e)) {
            auto known = literals.insert({x->getString(), kLiteral + (long long)literals.size()});
            Value v = integer(number(known.first->second));
            v.base = VarType::STRING;
            return {{s, v}};
        }
        if (auto x = dynamic_cast<const FloatExp *>(e)) return {{s, real_value(real_constant(x->getValue()))}};
        if (dynamic_cast<const ThisExpr *>(e)) return {{s, s.vars.at("this")}};
        if (auto x = dynamic_cast<const Variable *>(e)) {
            auto it = s.vars.find(x->getVarName());
            if (it != s.vars.end()) {
                Value v = it->second;
                if (v.shared) {
                    string why = "'" + x->getVarName() + "' is changed through a pointer";
                    blur(s, why);
                    v = unknown(v.base, v.type, true, why, v.info);
                }
                return {{s, v}};
            }
            keep_function(x->getVarName());
            return {{s, unknown(VarType::INFERRED, "", true, "'" + x->getVarName() + "' is not known")}};
        }
        if (auto x = dynamic_cast<const Address *>(e)) {
            auto target = x->children()[0];
            if (auto v = dynamic_cast<const Variable *>(target)) {
                if (!s.vars.count(v->getVarName())) keep_function(v->getVarName()); // see local() for variables
            } else {
                Results out;
                vector<Value> unused;
                if (auto index = dynamic_cast<const ArrayIndex *>(target)) out = eval_both(index->getPointer(), index->getIndex(), s, unused);
                else if (auto member = dynamic_cast<const MemberAccess *>(target)) out = eval(member->getObject(), s);
                else out.push_back({s, Value()});
                for (auto &r : out) {
                    blur(r.first, "it depends on a pointer");
                    r.second = unknown(VarType::POINTER, "", true, "it depends on a pointer");
                }
                return out;
            }
            return {{s, unknown(VarType::POINTER, "", true, "it depends on a pointer")}};
        }
        if (auto x = dynamic_cast<const Access *>(e)) {
            Results out = eval(x->children()[0], s);
            for (auto &r : out) r.second = unknown(x->getPointee(), "it depends on a pointer");
            return out;
        }
        if (auto x = dynamic_cast<const MemberAccess *>(e)) {
            Results out;
            for (auto &object : eval(x->getObject(), s)) {
                State state = object.first;
                Value o = object.second;
                if (o.base == VarType::ARRAY) {
                    auto length = used_length(state, o);
                    out.push_back({state, length});
                    continue;
                }
                if (o.base == VarType::CLASS && !assume_ne(state, o.e)) continue;
                string name = pin(state, o);
                States separated;
                for (auto &ready : with_invariants(state, o)) separate(ready, name, x->getMember(), separated);
                for (auto &ready : separated) {
                    Value current = unpin(ready, name);
                    auto v = read_field(ready, current, x->getMember());
                    out.push_back({ready, v});
                }
            }
            return out;
        }
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) {
            vector<Value> arrays;
            auto both = eval_both(x->getPointer(), x->getIndex(), s, arrays);
            Results out;
            for (size_t i = 0; i < both.size(); ++i) {
                TypeInfo t;
                if (arrays[i].base == VarType::ARRAY) t = arrays[i].info.get_element_type();
                else if (x->getPointee()) t = *x->getPointee();
                both[i].second = whole(both[i].second);
                if (!inside(both[i].first, x, arrays[i], both[i].second)) continue;
                Value element = read_element(both[i].first, arrays[i], both[i].second, t, x->text);
                if (t.base_type == VarType::STRUCT) forget_fields(both[i].first, element, "the elements of arrays are not followed");
                out.push_back({both[i].first, element});
            }
            return out;
        }
        if (auto x = dynamic_cast<const ArrayLiteralExp *>(e)) {
            Results out;
            for (auto &r : eval_all(x->getElements(), s)) {
                Value v = integer(number(objects++));
                v.base = VarType::ARRAY;
                Value length = integer(number((long long)x->getElements().size()));
                length.base = VarType::INT;
                r.first.heap.change()[length_of(v)] = length;
                if (x->getElementType().base_type != VarType::INFERRED) {
                    v.info.base_type = VarType::ARRAY;
                    v.info.generic_args = {x->getElementType()};
                    for (size_t i = 0; i < r.second.size() && i < kMostAccesses / 2; ++i)
                        write_element(r.first, v, integer(number((long long)i)), r.second[i], x->getElementType(), x->getElements()[i]);
                }
                out.push_back({r.first, v});
            }
            return out;
        }
        if (auto x = dynamic_cast<const AsExp *>(e)) {
            Results out;
            for (auto &r : eval(x->getValue(), s)) {
                Value none, same = r.second;
                none.base = same.base = VarType::CLASS;
                none.type = same.type = x->getClassName();
                State other = r.first;
                blur(other, "it depends on the type of an object");
                out.push_back({other, none});
                State found = r.first;
                if (assume_ne(found, same.e)) out.push_back({found, same});
            }
            return out;
        }
        if (auto x = dynamic_cast<const Assign *>(e)) return assign(x, s);
        if (auto x = dynamic_cast<const ClassInit *>(e)) return create(x->getClassName(), VarType::CLASS, x->getArgs(), x->location, s);
        if (auto x = dynamic_cast<const StructInit *>(e)) return create(x->getStructName(), VarType::STRUCT, x->getValues(), x->location, s, x->getFieldArgs());
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) return call_function(x, s);
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) return call_method(x, s);
        auto children = e->children();
        bool condition = dynamic_cast<const QuantifierExp *>(e) || dynamic_cast<const LogicalExp *>(e) || dynamic_cast<const EQExp *>(e) || dynamic_cast<const NEExp *>(e) ||
                         dynamic_cast<const LTExp *>(e) || dynamic_cast<const LEExp *>(e) || dynamic_cast<const GTExp *>(e) ||
                         dynamic_cast<const GEExp *>(e);
        if (condition) {
            States yes, no;
            branch(e, s, yes, no);
            Results out;
            for (auto &y : yes) out.push_back({y, integer(number(1))});
            for (auto &n : no) out.push_back({n, integer(number(0))});
            return out;
        }
        if (children.size() != 2) throw TooComplex();
        vector<Value> lefts;
        Results out;
        auto rights = eval_both(children[0], children[1], s, lefts);
        const bool divides = dynamic_cast<const DivExp *>(e) || dynamic_cast<const ModExp *>(e);
        const bool alone = divides && read_once(children[0], s);
        for (size_t i = 0; i < rights.size(); ++i) {
            if (alone && !no_integer(lefts[i]) && !is_reference(lefts[i].base)) {
                Lin divisor = settled(rights[i].first, rights[i].second.e);
                if (divisor.is_constant() && divisor.constant > 0) {
                    out.push_back({rights[i].first, quotient(dynamic_cast<const ModExp *>(e), lefts[i].e, divisor.constant)});
                    continue;
                }
            }
            operate(e, rights[i].first, lefts[i], rights[i].second, out);
        }
        return out;
    }

    // Whether nothing else can refer to the value of `e`: each time that it is
    // read, a variable behind a pointer has another unknown value.
    static bool read_once(const Expression *e, const State &s) {
        if (auto x = dynamic_cast<const Variable *>(e)) {
            auto it = s.vars.find(x->getVarName());
            return it != s.vars.end() && it->second.shared;
        }
        if (!dynamic_cast<const DivExp *>(e) && !dynamic_cast<const ModExp *>(e)) return false;
        auto children = e->children();
        return children.size() == 2 && dynamic_cast<const IntExp *>(children[1]) && read_once(children[0], s);
    }
    // Such a value divided by a positive constant. Two cases for its sign would
    // tell no more, but double the states with every division.
    Value quotient(bool remainder, const Lin &value, long long divisor) {
        const string why = "it depends on a variable that is changed through a pointer";
        if (!remainder) return integer(atom(quotient_atom(why, value, divisor)));
        return integer(atom(new_atom(why, 1 - divisor, divisor - 1)));
    }

    // An atom with the limits of value / divisor, where the divisor is positive.
    int quotient_atom(const string &tag, const Lin &value, long long divisor) {
        Wide low = value.constant, high = value.constant;
        bool limited = true;
        for (auto &term : value.terms) {
            auto limits = [&](int id) { return Limits{atoms[id].lowest(), atoms[id].highest()}; };
            const Limits known = is_product(term.first) ? limits_of(atoms[term.first].factors, limits) : limits(term.first);
            limited = limited && known.low > -kUnlimited && known.high < kUnlimited;
            const Wide a = term.second * known.low, b = term.second * known.high;
            low += std::min(a, b); high += std::max(a, b);
        }
        if (!limited) { low = LLONG_MIN; high = LLONG_MAX; }
        low /= divisor; high /= divisor;
        const int id = new_atom(tag, kNoLow, kNoHigh);
        atoms[id].least = (long long)std::max<Wide>(low, LLONG_MIN);
        atoms[id].greatest = (long long)std::min<Wide>(high, LLONG_MAX);
        return id;
    }
    void operate(const Expression *e, State s, const Value &a, const Value &b, Results &out) {
        if (is_float_value(a) || is_float_value(b)) return out.push_back({s, calculated(e, a, b)});
        if (a.base == VarType::INFERRED || b.base == VarType::INFERRED) {
            if (!is_reference(b.base)) divides(s, e, whole(b).e); // it may be an integer
            return out.push_back({s, unknown(VarType::INFERRED, "", true, tag_of(a.base == VarType::INFERRED ? a : b))});
        }
        if (is_reference(a.base) || is_reference(b.base)) {
            bool text = a.base == VarType::STRING || b.base == VarType::STRING;
            return out.push_back({s, unknown(text ? VarType::STRING : VarType::POINTER, "", !text,
                                             text ? "the contents of strings are not followed" : "it depends on a pointer")});
        }
        if (dynamic_cast<const AddExp *>(e)) { auto v = arithmetic(s, a, b, combine(a.e, b.e, 1), e); return out.push_back({s, v}); }
        if (dynamic_cast<const SubExp *>(e)) { auto v = arithmetic(s, a, b, combine(a.e, b.e, -1), e); return out.push_back({s, v}); }
        if (dynamic_cast<const MulExp *>(e)) {
            Lin x = a.e, y = b.e;
            if (!x.is_constant() && !y.is_constant()) { x = settled(s, x); y = settled(s, y); }
            if (x.is_constant() || y.is_constant()) {
                auto v = arithmetic(s, a, b, x.is_constant() ? scaled(y, x.constant) : scaled(x, y.constant), e);
                return out.push_back({s, v});
            }
            Lin product;
            if (multiply(x, y, product)) { auto v = arithmetic(s, a, b, product, e); return out.push_back({s, v}); }
            return out.push_back({s, unknown(VarType::LONG, "", true, "it multiplies two values that are not constant")});
        }
        bool remainder = dynamic_cast<const ModExp *>(e);
        rely(s, a); rely(s, b);
        Lin divisor = settled(s, b.e);
        divides(s, e, divisor);
        if (divisor.is_constant() && divisor.constant > 0) {
            if (a.e.is_constant()) {
                long long x = a.e.constant, y = divisor.constant;
                return out.push_back({s, integer(number(remainder ? x % y : x / y))});
            }
            // a = divisor * q + r, where r has the sign of a
            for (int sign : {1, -1}) {
                State state = s;
                if (!assume_le(state, sign > 0 ? scaled(a.e, -1) : combine(a.e, number(1), 1))) continue;
                Lin q = atom(quotient_atom("", a.e, divisor.constant));
                roles[q.terms.begin()->first].chosen = true;
                Lin r = combine(a.e, q, -divisor.constant);
                state.le.push_back(scaled(r, -sign));
                state.le.push_back(combine(scaled(r, sign), number(divisor.constant - 1), -1));
                if (way == INDUCTION) state.applied.push_back({"/", {a.e, divisor}, integer(q)});
                out.push_back({state, integer(remainder ? r : q)});
            }
            return;
        }
        Value v = unknown(VarType::LONG, "", true, "it divides by a value that is not a positive constant");
        if (remainder && always_le(s, combine(number(1), divisor, -1))) { // as in `a[i % a.length]`
            const Lin beyond = combine(number(1), divisor, -1);
            s.le.push_back(combine(beyond, v.e, 1));
            s.le.push_back(always_le(s, scaled(a.e, -1)) ? scaled(v.e, -1) : combine(beyond, v.e, -1));
        }
        out.push_back({s, v});
    }

    Results assign(const Assign *x, const State &s) {
        Results out;
        auto target = x->getLeftSide();
        if (auto variable = dynamic_cast<const Variable *>(target)) {
            for (auto &r : eval(x->getExpr(), s)) {
                auto it = r.first.vars.find(variable->getVarName());
                Value v = r.second;
                if (it != r.first.vars.end()) {
                    TypeInfo t = it->second.info;
                    t.base_type = it->second.base; t.type_name = it->second.type;
                    v = converted(r.first, v, t, x->getExpr());
                    r.first.vars.change()[variable->getVarName()] = local(variable->getVarName(), v);
                }
                out.push_back({r.first, v});
            }
            return out;
        }
        if (auto member = dynamic_cast<const MemberAccess *>(target)) {
            vector<Value> objects_;
            auto values = eval_both(member->getObject(), x->getExpr(), s, objects_);
            for (size_t i = 0; i < values.size(); ++i) {
                State state = values[i].first;
                Value object = objects_[i], v = values[i].second;
                if (object.base == VarType::CLASS && !assume_ne(state, object.e)) continue;
                auto fields = fields_of(object.type);
                if (fields) for (auto &f : *fields)
                    if (f.name == member->getMember() && f.type != VarType::STRUCT) v = converted(state, v, field_type(f), x->getExpr());
                string pinned = pin(state, object), value = pin(state, v);
                States separated;
                separate(state, pinned, member->getMember(), separated);
                for (auto &ready : separated) {
                    v = unpin(ready, value);
                    write_field(ready, unpin(ready, pinned), member->getMember(), v);
                    if (through_pointer(member)) forget_elements(ready, "it depends on a pointer");
                    out.push_back({ready, v});
                }
            }
            return out;
        }
        if (auto index = dynamic_cast<const ArrayIndex *>(target)) {
            // The index is checked last, as the value may change the array.
            for (auto &r : eval_all({index->getPointer(), index->getIndex(), x->getExpr()}, s)) {
                r.second[1] = whole(r.second[1]);
                if (inside(r.first, index, r.second[0], r.second[1])) {
                    auto &array = r.second[0];
                    if (array.base == VarType::ARRAY)
                        write_element(r.first, array, r.second[1], r.second[2], array.info.get_element_type(), x->getExpr());
                    else if (!r.first.heap.count(size_of(array))) // a pointer, maybe to an element
                        forget_elements(r.first, "it depends on a pointer");
                    TypeInfo t;
                    if (array.base == VarType::ARRAY) t = array.info.get_element_type();
                    else if (index->getPointee()) t = *index->getPointee();
                    out.push_back({r.first, stored(r.second[2], t)});
                }
            }
            return out;
        }
        vector<Value> unused;
        out = eval_both(target, x->getExpr(), s, unused); // a pointer
        if (auto access = dynamic_cast<const Access *>(target))
            for (auto &r : out) { blur(r.first, "it depends on a pointer"); r.second = stored(r.second, access->getPointee()); }
        for (auto &r : out) forget_elements(r.first, "it depends on a pointer");
        return out;
    }
    // Whether a field is in a struct that a pointer refers to.
    static bool through_pointer(const Expression *e) {
        while (auto m = dynamic_cast<const MemberAccess *>(e)) e = m->getObject();
        auto index = dynamic_cast<const ArrayIndex *>(e);
        return dynamic_cast<const Access *>(e) || (index && index->getPointee());
    }

    // ----- Calls -----

    void keep_function(const string &name) {
        auto it = in.contracts.find(name);
        if (it != in.contracts.end()) for (auto clause : it->second.requires_) found.kept_requires.insert(clause->location);
    }
    map<string, Value> scope_for(const ContractInfo &info, const vector<Value> &args, const Value *self) const {
        map<string, Value> scope;
        for (size_t i = 0; i < info.params.size() && i < args.size(); ++i) {
            scope[info.params[i]->getId()] = args[i];
            scope[info.params[i]->getId() + "$in"] = args[i];
        }
        if (self) scope["this"] = *self;
        return scope;
    }
    // Run the code of a function instead of using its contract.
    Results inlined(const State &s, const string &name, map<string, Value> scope) {
        auto &body = bodies.at(name);
        State inner = s;
        enter(inner, scope);
        string saved_unit = unit, saved_type = unit_type, saved_location = location, saved_statement = statement;
        unit = name; unit_type = name.find('.') == string::npos ? "" : name.substr(0, name.find('.'));
        for (auto &v : scope) inner.vars.change()[v.first] = local(v.first, v.second);
        quiet++; depth++;
        following.insert(name);
        Results out;
        auto restore = [&]() { quiet--; depth--; following.erase(name); unit = saved_unit; unit_type = saved_type; location = saved_location; statement = saved_statement; };
        try {
            for (auto &end : exec(body.first, {inner})) {
                Value v = end.returned ? end.result : integer(number(0));
                end.returned = false;
                leave(end);
                out.push_back({end, v});
            }
        } catch (...) { restore(); throw; }
        restore();
        return out;
    }
    // `name` is the key of the contract; the code behind it is in `units`.
    Results invoke(State s, const string &name, const vector<string> &units, vector<Value> args, const vector<DeclVar *> &params,
                   const Value *self, bool on_this, const TypeInfo &type, const string &site, const vector<Expression *> &given) {
        for (size_t i = 0; i < args.size() && i < params.size(); ++i) args[i] = converted(s, args[i], declared(params[i]), given[i]);
        static const ContractInfo none;
        auto found = in.contracts.find(name);
        const ContractInfo &info = found == in.contracts.end() ? none : found->second;
        const auto scope = scope_for(info, args, self);
        States states{s}, astray;
        const bool checked = checking == CODE;
        for (auto clause : info.requires_) states = demand(states, clause, scope, site, OTHER_CLAUSE, checked ? nullptr : &astray);
        Results out;
        for (auto &state : astray)
            out.push_back({state, rounded_unknown(unknown(type, "the 'requires' of '" + name + "' may not hold, and nothing checks it for a call in a contract"))});
        for (auto &state : states) recursive_call(state, units, args, self, site);
        if (on_this && !info.entry.empty() && !weak.count(name)) {
            Evaluating clause_mode(checking, OTHER_CLAUSE);
            for (auto clause : info.entry)
                for (auto &state : states) {
                    State inner = state;
                    enter(inner, scope);
                    States yes, no;
                    branch(clause->getCond(), inner, yes, no);
                    if (!no.empty()) weak.insert(name);
                }
        }
        if (way != CONTRACT && !self && defined.count(name)) {
            auto applied = apply_all(states, name, args);
            out.insert(out.end(), applied.begin(), applied.end());
            return out;
        }
        const string open_end = checked || info.ensures.empty() ? "" : relies_on(name, units);
        // Effect-free code can be followed instead of described, but nothing is
        // known about a fraction either way.
        size_t dot = name.find('.');
        string owner = dot == string::npos ? "" : name.substr(0, dot);
        bool fraction = type.base_type == VarType::FLOAT || type.base_type == VarType::DOUBLE;
        bool follow = !fraction && !following.count(name) && name != unit && units.size() == 1 && bodies.count(units[0]) && depth < 4 && !(self && is_trait_name(self->type)) &&
                      in.impurity(owner, name.substr(dot == string::npos ? 0 : dot + 1)).empty();
        for (auto &state : states) {
            auto values = scope;
            State current = state;
            // Arguments may have been replaced while the clauses were checked.
            vector<string> names;
            if (follow) {
                map<string, Value> locals;
                auto &own = bodies.at(units[0]).second;
                for (size_t i = 0; i < own.size() && i < args.size(); ++i) locals[own[i]->getId()] = args[i];
                if (self) locals["this"] = *self;
                try {
                    auto results = inlined(current, units[0], locals);
                    if (results.size() <= 16) {
                        out.insert(out.end(), results.begin(), results.end());
                        continue;
                    }
                } catch (const TooComplex &) {}
            }
            approximated++;
            Evaluating clause_mode(checking, OTHER_CLAUSE);
            enter(current, values);
            States saved = info.ensures.empty() ? States{current} : exec_olds(info.olds, current);
            for (auto &before : saved) {
                Written w;
                for (auto &u : units) w.add(written(u));
                string text = "'" + name + "'";
                if (w.arrays && !quiet) tell_all_apart(before); // loop() has done it for what it looks for
                forget(before, w, self, text + " may change a value and its contract does not say how");
                Value result = rounded_unknown(unknown(type, open_end.empty() ? "the contract of " + text + " does not say enough about its result" : open_end));
                before.vars.change()["result$"] = result;
                States after{before};
                auto inside = [&](const vector<ContractSt *> &clauses) {
                    for (auto clause : clauses) {
                        States next;
                        for (auto &state_ : after) {
                            States yes, no;
                            branch(clause->getCond(), state_, yes, no);
                            yes = assumed(state_, yes);
                            next.insert(next.end(), yes.begin(), yes.end());
                        }
                        after = next;
                    }
                };
                if (open_end.empty()) inside(info.ensures);
                if (!on_this) inside(info.exit);
                for (auto &end : after) {
                    Value v = end.vars.at("result$");
                    leave(end);
                    out.push_back({end, v});
                }
            }
        }
        limit(out.size());
        return out;
    }
    States exec_olds(const vector<Statement *> &olds, const State &s) {
        States states{s};
        for (auto old : olds) states = exec(old, states);
        return states;
    }

    Results call_function(const CallFuncExp *x, const State &s) {
        Results out;
        auto it = functions.find(x->getId());
        for (auto &r : eval_all(x->getArgs(), s)) {
            if (it == functions.end() || it->second->isImport()) {
                const string tag = "it depends on the C function '" + x->getId() + "'";
                forget_elements(r.first, tag); // it may have a pointer to one
                const auto result = x == ignored ? CResult::OTHER : c_function_result(c_headers, x->getId());
                out.push_back({r.first, unknown(result == CResult::REAL ? VarType::DOUBLE : result == CResult::UNKNOWN ? VarType::INFERRED : VarType::LONG, "", true, tag)});
                continue;
            }
            auto f = it->second;
            TypeInfo t = f->getReturnTypeInfo();
            t.base_type = f->getRetType(); t.type_name = f->getRetStructName(); t.is_nullable = f->isRetNullable();
            auto results = invoke(r.first, x->getId(), {x->getId()}, r.second, f->getArgs(), nullptr, false, t, x->location, x->getArgs());
            out.insert(out.end(), results.begin(), results.end());
        }
        return out;
    }
    Results call_method(const CallMethodExp *x, const State &s) {
        vector<Expression *> all = x->getArgs();
        all.insert(all.begin(), x->getObject());
        Results out;
        for (auto &r : eval_all(all, s)) {
            State state = r.first;
            Value object = r.second[0];
            vector<Value> args(r.second.begin() + 1, r.second.end());
            const string &name = x->getMethodName();
            if (object.base == VarType::ARRAY) {
                auto length = read_length(state, object);
                Value result = integer(number(0));
                if (name == "push") {
                    resize(state, object, number(1));
                    if (args.empty()) throw TooComplex();
                    write_element(state, object, length, args[0], object.info.get_element_type(), x->getArgs()[0]);
                }
                else if (name == "remove") {
                    // At most one element goes away.
                    const string tag = "it is not known whether 'remove' finds the value";
                    Lin removed = atom(new_atom(tag, 0, 1));
                    resize(state, object, scaled(removed, -1));
                    result = unknown(VarType::LONG, "", true, tag);
                    if (memory_of(object)) remember(state, {ElementAccess::LOSE, object.e, {}, {}, memory_of(object), 0, object.overflow});
                    else forget_elements(state, tag);
                } else result = used_length(state, object);
                out.push_back({state, result});
                continue;
            }
            auto methods = methods_of(object.type);
            if (!methods || !methods->count(name)) throw TooComplex();
            if (object.base == VarType::CLASS && !assume_ne(state, object.e)) continue;
            auto method = methods->at(name);
            TypeInfo t = method->ret_type_info;
            t.base_type = method->ret_type; t.is_nullable = method->is_ret_nullable;
            if (t.base_type == VarType::CLASS) t.type_name = method->ret_type_name;
            bool on_this = dynamic_cast<const ThisExpr *>(x->getObject()) && object.type == unit_type;
            string pinned = pin(state, object);
            for (auto &ready : with_invariants(state, object)) {
                Value self = unpin(ready, pinned);
                auto results = invoke(ready, object.type + "." + name, units_behind(object.type, name), args, method->params, &self,
                                      on_this, t, x->location, x->getArgs());
                out.insert(out.end(), results.begin(), results.end());
            }
        }
        return out;
    }
    Results create(const string &type, VarType base, const vector<Expression *> &arguments, const string &site, const State &s,
                   const vector<pair<string, Expression *>> &fields = {}) {
        auto constructor = base == VarType::STRUCT ? g_struct_defs.at(type).constructor : g_class_defs.at(type).constructor;
        string name = type + ".constructor";
        auto found = in.contracts.find(name);
        Results out;
        for (auto &r : eval_all(arguments, s)) {
            auto args = r.second;
            vector<Value> given; // the values of `fields`
            if (!fields.empty()) given.swap(args);
            State state = r.first;
            if (constructor)
                for (size_t i = 0; i < args.size() && i < constructor->param_decls.size(); ++i)
                    args[i] = converted(state, args[i], declared(constructor->param_decls[i]), arguments[i]);
            Value object = integer(number(objects++));
            object.base = base; object.type = type;
            States states{state};
            map<string, Value> scope;
            if (found != in.contracts.end()) {
                scope = scope_for(found->second, args, &object);
                for (auto clause : found->second.requires_) states = demand(states, clause, scope, site);
            }
            for (auto &ready : states) {
                if (!quiet && checking == CODE && calls_back(name)) { // nothing is known to become less
                    ending.calls.push_back({unit, name, {}});
                    if (ending.call_site.empty()) ending.call_site = site;
                }
                clear_fields(ready, object);
                for (size_t i = 0; i < given.size(); ++i)
                    for (auto &f : *fields_of(type))
                        if (f.name == fields[i].first) write_field(ready, object, f.name, converted(ready, given[i], field_type(f), arguments[i]));
                Results ends;
                if (bodies.count(name) && depth < 4) {
                    map<string, Value> locals{{"this", object}};
                    for (size_t i = 0; i < args.size(); ++i) locals[constructor->param_decls[i]->getId()] = args[i];
                    ends = inlined(ready, name, locals);
                } else {
                    if (bodies.count(name)) forget_elements(ready, "the constructor of " + type + " is not followed");
                    if (bodies.count(name)) for (auto &f : *fields_of(type))
                        if (f.type != VarType::STRUCT)
                            ready.heap.change()[slot_of(object, f.name)] = unknown(field_type(f), "the constructor of " + type + " is not followed");
                    ends.push_back({ready, object});
                }
                for (auto &end : ends) {
                    end.first.valid.change().insert(object.e);
                    if (found == in.contracts.end()) { out.push_back({end.first, object}); continue; }
                    auto clauses = found->second.ensures;
                    clauses.insert(clauses.end(), found->second.exit.begin(), found->second.exit.end());
                    for (auto &valid : assuming({end.first}, clauses, scope)) out.push_back({valid, object});
                }
            }
        }
        limit(out.size());
        return out;
    }
    void clear_fields(State &s, const Value &object) {
        for (auto &f : *fields_of(object.type)) {
            if (f.type == VarType::STRUCT) { clear_fields(s, read_field(s, object, f.name)); continue; }
            auto t = field_type(f);
            Value v = is_float_type(t.base_type) ? real_value(real_constant(0)) : integer(number(0));
            v.base = t.base_type; v.type = t.type_name; v.info = t;
            s.heap.change()[slot_of(object, f.name)] = v;
        }
    }

    // ----- Obligations -----

    // The number in a counterexample, or "" when it does not fit in a `long`.
    string number_in(const Value &v, const Model &model) const {
        try {
            Lin e = v.e;
            for (auto &term : v.e.terms) {
                Lin product = number(1);
                for (int factor : atoms[term.first].factors) product = scaled(product, value_in(atom(factor), model));
                if (is_product(term.first)) e = replaced(e, term.first, product);
            }
            return to_string(value_in(e, model));
        } catch (const TooComplex &) { return ""; }
    }
    string shown(const Value &v, const Model &model) {
        const string n = number_in(v, model);
        if (!is_reference(v.base)) return n;
        return n == "0" ? "null" : "";
    }
    // Whether this unit does not assume the invariants, so that what goes wrong
    // may only do so in an object that never exists. confirm() assumes them.
    bool without_invariants() const { return !exact && weak.count(unit); }
    // Why a counterexample on this path may not be real.
    void describe(Condition &c, const State &s) const {
        c.vague = s.vague;
        c.doubt = s.doubt; // the path itself may be impossible
        if (c.doubt.empty() && without_invariants()) c.doubt = "an invariant of " + unit_type + " may not hold when '" + unit + "' is called";
        if (c.doubt.empty() && describing) c.doubt = kQuantified;
        c.replaced = &s.replaced_.get();
    }
    // Makes the condition depend on everything that is known on the path.
    static void add_path(Condition &c, const State &s) {
        auto add = [&](const Lin &l) { for (auto &term : l.terms) c.subject.insert(term.first); };
        for (auto list : {&s.le, &s.ne}) for (auto &l : *list) add(l);
        for (auto &fact : s.reals) { c.subject.insert(fact.a); c.subject.insert(fact.b); }
        if (s.elements) for (auto &access : *s.elements) for (auto l : {&access.array, &access.index, &access.value}) add(*l);
        for (auto &known : s.universals) c.subject.insert(known.fact->outer.begin(), known.fact->outer.end());
    }
    // What the answer `v` means where the facts are those of `s`. A prover only
    // looks at the facts that have something to do with the question, so a
    // counterexample does not show that the program can get there.
    Verdict concluded(Condition &c, const State &s, Verdict v, bool *doubted = nullptr) const {
        const string doubt = c.doubt;
        c.doubt.clear();
        if (conclude(c, v).kind == Verdict::VIOLATED) {
            Condition path = c;
            add_path(path, s);
            const auto taken = report(path);
            if (taken.kind == Verdict::PROVED) return taken;
            if (taken.kind == Verdict::UNPROVED) c.doubt = taken.reason;
            else if (doubted && !doubt.empty()) *doubted = true;
            for (int id : v.involved) if (s.unclear.count(id)) c.doubt = kUnclear;
        }
        if (!doubt.empty()) c.doubt = doubt;
        return conclude(c, v);
    }
    // Whether calculations with floating-point numbers make the path impossible.
    bool never_taken(const State &s) const {
        if (s.reals.empty()) return false;
        Condition path = condition(s);
        add_path(path, s);
        return report(path).kind == Verdict::PROVED;
    }
    static Diagnostic diagnostic(const Origin &origin) {
        Diagnostic d;
        d.location = origin.location; d.target = origin.target; d.clause = origin.text; d.related = origin.related;
        return d;
    }
    // Check that a clause holds, and continue as if it did.
    // The states where it may not hold go to `astray`, for when nothing checks it.
    States demand(const States &states, const ContractSt *clause, const map<string, Value> &scope, const string &site,
                  Checking whose = OTHER_CLAUSE, States *astray = nullptr) {
        Evaluating clause_mode(checking, whose);
        States out;
        for (auto &s : states) {
            State inner = s;
            enter(inner, scope);
            States yes, no;
            branch(clause->getCond(), inner, yes, no);
            auto stray = [&](State state) {
                if (!astray) return;
                leave(state);
                state.doubt = s.doubt;
                astray->push_back(state);
            };
            if (quiet) for (auto &failing : no) stray(failing);
            if (!quiet) {
                if (way != INDUCTION || !proved_by_induction(no, clause))
                    for (auto &failing : no) if (!judge(inner, failing, clause, site, astray)) stray(failing);
                // It may only be true for numbers without a limit.
                int site = s.overflow;
                for (auto list : {&yes, &no}) for (auto &state : *list) if (!site) site = state.overflow;
                if (site) {
                    keep(clause);
                    found.assumed[clause].insert(site);
                    if (!relied) relied = site;
                }
            }
            for (auto &y : yes) { leave(y); y.doubt = s.doubt; out.push_back(y); }
        }
        limit(out.size());
        return out;
    }
    void keep(const ContractSt *clause) {
        found.kept.insert(clause);
        if (clause->getKind() == ContractSt::REQUIRES) found.kept_requires.insert(clause->location);
        if (clause->getKind() == ContractSt::INVARIANT) found.kept_invariants.insert(type_of(clause));
    }
    static string type_of(const ContractSt *clause) { return clause->target.substr(0, clause->target.find('.')); }
    // Returns whether it is proved. `unchecked`: nothing checks it when the program runs.
    bool judge(const State &before, State &failing, const ContractSt *clause, const string &site, bool unchecked) {
        auto c = condition(failing);
        auto collect = [](const Lin &l, std::set<int> &ids) { for (auto &term : l.terms) ids.insert(term.first); };
        vector<pair<string, Value>> values;
        auto shown_values = clause->values;
        if (shown_values.empty()) // the clause of a trait is not part of any code
            for (auto &name : clause->shown)
                if (name.first.compare(0, 4, "old$")) shown_values.push_back({name.second, new Variable(name.first), VarType::LONG});
        for (auto &v : shown_values) {
            quiet++;
            Results r;
            try { r = eval(v.exp, failing); } catch (const TooComplex &) {}
            quiet--;
            if (r.size() != 1) continue;
            if (!no_integer(r[0].second)) collect(r[0].second.e, c.shown);
            values.push_back({v.text, r[0].second});
        }
        std::set<Lin> known(before.le.begin(), before.le.end());
        known.insert(before.ne.begin(), before.ne.end());
        known.insert(failing.implied.begin(), failing.implied.end());
        // The first facts are those of `before`, which may be written in another way now.
        auto assumed = [&](const Shared<vector<Lin>> &facts, size_t first) {
            for (size_t i = first; i < facts.size(); ++i) if (!known.count(facts[i])) collect(facts[i], c.subject);
        };
        assumed(failing.le, before.le.size());
        assumed(failing.ne, before.ne.size());
        for (size_t i = before.universals.size(); i < failing.universals.size(); ++i)
            c.subject.insert(failing.universals[i].fact->outer.begin(), failing.universals[i].fact->outer.end());
        for (auto &fact : failing.reals)
            if (std::find(before.reals.begin(), before.reals.end(), fact) == before.reals.end()) { c.subject.insert(fact.a); c.subject.insert(fact.b); }
        describe(c, before);
        c.vague = failing.vague;
        // What the clause itself assumed about an unknown value is no knowledge, so `replaced` is of `before`.
        if (before.doubt.empty() && clause->getKind() == ContractSt::INVARIANT && without_invariants()) c.doubt = "it may not hold when '" + unit + "' is called";
        const bool caller = clause->getKind() == ContractSt::REQUIRES;
        c.origin = {caller ? site : clause->location, clause->target, clause->clause};
        const string related = caller ? clause->location : clause->related;
        if (!related.empty()) c.origin.related.push_back(related);
        const auto verdict = concluded(c, failing, report(c), &doubted);
        if (verdict.kind == Verdict::PROVED || never_taken(failing)) return true;
        keep(clause);
        if (strict) {
            blame(c, clause, verdict.involved, unchecked ? in_contracts : in_code);
            return false;
        }

        Diagnostic d = diagnostic(c.origin);
        d.blame = caller ? "caller" : "implementation";
        string subject = "'" + clause->clause + "'" + (caller ? " of " : " in ") + clause->target;
        if (verdict.kind == Verdict::UNPROVED) {
            doubted = doubted || filled_in;
            d.severity = "warning"; d.code = "contract.unproved";
            d.message = unchecked ? subject + " is not proved for this call in a contract, because " + verdict.reason + ", and it is not checked when the program runs" :
                                    subject + " will be checked when the program runs, because " + verdict.reason;
            if (found.reported.insert(key(d)).second) found.warnings.push_back(d);
            return false;
        }
        d.severity = "error"; d.code = clause->code();
        string example;
        for (auto &v : values) {
            string text = no_integer(v.second) ? "" : shown(v.second, verdict.example);
            if (text.empty()) continue;
            d.values.push_back({v.first, text});
            example += (example.empty() ? "" : ", ") + v.first + " = " + text;
        }
        d.message = subject + " does not hold" + (example.empty() ? "" : " when " + example) +
                    (caller ? "" : clause->related.empty() ? "" : " (implemented at " + clause->related + ")");
        if (found.reported.insert(key(d)).second) found.errors.push_back(d);
        return false;
    }

    // Remembers the calculations whose results the clause depends on.
    void blame(const Condition &c, const ContractSt *clause, const std::set<int> &involved, std::set<pair<int, const ContractSt *>> &calls) {
        auto &out = found.assumed[clause];
        std::set<int> path;
        for (auto list : {&c.known.le, &c.known.ne}) for (auto &l : *list) for (auto &term : l.terms) path.insert(term.first);
        for (auto among : std::initializer_list<const std::set<int> *>{&c.subject, &involved, &path}) {
            bool any = false;
            for (int id : *among) if (roles[id].site) { out.insert(roles[id].site); calls.insert({roles[id].site, clause}); any = true; }
            if (any) return;
        }
        calls.insert({0, clause});
    }

    // ----- Array indices and divisors -----

    // Something that goes wrong in the program if all facts of one of the
    // `failures` hold.
    struct Risk {
        string kind; // "array" or "division"
        Origin origin;
        vector<Facts> failures;
        vector<pair<string, Value>> values;
    };
    // The variables and fields in an expression, with the text that names them.
    static string path_of(const Expression *e) {
        if (dynamic_cast<const ThisExpr *>(e)) return "this";
        if (auto x = dynamic_cast<const Variable *>(e)) {
            string name = x->getVarName();
            return name.compare(0, 4, "old$") == 0 ? "" : source_name(name);
        }
        if (auto x = dynamic_cast<const MemberAccess *>(e)) {
            string object = path_of(x->getObject());
            return object.empty() ? "" : object + "." + x->getMember();
        }
        return "";
    }
    static void named_parts(const Expression *e, vector<const Expression *> &out) {
        if (!path_of(e).empty()) { out.push_back(e); return; }
        if (dynamic_cast<const CallMethodExp *>(e) || dynamic_cast<const CallFuncExp *>(e) || dynamic_cast<const MemberAccess *>(e)) return;
        for (auto child : e->children()) if (child) named_parts(child, out);
    }
    // Returns whether the program can go wrong in this state.
    bool can_fail(const State &s, const Risk &risk) {
        bool any = false;
        Diagnostic d;
        for (auto &failure : risk.failures) {
            bool constant = false;
            for (auto &l : failure.le) constant = constant || (l.is_constant() && l.constant > 0);
            if (constant) continue;
            auto c = condition(s);
            c.against = failure;
            c.origin = risk.origin;
            describe(c, s);
            const auto verdict = concluded(c, s, report(c), without_invariants() ? &doubted : nullptr);
            if (verdict.kind == Verdict::PROVED || (way == INDUCTION && by_induction({s}, failure))) continue;
            any = true;
            const bool certain = verdict.kind == Verdict::VIOLATED;
            if (!certain && !d.code.empty()) continue;
            d = diagnostic(c.origin);
            d.code = risk.kind + (!certain ? ".unproved" : risk.kind == "array" ? ".bounds" : ".zero");
            d.message = "'" + d.clause + "' in " + d.target;
            if (!certain) {
                d.message += (risk.kind == "array" ? " may be out of bounds, because " : " may divide by zero, because ") + verdict.reason;
                continue;
            }
            string example;
            for (auto &v : risk.values) {
                if (no_integer(v.second) || is_reference(v.second.base)) continue;
                const string n = number_in(v.second, verdict.example);
                if (n.empty()) continue;
                d.values.push_back({v.first, n});
                example += (example.empty() ? "" : ", ") + v.first + " = " + n;
            }
            d.message += (risk.kind == "array" ? " is out of bounds" : " divides by zero") + (example.empty() ? "" : " when " + example);
            break;
        }
        if (any && found.reported.insert(key(d)).second) found.risks.push_back(d);
        return any;
    }
    void show(State s, vector<pair<string, Value>> &values, const Expression *e) {
        vector<const Expression *> parts;
        named_parts(e, parts);
        for (auto part : parts) {
            string name = path_of(part);
            bool shown = name == "this";
            for (auto &v : values) shown = shown || v.first == name;
            if (shown) continue;
            Evaluating nothing(checking, OTHER_CLAUSE);
            const size_t spent = work; // a message must not make the code too complex
            Results r;
            try { r = eval(part, s); } catch (const TooComplex &) {}
            work = spent;
            if (r.size() == 1 && r[0].second.base != VarType::STRUCT) values.push_back({name, r[0].second});
        }
    }
    // Checks the index of an array. Returns false if it is always wrong, which
    // ends the program.
    bool inside(State &s, const ArrayIndex *x, const Value &array, const Value &index) {
        if (quiet || checking == OTHER_CLAUSE) return true;
        Lin length;
        auto fixed = s.heap.find(size_of(array));
        if (array.base == VarType::ARRAY) length = read_length(s, array).e;
        else if (fixed != s.heap.end()) length = fixed->second.e;
        else return true; // nothing is known about the size of a pointer or string
        if (is_reference(index.base) || no_integer(index)) return true;
        const Lin negative = combine(index.e, number(1), 1), beyond = combine(length, index.e, -1);
        Risk risk{"array", {x->location, label_of(unit), x->text}, {{{negative}, {}}, {{beyond}, {}}}, {}};
        if (!dynamic_cast<const IntExp *>(x->getIndex())) risk.values.push_back({x->index_text, index});
        risk.values.push_back({array.base == VarType::ARRAY ? x->pointer_text + ".length" : "the size of " + x->pointer_text, integer(length)});
        show(s, risk.values, x->getIndex());
        // Only dynamic arrays are checked when the program runs.
        if (!can_fail(s, risk) || checking != CODE || array.base != VarType::ARRAY) return true;
        rely(s, index);
        return assume_le(s, scaled(index.e, -1)) && assume_le(s, combine(number(1), beyond, -1));
    }
    void divides(State &s, const Expression *e, const Lin &divisor) {
        if (quiet || checking == OTHER_CLAUSE || (divisor.is_constant() && divisor.constant)) return;
        auto division = dynamic_cast<const DivExp *>(e);
        auto remainder = dynamic_cast<const ModExp *>(e);
        if (!division && !remainder) return;
        Risk risk{"division", {division ? division->location : remainder->location, label_of(unit), division ? division->text : remainder->text},
                  {{{divisor, scaled(divisor, -1)}, {}}}, {}};
        auto right = e->children()[1];
        if (!dynamic_cast<const IntExp *>(right))
            risk.values.push_back({division ? division->right_text : remainder->right_text, integer(divisor)});
        show(s, risk.values, right);
        if (can_fail(s, risk) && checking == CODE && !divisor.is_constant()) s.ne.push_back(divisor);
    }

    // ----- Statements -----

    States exec(const Statement *statement, const States &states) {
        States out;
        for (auto &s : states) {
            if (s.returned || !statement) { out.push_back(s); continue; }
            auto ends = exec_one(statement, s);
            out.insert(out.end(), ends.begin(), ends.end());
            limit(out.size());
        }
        return out;
    }
    static States without_values(const Results &results) {
        States states;
        for (auto &r : results) states.push_back(r.first);
        return states;
    }
    static States without_lists(const Lists &results) {
        States states;
        for (auto &r : results) states.push_back(r.first);
        return states;
    }
    States exec_one(const Statement *statement, State s) {
        if (statement && !statement->location.empty()) this->statement = statement->location;
        if (dynamic_cast<const ContractBlock *>(statement)) return {s}; // checked separately
        if (auto x = dynamic_cast<const Block *>(statement)) {
            // Keep the variables that inner ones hide.
            std::set<string> names;
            for (auto child : x->getStatements())
                if (auto d = dynamic_cast<const DeclVarSt *>(child)) names.insert(d->getDecl()->getId());
            string mark = "^" + to_string((long long)(size_t)x) + "^";
            for (auto &name : names) if (s.vars.count(name)) s.vars.change()[mark + name] = s.vars.at(name);
            States states{s};
            for (auto child : x->getStatements()) states = exec(child, states);
            for (auto &end : states)
                for (auto &name : names) {
                    end.vars.change().erase(name);
                    if (end.vars.count(mark + name)) { end.vars.change()[name] = end.vars.at(mark + name); end.vars.change().erase(mark + name); }
                }
            return states;
        }
        if (auto x = dynamic_cast<const DeclVarSt *>(statement)) {
            auto d = x->getDecl();
            auto t = declared(d);
            auto initialized = dynamic_cast<const InitializedDeclVar *>(d);
            if (!initialized) {
                Value v = integer(number(0));
                if (dynamic_cast<const DeclArrayVar *>(d)) v = unknown(VarType::POINTER, "", false, "the elements of arrays are not followed");
                else if (is_float_type(t.base_type)) v = real_value(real_constant(0));
                v.base = dynamic_cast<const DeclArrayVar *>(d) ? VarType::POINTER : t.base_type;
                auto array = dynamic_cast<const DeclArrayVar *>(d);
                s.vars.change()[d->getId()] = array ? v : local(d->getId(), v); // no pointer changes where an array is
                if (array) s.heap.change()[size_of(v)] = integer(number(array->getNum()));
                if (auto x = dynamic_cast<const InitializedDeclArrayVar *>(d)) return without_lists(eval_all(x->getValues(), s));
                return {s};
            }
            States out;
            for (auto &r : eval(initialized->getInit(), s)) {
                Value v = r.second;
                if (t.base_type != VarType::INFERRED) v = converted(r.first, v, t, initialized->getInit());
                else if (v.base == VarType::STRUCT) v = copied(r.first, v);
                else if (v.base == VarType::INT || v.base == VarType::CHAR) v.base = VarType::LONG;
                else if (v.base == VarType::FLOAT) v.base = VarType::DOUBLE;
                r.first.vars.change()[d->getId()] = local(d->getId(), v);
                out.push_back(r.first);
            }
            return out;
        }
        if (auto x = dynamic_cast<const IfSt *>(statement)) {
            States yes, no;
            branch(x->getCond(), s, yes, no);
            auto out = exec(x->getTrueSt(), yes), other = exec(x->getFalseSt(), no);
            out.insert(out.end(), other.begin(), other.end());
            return out;
        }
        if (auto x = dynamic_cast<const WhileSt *>(statement)) return loop({x->getCond(), x->getBody(), nullptr, x->location}, {s});
        if (auto x = dynamic_cast<const ForSt *>(statement))
            return loop({x->getCond(), x->getBody(), x->getProceed(), x->location}, without_values(eval(x->getInit(), s)));
        if (auto x = dynamic_cast<const ReturnSt *>(statement)) {
            States out;
            auto type = narrow.find(unit);
            for (auto &r : eval(x->getExpr(), s)) {
                if (type != narrow.end() && !is_reference(r.second.base)) {
                    TypeInfo t;
                    t.base_type = type->second;
                    r.second = converted(r.first, r.second, t, x->getExpr());
                } else if (is_float_value(r.second)) { // it becomes an integer
                    r.second = unknown(VarType::INFERRED, "", false, kFloating);
                }
                r.first.result = r.second.base == VarType::STRUCT ? copied(r.first, r.second) : r.second;
                r.first.returned = true;
                out.push_back(r.first);
            }
            return out;
        }
        if (auto x = dynamic_cast<const ExpressionSt *>(statement)) {
            ignored = x->getExpr();
            return without_values(eval(x->getExpr(), s));
        }
        if (auto x = dynamic_cast<const CallMethodSt *>(statement)) return without_values(eval(x->getCall(), s));
        if (auto x = dynamic_cast<const CallFuncSt *>(statement)) {
            CallFuncExp call(x->getId(), x->getArgs());
            ignored = &call;
            auto after = without_values(eval(&call, s));
            ignored = nullptr; // `call` ends here
            return after;
        }
        if (auto x = dynamic_cast<const ContractSt *>(statement)) { // `expect`
            States yes, no;
            branch(x->getCond(), s, yes, no);
            return yes;
        }
        throw TooComplex();
    }
    // Collects the assigned variables, and also ".field" for assigned fields,
    // ".()field" for those that a method is called on, "()name" for calls, "[]"
    // for what may change an array, "[]=" for what may change an element of one,
    // maybe through a pointer, "&name" for a variable that a pointer may refer to
    // and "&name." for one of its fields. "a loop" stands for one.
    static void changed_members(const Expression *e, std::set<string> &names, const string &mark = ".") {
        for (auto m = dynamic_cast<const MemberAccess *>(e); m; m = dynamic_cast<const MemberAccess *>(m->getObject()))
            names.insert(mark + m->getMember());
    }
    // Whether arithmetic uses a floating-point number for sure. Otherwise it
    // does if one of the `variables`, each followed by a space, is one.
    static bool fractional(const Expression *e, string &variables) {
        if (dynamic_cast<const FloatExp *>(e)) return true;
        if (auto x = dynamic_cast<const Variable *>(e)) variables += x->getVarName() + " ";
        if (!(dynamic_cast<const AddExp *>(e) || dynamic_cast<const SubExp *>(e) || dynamic_cast<const MulExp *>(e) ||
              dynamic_cast<const DivExp *>(e) || dynamic_cast<const ModExp *>(e))) return false;
        for (auto child : e->children()) if (fractional(child, variables)) return true;
        return false;
    }
    // Whether code may divide by an integer that is 0, without following it.
    bool may_divide(const string &name) {
        auto &names = mentioned(name);
        std::set<string> fractions;
        for (auto p : bodies.at(name).second)
            if (p->getType() == VarType::FLOAT || p->getType() == VarType::DOUBLE) fractions.insert(p->getId());
        for (auto it = names.lower_bound("/"); it != names.end() && (*it)[0] == '/'; ++it) {
            bool fraction = false;
            for (size_t at = 1, end; (end = it->find(' ', at)) != string::npos; at = end + 1) {
                string variable = it->substr(at, end - at);
                fraction = fraction || ((fractions.count(variable) || names.count("." + variable + " is a fraction")) &&
                                        !names.count("." + variable + " is not a fraction"));
            }
            if (!fraction) return true;
        }
        return false;
    }
    static void assigned(const Expression *e, std::set<string> &names) {
        if (!e) return;
        if (auto x = dynamic_cast<const Assign *>(e)) {
            if (auto v = dynamic_cast<const Variable *>(x->getLeftSide())) names.insert(v->getVarName());
            else names.insert("[]");
            const Expression *root = x->getLeftSide();
            while (auto m = dynamic_cast<const MemberAccess *>(root)) root = m->getObject();
            if (dynamic_cast<const ArrayIndex *>(root) || dynamic_cast<const Access *>(root)) names.insert("[]=");
            changed_members(x->getLeftSide(), names);
            assigned(x->getLeftSide(), names); assigned(x->getExpr(), names);
        }
        if (auto x = dynamic_cast<const Address *>(e))
            if (auto v = dynamic_cast<const Variable *>(x->children()[0])) { names.insert(v->getVarName()); names.insert("&" + v->getVarName()); }
        if (auto x = dynamic_cast<const Address *>(e)) {
            const Expression *root = x->children()[0];
            changed_members(root, names);
            while (auto m = dynamic_cast<const MemberAccess *>(root)) root = m->getObject();
            if (auto v = dynamic_cast<const Variable *>(root)) names.insert("&" + v->getVarName() + ".");
        }
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) {
            names.insert("()" + x->getMethodName()); names.insert("[]");
            changed_members(x->getObject(), names, ".()");
        }
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) names.insert("()" + x->getId());
        if (auto x = dynamic_cast<const ClassInit *>(e)) names.insert("()" + x->getClassName());
        auto parts = e->children();
        if (auto x = dynamic_cast<const MemberAccess *>(e)) parts = {x->getObject()};
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) parts = x->getArgs();
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) { parts = x->getArgs(); parts.push_back(x->getObject()); }
        if (auto x = dynamic_cast<const ClassInit *>(e)) parts = x->getArgs();
        if (auto x = dynamic_cast<const StructInit *>(e)) parts = x->getValues();
        if (auto x = dynamic_cast<const ArrayLiteralExp *>(e)) parts = x->getElements();
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) parts = {x->getPointer(), x->getIndex()};
        // What inside() and divides() may have to check.
        if (dynamic_cast<const ArrayIndex *>(e)) names.insert("[i]");
        if (dynamic_cast<const DivExp *>(e) || dynamic_cast<const ModExp *>(e)) {
            auto constant = dynamic_cast<const IntExp *>(parts[1]);
            string variables;
            if (!fractional(e, variables) && !(constant && constant->getValue())) names.insert("/" + variables);
        }
        for (auto part : parts) assigned(part, names);
    }
    static void assigned(const Statement *s, std::set<string> &names) {
        if (auto x = dynamic_cast<const Block *>(s)) for (auto child : x->getStatements()) assigned(child, names);
        if (auto x = dynamic_cast<const DeclVarSt *>(s)) {
            auto type = x->getDecl()->getType();
            names.insert("." + x->getDecl()->getId() + (type == VarType::FLOAT || type == VarType::DOUBLE ? " is a fraction" : " is not a fraction"));
            if (auto d = dynamic_cast<const InitializedDeclVar *>(x->getDecl())) assigned(d->getInit(), names);
            if (auto d = dynamic_cast<const InitializedDeclArrayVar *>(x->getDecl())) for (auto value : d->getValues()) assigned(value, names);
        }
        if (auto x = dynamic_cast<const IfSt *>(s)) { assigned(x->getCond(), names); assigned(x->getTrueSt(), names); assigned(x->getFalseSt(), names); }
        if (dynamic_cast<const WhileSt *>(s) || dynamic_cast<const ForSt *>(s)) names.insert("a loop");
        if (auto x = dynamic_cast<const WhileSt *>(s)) { assigned(x->getCond(), names); assigned(x->getBody(), names); }
        if (auto x = dynamic_cast<const ForSt *>(s)) {
            assigned(x->getInit(), names); assigned(x->getCond(), names); assigned(x->getProceed(), names); assigned(x->getBody(), names);
        }
        if (auto x = dynamic_cast<const ReturnSt *>(s)) assigned(x->getExpr(), names);
        if (auto x = dynamic_cast<const ExpressionSt *>(s)) assigned(x->getExpr(), names);
        if (auto x = dynamic_cast<const CallFuncSt *>(s)) { names.insert("()" + x->getId()); for (auto arg : x->getArgs()) assigned(arg, names); }
        if (auto x = dynamic_cast<const CallMethodSt *>(s)) assigned(x->getCall(), names);
        if (auto x = dynamic_cast<const ContractSt *>(s)) assigned(x->getCond(), names);
    }

    // ----- Termination -----

    // The numbers that a condition compares, as `a - b` and `b - a`.
    static void compared(const Expression *e, Differences &out) {
        if (!e) return;
        auto parts = e->children();
        if (dynamic_cast<const LTExp *>(e) || dynamic_cast<const LEExp *>(e) || dynamic_cast<const GTExp *>(e) ||
            dynamic_cast<const GEExp *>(e) || dynamic_cast<const EQExp *>(e) || dynamic_cast<const NEExp *>(e)) {
            out.push_back({parts[0], parts[1]});
            out.push_back({parts[1], parts[0]});
            return;
        }
        if (dynamic_cast<const Variable *>(e) || dynamic_cast<const MemberAccess *>(e)) { // as in `while (n)`
            out.push_back({e, nullptr});
            out.push_back({nullptr, e});
            return;
        }
        if (auto call = dynamic_cast<const CallFuncExp *>(e)) parts = call->getArgs();
        else if (!(dynamic_cast<const LogicalExp *>(e) || dynamic_cast<const MulExp *>(e) || dynamic_cast<const AddExp *>(e))) return;
        for (auto part : parts) compared(part, out);
    }
    static void compared(const Statement *s, Differences &out) {
        if (auto x = dynamic_cast<const Block *>(s)) for (auto child : x->getStatements()) compared(child, out);
        if (auto x = dynamic_cast<const IfSt *>(s)) { compared(x->getCond(), out); compared(x->getTrueSt(), out); compared(x->getFalseSt(), out); }
    }
    // Whether evaluating the expression changes nothing and uses only names of the state.
    bool steady(const Expression *e, const State &s) {
        if (dynamic_cast<const IntExp *>(e) || dynamic_cast<const ThisExpr *>(e)) return true;
        if (auto x = dynamic_cast<const Variable *>(e)) return s.vars.count(x->getVarName()) > 0;
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return steady(x->getObject(), s);
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) { // the length of an array
            if (!x->getArgs().empty() || !steady(x->getObject(), s)) return false;
            auto object = eval(x->getObject(), s);
            return object.size() == 1 && object[0].second.base == VarType::ARRAY;
        }
        if (!(dynamic_cast<const AddExp *>(e) || dynamic_cast<const SubExp *>(e) || dynamic_cast<const MulExp *>(e))) return false;
        for (auto child : e->children()) if (!steady(child, s)) return false;
        return true;
    }
    bool amount(State &s, const Expression *e, Lin &out) {
        if (!e) return true;
        if (!steady(e, s)) return false;
        auto r = eval(e, s);
        if (r.size() != 1 || no_integer(r[0].second) || is_reference(r[0].second.base) || r[0].second.base == VarType::STRUCT) return false;
        s = r[0].first;
        out = r[0].second.e;
        return true;
    }
    Measures measured(State &s, const Differences &differences) {
        Measures out;
        const size_t spent = work; // this must not make the code too complex
        quiet++;
        for (size_t i = 0; i < differences.size(); ++i) {
            State after = s;
            Lin a, b;
            try {
                if (!amount(after, differences[i].first, a) || !amount(after, differences[i].second, b)) continue;
            } catch (const TooComplex &) { continue; }
            s = after;
            out.push_back({(int)i, combine(a, b, -1)});
        }
        quiet--;
        work = spent;
        return out;
    }
    Step step(const string &from, const string &to, const State &s, const Measures &before, const Measures &after) const {
        Step out{from, to, {}};
        for (auto &old : before)
            for (auto &now : after) {
                if (from.empty() && old.first != now.first) continue; // a loop
                Lin change = combine(now.second, old.second, -1);
                if (!always_le(s, change)) continue;
                out.arcs[{old.first, now.first}] = always_le(s, combine(change, number(1), 1)) && always_le(s, scaled(old.second, -1));
            }
        return out;
    }
    // What may become less with every recursive call: a parameter, or a
    // difference that the function checks.
    const Differences &measures_of(const string &name) {
        auto known = unit_measures.find(name);
        if (known != unit_measures.end()) return known->second;
        Differences all, &out = unit_measures[name];
        auto &body = bodies.at(name);
        std::set<string> params{"this"};
        for (auto p : body.second) {
            params.insert(p->getId());
            auto type = p->getType();
            if (type == VarType::INT || type == VarType::LONG || type == VarType::CHAR) out.push_back({new Variable(p->getId()), nullptr});
        }
        compared(body.first, all);
        State names;
        for (auto &p : params) names.vars.change()[p];
        auto usable = [&](const Expression *e) {
            try { return !e || steady(e, names); } catch (const TooComplex &) { return false; } // the types are not known here
        };
        for (auto &d : all) if (out.size() < 8 && usable(d.first) && usable(d.second)) out.push_back(d);
        return out;
    }
    bool calls_back(const string &name) const {
        auto mine = groups.find(unit), other = groups.find(name);
        return mine != groups.end() && other != groups.end() && mine->second == other->second;
    }
    void recursive_call(State &s, const vector<string> &units, const vector<Value> &args, const Value *self, const string &site) {
        if (quiet || checking != CODE) return;
        for (auto &name : units) {
            if (!calls_back(name) || !bodies.count(name)) continue;
            map<string, Value> scope;
            auto &params = bodies.at(name).second;
            bool same = name == unit && units.size() == 1; // called again with the same values
            for (size_t i = 0; i < params.size() && i < args.size(); ++i) {
                scope[params[i]->getId()] = args[i];
                same = same && always_zero(s, combine(args[i].e, s.entry.at(params[i]->getId()).e, -1));
            }
            if (self) {
                scope["this"] = *self;
                same = same && always_zero(s, combine(self->e, s.entry.at("this").e, -1));
            }
            State inner = s;
            enter(inner, scope);
            auto after = measured(inner, measures_of(name));
            ending.calls.push_back(step(unit, name, inner, measures_at_entry, after));
            if (ending.call_site.empty()) ending.call_site = site;
            if (units.size() == 1) s.needs.insert(name);
            size_t dot = name.find('.');
            for (auto &value : args) same = same && !value.overflow;
            if (!same || s.overflow || !happens(s) ||
                !in.impurity(dot == string::npos ? "" : name.substr(0, dot), name.substr(dot == string::npos ? 0 : dot + 1)).empty()) continue;
            vector<pair<string, Value>> values;
            for (auto p : params) values.push_back({p->getId(), s.entry.at(p->getId())});
            never(s, site, values, "'" + name + "' never returns", ", because it calls itself with the same values");
        }
    }
    // Whether the program certainly can get to this state.
    bool happens(const State &s, Model *model = nullptr) const {
        if (!s.vague.empty() || !s.doubt.empty() || without_invariants()) return false;
        auto c = condition(s);
        add_path(c, s);
        const auto verdict = answer(quick, c, report_numbers);
        if (model) *model = verdict.example;
        return verdict.kind == Verdict::VIOLATED;
    }
    void never(const State &s, const string &site, const vector<pair<string, Value>> &values, const string &what, const string &why) {
        Model model;
        happens(s, &model);
        Diagnostic d;
        d.code = "termination.never"; d.location = site; d.target = label_of(unit);
        string example;
        for (auto &v : values) {
            if (no_integer(v.second) || is_reference(v.second.base) || v.second.base == VarType::STRUCT) continue;
            const string n = number_in(v.second, model);
            if (n.empty()) continue;
            d.values.push_back({v.first, n});
            example += (example.empty() ? "" : ", ") + v.first + " = " + n;
        }
        d.message = what + (example.empty() ? "" : " when " + example) + why;
        for (auto &other : ending.never) if (key(other) == key(d)) return;
        ending.never.push_back(d);
    }
    static bool is_constant(const Expression *e) {
        if (!e || dynamic_cast<const IntExp *>(e)) return true;
        auto parts = e->children();
        for (auto part : parts) if (!is_constant(part)) return false;
        return !parts.empty() && !dynamic_cast<const Address *>(e);
    }

    // ----- Loops -----

    struct Loop {
        const Expression *cond;
        const Statement *body;
        const Expression *step;
        string location;
        std::set<string> names = {};  // what assigned() finds
        vector<string> numbers = {};  // those that are integers, and then arrays whose lengths are; see add_lengths()
        string text() const { return location.empty() ? "a loop" : "the loop at " + location; }
    };
    // Gives an expression that is always <= 0 where the condition of a loop is
    // checked. Returns false if it cannot tell.
    typedef std::function<bool(State &, Lin &)> Bound;
    // A quantifier of the contract of the unit, for the names of the code. The
    // body has the same result for all numbers of the range; see general().
    struct Filling {
        const QuantifierExp *q;
        string result;    // the variable that is returned, if the body uses `result`
        string number;    // the variable that is used as the end of the range, or ""
        bool upper;       // whether it is the upper end
        long long offset; // what is added to it
    };
    // What holds whenever the condition of a loop is checked.
    struct Invariants {
        vector<Bound> bounds;
        vector<Relation> relations; // over the indices of Loop::numbers
        vector<Filling> fillings;
        int overflow = 0;           // only true as long as this does not wrap around; see State::overflow
    };
    // A loop may also change the lengths of arrays. Each array has a variable here, with a name
    // that the code cannot use, as the references to it may change.
    static bool is_length(const string &name) { return name[0] == '#'; }
    static const Value &number_in(const State &s, const string &name) {
        const Value &v = s.vars.at(name);
        if (!is_length(name)) return v;
        auto length = s.heap.find(length_of(v));
        if (length == s.heap.end()) throw TooComplex();
        return length->second;
    }
    void add_lengths(Loop &l, State &s) {
        if (!thorough || !written_in_loop(l.names).arrays) return;
        map<string, Value> added;
        vector<Value> used; // some may not have been asked for their length yet
        for (auto &v : s.vars) if (v.second.base == VarType::ARRAY) used.push_back(v.second);
        for (auto &v : s.heap) if (v.second.base == VarType::ARRAY) used.push_back(v.second);
        for (size_t i = 0; i < used.size() && i < kMostRelated; ++i) if (!(used[i].e == Lin())) read_length(s, used[i]);
        for (auto &entry : s.heap) {
            if (entry.first.owner != "Array" || entry.first.path != "length" || l.numbers.size() >= kMostRelated) continue;
            Value array = integer(entry.first.object);
            array.base = VarType::ARRAY;
            l.numbers.push_back("#" + std::to_string(s.vars.size() + added.size()));
            added[l.numbers.back()] = array;
        }
        for (auto &array : added) s.vars.change().insert(array);
        tell_all_apart(s);
    }
    // Simple facts that may hold in every iteration: a variable only grows or
    // only shrinks, two variables change together, and `i <= n` for `i < n`.
    vector<Bound> guesses(const Loop &l, const State &start) {
        vector<Bound> out;
        auto &numbers = l.numbers;
        auto add_bound = [&](const string &a, const string &b, int sign) {
            Lin first = number_in(start, a).e;
            if (!b.empty()) first = combine(first, number_in(start, b).e, -1);
            out.push_back([=](State &s, Lin &l) {
                Lin now = number_in(s, a).e;
                if (!b.empty()) now = combine(now, number_in(s, b).e, -1);
                l = scaled(combine(now, first, -1), sign);
                return true;
            });
        };
        const size_t variables = std::count_if(numbers.begin(), numbers.end(), [](auto &name) { return !is_length(name); });
        const size_t paired = numbers.size() <= 6 ? numbers.size() : variables <= 6 ? variables : 0;
        for (size_t i = 0; i < variables; ++i) {
            const string name = numbers[i];
            out.push_back([=](State &s, Lin &l) { l = scaled(s.vars.at(name).e, -1); return true; }); // never negative
        }
        for (size_t i = 0; i < numbers.size(); ++i)
            for (int sign : {1, -1}) {
                add_bound(numbers[i], "", sign);
                for (size_t j = i + 1; j < paired; ++j) add_bound(numbers[i], numbers[j], sign);
            }
        const Expression *low = nullptr, *high = nullptr;
        if (auto x = dynamic_cast<const LTExp *>(l.cond)) { low = x->getLeft(); high = x->getRight(); }
        if (auto x = dynamic_cast<const GTExp *>(l.cond)) { low = x->getRight(); high = x->getLeft(); }
        long long slack = 0;
        if (auto x = dynamic_cast<const LEExp *>(l.cond)) { low = x->getLeft(); high = x->getRight(); slack = 1; }
        if (auto x = dynamic_cast<const GEExp *>(l.cond)) { low = x->getRight(); high = x->getLeft(); slack = 1; }
        auto add_order = [&](const Expression *low, const Expression *high, long long slack, bool guess) {
            out.push_back([=](State &s, Lin &l) {
                if (guess && !(steady(low, s) && steady(high, s))) return false;
                vector<Value> lefts;
                auto rights = eval_both(low, high, s, lefts);
                if (rights.size() != 1 || no_integer(lefts[0]) || no_integer(rights[0].second)) return false;
                if (guess && (is_reference(lefts[0].base) || is_reference(rights[0].second.base))) return false;
                s = rights[0].first;
                l = combine(combine(lefts[0].e, rights[0].second.e, -1), number(slack), -1);
                return true;
            });
        };
        if (low) add_order(low, high, slack, false);
        // `i != n` may count up or down to `n`, and so may `if (i == n) return 0;`.
        Differences checked;
        if (dynamic_cast<const NEExp *>(l.cond)) compared(l.cond, checked);
        if (is_constant(l.cond)) compared(l.body, checked);
        for (size_t i = 0; i < checked.size() && i < 8; ++i)
            if (checked[i].first && checked[i].second) add_order(checked[i].first, checked[i].second, 0, true);
        return out;
    }
    bool bounded(State s, const Bound &bound) {
        Lin l;
        return bound(s, l) && always_le(s, l);
    }
    // An expression that is 0 in the states where the relation holds.
    static Lin difference(const Loop &l, const State &s, const Relation &relation) {
        Lin sum = scaled(relation.is, -1);
        for (auto &term : relation.of.terms) sum = combine(sum, number_in(s, l.numbers[term.first]).e, term.second);
        return sum;
    }
    bool related(const Loop &l, const State &s, const Relation &relation) const { return always_zero(s, difference(l, s, relation)); }
    // The combinations of the relations that hold in a state.
    vector<Relation> still_related(const Loop &l, const State &s, const vector<Relation> &relations) const {
        vector<Lin> values;
        for (auto &relation : relations) values.push_back(difference(l, s, relation));
        Elimination rows(zeros(s, values));
        vector<Relation> out;
        for (size_t i = 0; i < relations.size(); ++i) {
            Relation relation = relations[i];
            if (!rows.insert(values[i], relation)) out.push_back(relation);
        }
        return out;
    }
    // The state before any iteration, where all that the loop changes is unknown.
    bool some_iteration(const Loop &l, State &s, const Invariants &known) {
        for (auto &name : l.names) {
            auto it = s.vars.find(name);
            if (it == s.vars.end()) continue;
            const Value &v = it->second;
            const Value changed = local(name, unknown(v.base, v.type, true, l.text() + " changes '" + name + "'", v.info));
            s.vars.change()[name] = changed;
        }
        forget(s, written_in_loop(l.names), nullptr, l.text() + " may change a value", true);
        for (auto &name : l.numbers) roles[number_in(s, name).e.terms.begin()->first].loop = true;
        for (auto &relation : known.relations)
            if (!assume_eq(s, difference(l, s, relation))) return false;
        for (auto &bound : known.bounds) {
            Lin e;
            if (bound(s, e) && !assume_le(s, e)) return false;
        }
        for (auto &filling : known.fillings) assume_filled(s, filling);
        return true;
    }
    // Keeps what is true before the loop and, if it is true before an
    // iteration, also after it. The relations start as "every variable has its
    // first value". Each iteration leaves only the combinations that it
    // respects, so `i = i + 1; s = s + 2;` leaves `s - 2 * i`.
    static int relied_on(const Loop &l, const State &s) {
        for (auto &name : l.numbers) if (number_in(s, name).overflow) return number_in(s, name).overflow;
        return s.overflow;
    }
    Invariants inductive(const Loop &l, const State &start, bool with_relations) {
        Invariants known;
        for (auto &bound : guesses(l, start)) if (bounded(start, bound)) known.bounds.push_back(bound);
        if (with_relations)
            for (size_t i = 0; i < l.numbers.size(); ++i) known.relations.push_back({atom((int)i), number_in(start, l.numbers[i]).e});
        while (!known.bounds.empty() || !known.relations.empty()) {
            State s = start;
            s.overflow = 0; s.uncertain = false; // nothing is reported from here
            if (!some_iteration(l, s, known)) break;
            States yes, no;
            if (l.cond) branch(l.cond, s, yes, no); else yes.push_back(s);
            vector<bool> holds(known.bounds.size(), true);
            auto relations = known.relations;
            bool proved = true;
            known.overflow = 0;
            for (auto &end : exec(l.body, yes)) {
                if (end.returned) continue;
                for (auto &r : eval(l.step, end)) {
                    if (!known.overflow) known.overflow = relied_on(l, r.first);
                    for (size_t i = 0; i < holds.size(); ++i) holds[i] = holds[i] && bounded(r.first, known.bounds[i]);
                    relations = still_related(l, r.first, relations);
                    for (auto &relation : known.relations) proved = proved && related(l, r.first, relation);
                }
            }
            vector<Bound> bounds;
            for (size_t i = 0; i < holds.size(); ++i) if (holds[i]) bounds.push_back(known.bounds[i]);
            bool same = bounds.size() == known.bounds.size() && relations.size() == known.relations.size();
            // The elimination only suggests relations. The solver has to agree.
            for (auto &relation : known.relations) proved = proved && (!same || related(l, start, relation));
            if (same && proved) break;
            if (same) relations.clear();
            known.bounds = bounds;
            known.relations = relations;
            known.overflow = 0;
        }
        if (!known.overflow) known.overflow = relied_on(l, start);
        return known;
    }
    Invariants loop_invariants(const Loop &l, const State &start) {
        Invariants known;
        // An outer loop looks for relations, which also needs those of this one.
        if (relating) return inductive(l, start, l.numbers.size() <= kMostRelated);
        const bool outer = simple, outer_strict = strict;
        quiet++;
        simple = true;
        strict = strict || !thorough;
        try { known = inductive(l, start, false); } catch (const TooComplex &) {}
        simple = outer;
        strict = outer_strict;
        if (thorough && !simple && !l.numbers.empty() && l.numbers.size() <= kMostRelated && inference < kMostInference) {
            // This has its own limit, so that no method becomes too complex by it.
            size_t spent = work;
            work = 0;
            most_work = (kMostInference - inference + 1) / 2;
            relating = true;
            try {
                auto more = inductive(l, start, true);
                known.bounds.insert(known.bounds.end(), more.bounds.begin(), more.bounds.end());
                known.relations = more.relations;
                if (!known.overflow) known.overflow = more.overflow;
            } catch (const TooComplex &) {}
            relating = false;
            inference += work;
            work = spent;
            most_work = kMostWork;
        }
        if (thorough && !simple) find_fillings(l, start, known);
        quiet--;
        return known;
    }

    // ----- Loops over the elements of arrays -----
    //
    // `while (i < a.length) { a[i] = 0; i = i + 1; }` keeps what a contract says
    // about `0..a.length` true for `0..i`. So the facts that are tried are the
    // quantifiers of the contract, with a loop variable as one end of the range.

    static void quantifiers_in(const Expression *e, vector<const QuantifierExp *> &out) {
        if (!e) return;
        if (auto q = dynamic_cast<const QuantifierExp *>(e)) { out.push_back(q); return; }
        for (auto child : operands(e)) quantifiers_in(child, out);
    }
    static bool uses_result(const Expression *e) {
        if (auto x = dynamic_cast<const Variable *>(e)) return x->getVarName() == "result$";
        for (auto child : operands(e)) if (child && uses_result(child)) return true;
        return false;
    }
    static void returned_variables(const Statement *s, std::set<string> &names) {
        if (auto x = dynamic_cast<const Block *>(s)) for (auto child : x->getStatements()) returned_variables(child, names);
        if (auto x = dynamic_cast<const IfSt *>(s)) { returned_variables(x->getTrueSt(), names); returned_variables(x->getFalseSt(), names); }
        if (auto x = dynamic_cast<const WhileSt *>(s)) returned_variables(x->getBody(), names);
        if (auto x = dynamic_cast<const ForSt *>(s)) returned_variables(x->getBody(), names);
        if (auto x = dynamic_cast<const ReturnSt *>(s))
            if (auto v = dynamic_cast<const Variable *>(x->getExpr())) names.insert(v->getVarName());
    }
    vector<Filling> possible_fillings(const Loop &l, const State &start) {
        vector<Filling> out;
        auto contract = in.contracts.find(unit);
        if (contract == in.contracts.end()) return out;
        vector<const QuantifierExp *> all;
        for (auto list : {&contract->second.ensures, &contract->second.requires_})
            for (auto clause : *list) quantifiers_in(clause->getCond(), all);
        if (all.empty()) return out;
        std::set<string> results;
        returned_variables(bodies.at(unit).first, results);
        for (auto q : all) {
            vector<string> names;
            if (!uses_result(q)) names.push_back("");
            else for (auto &name : results) if (start.vars.count(name)) names.push_back(name);
            for (auto &result : names) {
                out.push_back({q, result, "", false, 0});
                for (auto &number : l.numbers)
                    if (!is_length(number)) for (auto end : {pair<bool, long long>{true, 0}, {false, 0}, {false, 1}}) out.push_back({q, result, number, end.first, end.second});
            }
        }
        if (out.size() > kMostFillings) out.resize(kMostFillings);
        return out;
    }
    // Calls `use` where the names are those of the contract, with both ends of the range.
    void with_range(State s, const Filling &f, const std::function<void(State &, const Lin &, const Lin &)> &use) {
        Evaluating nothing(checking, OTHER_CLAUSE);
        map<string, Value> scope = s.entry;
        for (auto p : bodies.at(unit).second) scope[p->getId() + "$in"] = s.entry.at(p->getId());
        if (!f.result.empty()) scope["result$"] = s.vars.at(f.result);
        if (!f.number.empty()) scope["end$"] = s.vars.at(f.number);
        enter(s, scope);
        vector<Value> lows;
        auto highs = eval_both(f.q->getLow(), f.q->getHigh(), s, lows);
        for (size_t i = 0; i < highs.size(); ++i) {
            State &state = highs[i].first;
            Value low = lows[i], high = highs[i].second;
            if (!f.number.empty()) {
                Value &end = f.upper ? high : low;
                end = state.vars.at("end$");
                end.e = combine(end.e, number(f.offset), 1);
            }
            for (auto end : {&low, &high}) if (no_integer(*end)) *end = unknown(VarType::LONG, "", true, tag_of(*end));
            rely(state, low); rely(state, high);
            use(state, low.e, high.e);
        }
    }
    // Whether it is certainly true in the state. `overflow` is what that relies on.
    bool filled(const State &s, const Filling &f, int &overflow) {
        bool holds = true;
        with_range(s, f, [&](State &state, const Lin &low, const Lin &high) {
            States all, some;
            if (holds) general(f.q, state, low, high, all, some);
            for (auto list : {&all, &some}) for (auto &end : *list) if (!overflow) overflow = end.overflow;
            for (auto &end : some) {
                if (!holds) break;
                auto c = condition(end);
                add_path(c, end);
                c.wants_example = false;
                holds = ask(c).kind == Verdict::PROVED;
            }
        });
        return holds;
    }
    void assume_filled(State &s, const Filling &f) {
        struct Quietly { // also if this becomes too complex
            int &quiet;
            explicit Quietly(int &quiet) : quiet(quiet) { quiet++; }
            ~Quietly() { quiet--; }
        } nothing(quiet);
        const size_t before = s.universals.size();
        States found;
        bool single = true;
        with_range(s, f, [&](State &state, const Lin &low, const Lin &high) {
            States all, some;
            general(f.q, state, low, high, all, some);
            single = single && found.empty() && all.size() == 1;
            found = all;
        });
        if (!single || found.empty() || found[0].universals.size() != before + 1 || !found[0].universals.back().usable) return;
        // The names may stand for null, and then it was only looked at where they do not.
        for (size_t i = s.ne.size(); i < found[0].ne.size(); ++i) {
            auto c = condition(s);
            c.against.le = {found[0].ne[i], scaled(found[0].ne[i], -1)};
            c.wants_example = false;
            if (ask(c).kind != Verdict::PROVED) return;
        }
        leave(found[0]);
        found[0].doubt = s.doubt; // it is a fact, not a choice
        s = found[0];
    }
    // `push` in every iteration makes an array as long as a variable says.
    vector<Bound> length_guesses(const Loop &l, const State &start) {
        vector<Bound> out;
        if (!resizes(l.names)) return out;
        for (auto &v : start.vars) {
            if (v.second.base != VarType::ARRAY || v.second.shared || is_length(v.first) || out.size() >= 24) continue;
            const string array = v.first;
            for (auto &name : l.numbers) {
                if (is_length(name)) break;
                State s = start;
                const Lin first = combine(read_length(s, s.vars.at(array)).e, s.vars.at(name).e, -1);
                for (int sign : {1, -1})
                    out.push_back([=](State &s, Lin &l) {
                        const Lin now = combine(read_length(s, s.vars.at(array)).e, s.vars.at(name).e, -1);
                        l = scaled(combine(now, first, -1), sign);
                        return true;
                    });
            }
        }
        return out;
    }
    // Adds what is true before the loop and, if it is true before an iteration,
    // also after it. What was known already is not looked at again.
    void find_fillings(const Loop &l, const State &start, Invariants &known) {
        auto fillings = possible_fillings(l, start);
        if (fillings.empty() || filling >= kMostFilling) return;
        filled_in = true;
        const size_t spent = work, asked = quantified;
        const int nested = quiet;
        work = quantified = 0;
        most_work = (kMostFilling - filling + 1) / 2;
        relating = true;
        vector<Bound> lengths;
        int overflow = 0, overflow_before = 0;
        try {
            vector<Filling> first;
            for (auto &f : fillings) if (filled(start, f, overflow_before)) first.push_back(f);
            fillings = first;
            if (!fillings.empty()) for (auto &bound : length_guesses(l, start)) if (bounded(start, bound)) lengths.push_back(bound);
            while (!fillings.empty()) {
                overflow = 0;
                Invariants now = known;
                now.bounds.insert(now.bounds.end(), lengths.begin(), lengths.end());
                now.fillings = fillings;
                State s = start;
                s.overflow = 0; s.uncertain = false; // nothing is reported from here
                if (!some_iteration(l, s, now)) break;
                States yes, no;
                if (l.cond) branch(l.cond, s, yes, no); else yes.push_back(s);
                vector<bool> holds(fillings.size(), true), fits(lengths.size(), true);
                for (auto &end : exec(l.body, yes)) {
                    if (end.returned) continue;
                    for (auto &r : eval(l.step, end)) {
                        if (!overflow) overflow = relied_on(l, r.first);
                        for (size_t i = 0; i < fits.size(); ++i) fits[i] = fits[i] && bounded(r.first, lengths[i]);
                        for (size_t i = 0; i < holds.size(); ++i) holds[i] = holds[i] && filled(r.first, fillings[i], overflow);
                    }
                }
                vector<Filling> kept;
                vector<Bound> bounds;
                for (size_t i = 0; i < holds.size(); ++i) if (holds[i]) kept.push_back(fillings[i]);
                for (size_t i = 0; i < fits.size(); ++i) if (fits[i]) bounds.push_back(lengths[i]);
                const bool same = kept.size() == fillings.size() && bounds.size() == lengths.size();
                fillings = kept;
                lengths = bounds;
                if (same) break;
            }
        } catch (const TooComplex &) { fillings.clear(); quiet = nested; }
        relating = false;
        filling += work;
        work = spent;
        quantified = asked;
        most_work = kMostWork;
        if (fillings.empty()) return;
        known.bounds.insert(known.bounds.end(), lengths.begin(), lengths.end());
        known.fillings = fillings;
        if (!known.overflow) known.overflow = overflow ? overflow : overflow_before;
    }

    // Replaces the loop variables that can only have one value, so that a
    // counterexample after the loop is known to be possible.
    bool settle(State &s) const {
        while (true) {
            Lin found;
            for (auto &l : equalities(s.le)) {
                bool useful = false, old = false;
                for (auto &term : l.terms) {
                    useful = useful || (roles[term.first].loop && std::abs(term.second) == 1);
                    old = old || s.replaced_.count(term.first) || is_product(term.first);
                }
                if (useful && !old) { found = l; break; }
            }
            if (found.is_constant()) return true;
            if (!assume_eq(s, found)) return false;
        }
    }
    // Reports a loop that certainly never ends: its condition can be true where
    // it starts, and is always true again after an iteration. Numbers that may
    // wrap around are not known here, as that could end it.
    void find_endless(const Loop &l, const State &start, const Invariants &known) {
        if (known.overflow || start.overflow || !start.vague.empty() || !start.doubt.empty()) return;
        // `while (1 == 1)` is written on purpose, unless there is something to do afterwards.
        auto contract = in.contracts.find(unit);
        if (is_constant(l.cond) && (contract == in.contracts.end() || contract->second.ensures.empty())) return;
        const auto saved_weak = weak;
        const size_t spent = work;
        const bool saved_strict = strict;
        bool endless = true;
        States begin, unused;
        quiet++;
        strict = true;
        try {
            if (l.cond) branch(l.cond, start, begin, unused); else begin.push_back(start);
            State s = start;
            s.overflow = 0; s.uncertain = false;
            States yes, no;
            if (some_iteration(l, s, known)) { if (l.cond) branch(l.cond, s, yes, no); else yes.push_back(s); }
            for (auto &end : exec(l.body, yes)) {
                endless = endless && !end.returned;
                if (!endless) break;
                for (auto &r : eval(l.step, end)) {
                    States again, over;
                    if (l.cond) branch(l.cond, r.first, again, over);
                    endless = endless && over.empty();
                }
            }
        } catch (const TooComplex &) { endless = false; }
        quiet--;
        strict = saved_strict;
        weak = saved_weak;
        work = spent;
        if (!endless) return;
        for (auto &s : begin) {
            if (!happens(s)) continue;
            vector<pair<string, Value>> values;
            if (l.cond) show(s, values, l.cond);
            return never(s, l.location, values, "the loop in " + label_of(unit) + " never ends", "");
        }
    }
    // The first iterations of a loop. Later ones, and what follows them, are left out.
    States follow_exactly(const Loop &l, States states) {
        States out;
        for (int round = 0; !states.empty() && round <= kExactRounds; ++round) {
            States begin, next;
            for (auto &s : states) if (l.cond) branch(l.cond, s, begin, out); else begin.push_back(s);
            if (round < kExactRounds)
                for (auto &end : exec(l.body, begin)) {
                    if (end.returned) { out.push_back(end); continue; }
                    for (auto &r : eval(l.step, end)) next.push_back(r.first);
                }
            states = next;
            limit(out.size() + states.size());
        }
        return out;
    }
    // One iteration stands for all of them.
    States loop(Loop l, const States &states) {
        if (exact) return follow_exactly(l, states);
        approximated++;
        assigned(l.cond, l.names); assigned(l.step, l.names); assigned(l.body, l.names);
        loops = true;
        auto &everywhere = mentioned(unit);
        States out;
        Differences differences;
        if (!quiet) {
            compared(l.cond, differences);
            compared(l.body, differences);
            if (differences.size() > 12) differences.resize(12);
        }
        for (auto s : states) {
            l.numbers.clear();
            for (auto &name : l.names) {
                auto it = s.vars.find(name);
                if (it != s.vars.end() && !is_reference(it->second.base) && !no_integer(it->second) &&
                    it->second.base != VarType::STRUCT && !everywhere.count("&" + name))
                    l.numbers.push_back(name);
            }
            const size_t variables = l.numbers.size(), paths = out.size();
            add_lengths(l, s);
            auto known = loop_invariants(l, s);
            const State before = s;
            bool left = false;
            s.uncertain = thorough;
            if (s.doubt.empty()) s.doubt = l.text() + " may end before that";
            if (!s.overflow) s.overflow = known.overflow;
            if (!some_iteration(l, s, known)) continue;
            States yes, no;
            if (l.cond) branch(l.cond, s, yes, no); else yes.push_back(s);
            vector<Step> rounds;
            for (auto &begin : yes) {
                auto measures = measured(begin, differences);
                for (auto &end : exec(l.body, {begin})) {
                    if (end.returned) { out.push_back(end); left = true; continue; }
                    for (auto &r : eval(l.step, end))
                        if (!quiet) rounds.push_back(step("", "", r.first, measures, measured(r.first, differences)));
                }
                limit(out.size() + rounds.size());
            }
            if (!quiet) {
                const bool ends = must_end(rounds);
                ending.loops.insert({l.location, true}).first->second &= ends;
                if (!ends) find_endless(l, before, known);
            }
            for (auto &end : no) {
                if (thorough) {
                    end.uncertain = before.uncertain || left || no.size() > 1; // it may have ended in another way before
                    if (!end.uncertain) end.doubt = before.doubt;
                    if (!end.uncertain && !settle(end)) continue;
                }
                out.push_back(end);
            }
            for (size_t i = variables; i < l.numbers.size(); ++i)
                for (size_t j = paths; j < out.size(); ++j) out[j].vars.change().erase(l.numbers[i]);
        }
        return out;
    }

    // ----- Recursive functions -----
    //
    // Only tried where something is not proved without it, see use_definitions().
    // A function in `defined` always ends and only calculates with integers, so
    // its result is a mathematical function of its arguments. UNFOLDING replaces
    // calls by the code of the function, a few times. INDUCTION proves a fact
    // about the result of a call for all arguments.

    // Whether the code does nothing but calculate with integers. Adds the
    // functions that it calls to `calls`.
    static bool is_integer(VarType t) { return t == VarType::CHAR || t == VarType::INT || t == VarType::LONG; }
    bool calculates(const Expression *e, const std::set<string> &names, std::set<string> &calls) const {
        if (dynamic_cast<const IntExp *>(e)) return true;
        if (auto x = dynamic_cast<const Variable *>(e)) return names.count(x->getVarName()) > 0;
        vector<Expression *> parts;
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) {
            if (!bodies.count(x->getId())) return false;
            calls.insert(x->getId());
            parts = x->getArgs();
        } else if (auto x = dynamic_cast<const Assign *>(e)) {
            if (!dynamic_cast<const Variable *>(x->getLeftSide())) return false;
            parts = {x->getLeftSide(), x->getExpr()};
        } else if (dynamic_cast<const AddExp *>(e) || dynamic_cast<const SubExp *>(e) || dynamic_cast<const MulExp *>(e) ||
                   dynamic_cast<const DivExp *>(e) || dynamic_cast<const ModExp *>(e) || dynamic_cast<const LogicalExp *>(e) ||
                   dynamic_cast<const EQExp *>(e) || dynamic_cast<const NEExp *>(e) || dynamic_cast<const LTExp *>(e) ||
                   dynamic_cast<const LEExp *>(e) || dynamic_cast<const GTExp *>(e) || dynamic_cast<const GEExp *>(e)) {
            parts = e->children();
        } else {
            return false;
        }
        for (auto part : parts) if (part && !calculates(part, names, calls)) return false;
        return true;
    }
    bool calculates(const Statement *s, std::set<string> &names, std::set<string> &calls) const {
        if (!s || dynamic_cast<const ContractBlock *>(s)) return true;
        if (auto x = dynamic_cast<const Block *>(s)) {
            for (auto child : x->getStatements()) if (!calculates(child, names, calls)) return false;
            return true;
        }
        if (auto x = dynamic_cast<const DeclVarSt *>(s)) {
            auto d = x->getDecl();
            if (dynamic_cast<const DeclArrayVar *>(d)) return false;
            auto initialized = dynamic_cast<const InitializedDeclVar *>(d);
            if (!is_integer(d->getType()) && !(initialized && d->getType() == VarType::INFERRED)) return false;
            if (initialized && !calculates(initialized->getInit(), names, calls)) return false;
            names.insert(d->getId());
            return true;
        }
        if (auto x = dynamic_cast<const IfSt *>(s))
            return calculates(x->getCond(), names, calls) && calculates(x->getTrueSt(), names, calls) && calculates(x->getFalseSt(), names, calls);
        if (auto x = dynamic_cast<const ReturnSt *>(s)) return x->getExpr() && calculates(x->getExpr(), names, calls);
        if (auto x = dynamic_cast<const ExpressionSt *>(s)) return calculates(x->getExpr(), names, calls);
        if (auto x = dynamic_cast<const CallFuncSt *>(s)) {
            if (!bodies.count(x->getId())) return false;
            calls.insert(x->getId());
            for (auto arg : x->getArgs()) if (!calculates(arg, names, calls)) return false;
            return true;
        }
        return false;
    }
    bool calculates(const string &name, std::set<string> &calls) const {
        auto f = functions.find(name);
        if (f == functions.end() || !bodies.count(name) || !is_integer(f->second->getRetType())) return false;
        std::set<string> names;
        for (auto p : bodies.at(name).second) {
            if (!is_integer(p->getType())) return false;
            names.insert(p->getId());
        }
        return calculates(bodies.at(name).first, names, calls);
    }
    // The units that the contract of a unit calls.
    const std::set<string> &called_by_contract(const string &name) {
        auto known = contract_calls.find(name);
        if (known != contract_calls.end()) return known->second;
        auto &out = contract_calls[name];
        auto contract = in.contracts.find(name);
        if (contract == in.contracts.end()) return out;
        auto &c = contract->second;
        for (auto clauses : {&c.requires_, &c.ensures, &c.entry, &c.exit}) {
            auto more = called_by(*clauses);
            out.insert(more.begin(), more.end());
        }
        auto more = called_by(c.olds);
        out.insert(more.begin(), more.end());
        return out;
    }
    // All units that code or contracts get to from `start`, which is only in it
    // if they get back there.
    std::set<string> reachable(const std::set<string> &start) {
        std::set<string> seen = start;
        vector<string> pending(start.begin(), start.end());
        while (!pending.empty()) {
            const string name = pending.back();
            pending.pop_back();
            for (const std::set<string> *more : {(const std::set<string> *)&callees[name], &called_by_contract(name)})
                for (auto &next : *more) if (seen.insert(next).second) pending.push_back(next);
        }
        return seen;
    }
    const std::set<string> &behind(const string &name) {
        auto known = reached.find(name);
        return known != reached.end() ? known->second : reached[name] = reachable({name});
    }
    // Whether a recursive function belongs in `defined`.
    bool has_definition(const string &name) {
        std::set<string> code{name};
        vector<string> pending{name};
        while (!pending.empty()) {
            std::set<string> calls;
            if (!calculates(pending.back(), calls)) return false;
            pending.pop_back();
            for (auto &next : calls) if (code.insert(next).second) pending.push_back(next);
        }
        // What is known about a result must not depend on what is to be proved with it.
        for (auto &other : reachable({name})) if (reachable(called_by_contract(other)).count(other)) return false;
        // All of them have to end, without the assumption that no integer wraps around.
        map<int, vector<Step>> steps;
        for (auto &other : code) {
            auto group = groups.find(other);
            if (group == groups.end()) {
                if (in.contracts.count(other) || concerned(other)) follow_unit(other, "", false);
                continue;
            }
            if (!follow_unit(other, "", false)) return false;
            auto &calls = steps[group->second];
            calls.insert(calls.end(), ending.calls.begin(), ending.calls.end());
        }
        for (auto &group : steps) if (!must_end(group.second)) return false;
        if (!found.kept.empty()) unsure.insert(name);
        return true;
    }
    // Finds the functions in `defined` that the unit has to do with. Returns
    // whether there are any.
    bool finds_definitions(const string &name) {
        bool any = false;
        std::set<string> calls;
        for (auto &group : groups) any = any || calculates(group.first, calls);
        if (!any) return false; // as in most programs
        any = false;
        auto start = callees[name];
        start.insert(name);
        for (auto &other : reachable(start)) {
            if (!groups.count(other) || other.find('.') != string::npos) continue;
            if (considered.insert(other).second) {
                // Nothing that is found on the way matters.
                const Kept<Outcome> outcome(found, Outcome());
                const Kept<Ending> end(ending, Ending());
                const Kept<std::set<string>> invariants(weak, weak);
                const Kept<vector<Site>> calculations(sites, sites);
                const Kept<int> reliance(relied, 0);
                const Kept<bool> wraps(strict, true), uncertain(doubted, false), help(helped, false), looping(loops, false);
                if (has_definition(other)) defined.insert(other);
            }
            any = any || defined.count(other);
        }
        return any;
    }

    static bool all_constant(const vector<Value> &args) {
        for (auto &a : args) if (!a.e.is_constant()) return false;
        return true;
    }
    Results apply_all(const States &states, const string &name, const vector<Value> &args) {
        Results out;
        for (auto &s : states) {
            auto more = apply(s, name, args);
            out.insert(out.end(), more.begin(), more.end());
        }
        limit(out.size());
        return out;
    }
    // Calls a function in `defined`, whose `requires` hold.
    Results apply(State s, const string &name, const vector<Value> &args) {
        for (auto &a : args) rely(s, a);
        vector<string> names;
        Results ends;
        size_t questions = kMostCompared;
        for (auto &known : s.applied) {
            if (known.name != name || known.args.size() != args.size()) continue;
            bool same = true;
            for (size_t i = 0; i < args.size() && same; ++i) {
                const Lin d = combine(args[i].e, known.args[i], -1);
                if (d.is_constant()) { same = d.constant == 0; continue; }
                same = questions > 0 && always_zero(s, d);
                if (questions) questions--;
            }
            if (!same) continue;
            for (auto &a : args) names.push_back(pin(s, a));
            ends.push_back({s, known.result});
            return supposed(ends, name, names);
        }
        for (auto &a : args) names.push_back(pin(s, a));
        const bool constant = all_constant(args);
        // What is proved about a function holds for its own recursive calls. That
        // would be lost if they were replaced.
        const bool own = checking == CODE && (supposing ? hypothesis && hypothesis->name == name && !constant : name == root);
        const int most = supposing ? 1 : way == UNFOLDING ? kMostLevels : 0;
        bool done = false;
        if (!own && unfolded < kMostUnfolded && (constant ? nested < kMostNested : level < most)) {
            unfolded++;
            map<string, Value> locals;
            auto &params = bodies.at(name).second;
            for (size_t i = 0; i < params.size() && i < args.size(); ++i) locals[params[i]->getId()] = args[i];
            const Kept<int> outside(depth, 0), deeper(nested, nested + 1), further(level, level + !constant);
            try {
                ends = inlined(s, name, locals);
                done = ends.size() <= 16;
            } catch (const TooComplex &) { if (work > most_work) throw; }
        }
        if (!done) ends = described(s, name, args);
        for (auto &end : ends) {
            Application call{name, {}, end.second};
            for (auto &pinned : names) call.args.push_back(end.first.vars.at(pinned).e);
            end.first.applied.push_back(call);
        }
        return supposed(ends, name, names);
    }
    // The result as the contract describes it, as in invoke().
    Results described(const State &start, const string &name, const vector<Value> &args) {
        static const ContractInfo none;
        auto contract = in.contracts.find(name);
        const ContractInfo &info = contract == in.contracts.end() ? none : contract->second;
        approximated++;
        // Only calls that really happen are checked when the program runs.
        const bool checked = checking == CODE && !supposing;
        string open_end;
        if (!checked && !info.ensures.empty()) {
            if (checking != CODE) open_end = relies_on(name, {name});
            else if (unsure.count(name)) open_end = "the contract of '" + name + "' does not say enough about its result";
        }
        Evaluating clause_mode(checking, OTHER_CLAUSE);
        State s = start;
        enter(s, scope_for(info, args, nullptr));
        States states = exec_olds(info.olds, s);
        for (auto &state : states) state.vars.change()["result$"] = unknown(returned_by(name), open_end.empty() ? "the contract of '" + name + "' does not say enough about its result" : open_end);
        for (auto clause : info.ensures) {
            if (!open_end.empty()) break;
            States next;
            for (auto &state : states) {
                States yes, no;
                branch(clause->getCond(), state, yes, no);
                yes = assumed(state, yes);
                next.insert(next.end(), yes.begin(), yes.end());
            }
            states = next;
            limit(states.size());
        }
        Results out;
        for (auto &state : states) {
            const Value v = state.vars.at("result$");
            leave(state);
            out.push_back({state, v});
        }
        return out;
    }
    TypeInfo returned_by(const string &name) const {
        TypeInfo t;
        t.base_type = functions.at(name)->getRetType();
        return t;
    }

    // ----- Induction -----
    //
    // Something is proved if certain facts cannot hold together. If they are about
    // y = f(x), suppose that they do, and that f needs as few recursive calls for
    // x as possible. So they do not hold for the recursive calls of f(x). Follow
    // the code of f for x. If its result is never y, there is no such x. This is
    // right because f always ends. Nothing has to be known about f but its code.

    // The same expression about other numbers. Returns false if that is too complex.
    bool instance(const Lin &l, const map<int, Lin> &of, Lin &out) const {
        out = number(l.constant);
        for (auto &term : l.terms) {
            auto factors = atoms[term.first].factors;
            if (factors.empty()) factors = {term.first};
            bool changes = false;
            for (int id : factors) changes = changes || of.count(id);
            if (!changes) { out = combine(out, atom(term.first), term.second); continue; }
            Lin product = number(1), next;
            for (int id : factors) {
                auto it = of.find(id);
                if (!multiply(product, it == of.end() ? atom(id) : it->second, next)) return false;
                product = next;
            }
            out = combine(out, product, term.second);
        }
        return true;
    }
    bool has_any(const Lin &l, const std::set<int> &ids) const {
        for (auto &term : l.terms) {
            if (ids.count(term.first)) return true;
            for (int factor : atoms[term.first].factors) if (ids.count(factor)) return true;
        }
        return false;
    }
    typedef map<int, string> Names; // variables that are pinned, by atom
    static map<int, Lin> values_of(const State &s, const Names &names) {
        map<int, Lin> out;
        for (auto &name : names) out[name.first] = s.vars.at(name.second).e;
        return out;
    }
    // After a call, whose arguments are pinned: adds what is supposed about it if
    // it is one of the recursive calls. Unpins the arguments.
    Results supposed(const Results &calls, const string &name, const vector<string> &pinned) {
        Results out;
        const bool inner = hypothesis && hypothesis->name == name && checking == CODE;
        for (auto &call : calls) {
            States states{call.first};
            string result;
            if (inner) {
                result = pin(states[0], call.second);
                Names names{{hypothesis->result, result}};
                for (size_t i = 0; i < pinned.size(); ++i) names[hypothesis->params[i]] = pinned[i];
                for (auto &claim : hypothesis->claims) {
                    States next;
                    for (auto &s : states) none_such(s, claim, names, next);
                    states = next;
                    limit(states.size());
                }
            }
            for (auto &s : states) {
                const Value v = inner ? unpin(s, result) : call.second;
                for (auto &arg : pinned) s.vars.change().erase(arg);
                out.push_back({s, v});
            }
        }
        limit(out.size());
        return out;
    }
    // The cases where the facts of the claim do not all hold for other numbers.
    // Where it is not known that the numbers are possible, nothing is assumed.
    void none_such(const State &start, const Claim &claim, const Names &given, States &out) {
        const Kept<const Hypothesis *> nothing(hypothesis, nullptr); // other calls may need more steps
        const size_t first = out.size();
        vector<pair<State, Names>> now{{start, given}};
        std::set<string> own; // pinned here
        for (auto &other : claim.others) {
            vector<pair<State, Names>> next;
            for (auto &one : now) {
                vector<Lin> args;
                const auto values = values_of(one.first, one.second);
                bool possible = true;
                for (auto &arg : other.args) {
                    args.push_back({});
                    possible = possible && instance(arg, values, args.back());
                }
                Results results;
                if (!possible || !other_call(one.first, other.name, args, results, out)) { out.push_back(one.first); continue; }
                for (auto &r : results) {
                    Names names = one.second;
                    own.insert(names[other.result.e.terms.begin()->first] = pin(r.first, r.second));
                    next.push_back({r.first, names});
                }
            }
            now = next;
            limit(now.size() + out.size());
        }
        for (auto &one : now) differ(one.first, claim, one.second, out);
        for (size_t i = first; i < out.size(); ++i) for (auto &name : own) out[i].vars.change().erase(name);
    }
    // The states where one of the facts is wrong, without doing so twice.
    void differ(State s, const Claim &claim, const Names &names, States &out) {
        std::set<int> changed;
        for (auto &name : names) changed.insert(name.first);
        const auto values = values_of(s, names);
        for (auto list : {&claim.le, &claim.ne})
            for (auto &l : *list) {
                if (!has_any(l, changed)) continue;
                Lin now;
                if (!instance(l, values, now)) { out.push_back(s); return; }
                State wrong = s;
                const bool equal = list == &claim.ne;
                if (equal ? assume_eq(wrong, now) : assume_le(wrong, combine(number(1), now, -1))) out.push_back(wrong);
                if (!(equal ? assume_ne(s, now) : assume_le(s, now))) return;
            }
    }
    // Another function with the given arguments. `undefined` gets the states where
    // it cannot be called. Returns false if that is not known.
    bool other_call(const State &s, const string &name, const vector<Lin> &args, Results &out, States &undefined) {
        vector<Value> values;
        for (auto &arg : args) values.push_back(integer(arg));
        if (name == "/") {
            static const DivExp division(nullptr, nullptr);
            for (auto &known : s.applied)
                if (known.name == name && known.args == args) { out.push_back({s, known.result}); return true; }
            operate(&division, s, values[0], values[1], out);
            return true;
        }
        auto &params = bodies.at(name).second;
        for (size_t i = 0; i < values.size(); ++i) {
            values[i].base = params[i]->getType();
            if (ask(fits(s, values[i].e, values[i].base)).kind != Verdict::PROVED) return false;
        }
        States states{s};
        auto contract = in.contracts.find(name);
        if (contract != in.contracts.end()) {
            Evaluating clause_mode(checking, OTHER_CLAUSE);
            for (auto clause : contract->second.requires_) {
                States yes, no;
                for (auto &state : states) {
                    enter(state, scope_for(contract->second, values, nullptr));
                    branch(clause->getCond(), state, yes, no);
                }
                for (auto list : {&yes, &no}) for (auto &state : *list) leave(state);
                undefined.insert(undefined.end(), no.begin(), no.end());
                states = yes;
            }
        }
        out = apply_all(states, name, values);
        return true;
    }

    // Instead of `y = n` claims `y <= n` (side 1) or `y >= n` (side -1), as `y != 0`
    // says too little about the recursive calls. Returns false if there is no such fact.
    static bool one_sided(Claim &claim, int result, int side) {
        bool any = false;
        const std::set<Lin> all(claim.le.begin(), claim.le.end());
        vector<Lin> le;
        for (auto &l : claim.le) {
            auto term = l.terms.find(result);
            const bool pair = term != l.terms.end() && all.count(scaled(l, -1));
            any = any || pair;
            if (!pair || (term->second > 0) == (side > 0)) le.push_back(l);
        }
        claim.le = le;
        return any;
    }
    // Makes a claim of all integer facts of a state, and of those in `against`,
    // for any arguments and any result of the call at the index `at`. A fact
    // that is left out only makes the claim harder to prove.
    bool claim_of(const State &s, const Facts &against, size_t at, const Hypothesis &all, int side, Claim &out) {
        for (auto facts : {(const Facts *)&s, &against}) {
            for (auto &l : facts->le) if (!has_any(l, s.replaced_)) out.le.push_back(l);
            for (auto &l : facts->ne) if (!has_any(l, s.replaced_)) out.ne.push_back(l);
        }
        auto calls = s.applied;
        vector<pair<Lin, int>> numbers; // what becomes which atom
        for (size_t i = 0; i < all.params.size(); ++i) numbers.push_back({calls[at].args[i], all.params[i]});
        numbers.push_back({calls[at].result.e, all.result});
        std::set<int> changing(all.params.begin(), all.params.end());
        changing.insert(all.result);
        auto equal = [&](const Lin &a, const Lin &b) { for (int sign : {1, -1}) out.le.push_back(scaled(combine(a, b, -1), sign)); };
        for (size_t i = 0; i < numbers.size(); ++i) {
            const Lin value = numbers[i].first, name = atom(numbers[i].second);
            std::set<int> inside;
            for (auto &term : value.terms) inside.insert(atoms[term.first].factors.begin(), atoms[term.first].factors.end());
            int chosen = -1;
            for (auto &term : value.terms)
                if (chosen < 0 && std::abs(term.second) == 1 && !is_product(term.first) && !changing.count(term.first) && !inside.count(term.first)) chosen = term.first;
            if (chosen < 0) { equal(name, value); continue; }
            const long long sign = value.terms.at(chosen);
            Lin rest = value;
            rest.terms.erase(chosen);
            const Lin is = scaled(combine(name, rest, -1), sign);
            auto change = [&](Lin &l) { l = rewritten(l, chosen, is); };
            for (auto &l : out.le) change(l);
            for (auto &l : out.ne) change(l);
            for (auto &call : calls) { for (auto &arg : call.args) change(arg); change(call.result.e); }
            for (auto &n : numbers) change(n.first);
            const Atom &before = atoms[chosen], &now = atoms[numbers[i].second];
            const bool plain = is == name;
            if (before.low > kNoLow && !(plain && now.low >= before.low)) out.le.push_back(combine(number(before.low), is, -1));
            if (before.high < kNoHigh && !(plain && now.high <= before.high)) out.le.push_back(combine(is, number(before.high), -1));
        }
        std::set<int> used;
        for (auto list : {&out.le, &out.ne}) for (auto &l : *list) for (auto &term : l.terms) {
            used.insert(term.first);
            used.insert(atoms[term.first].factors.begin(), atoms[term.first].factors.end());
        }
        std::set<int> results;
        for (size_t i = 0; i < calls.size(); ++i) {
            auto &call = calls[i];
            if (i == at || (call.name != "/" && !defined.count(call.name))) continue;
            bool changes = false;
            for (auto &arg : call.args) changes = changes || has_any(arg, changing);
            const auto &e = call.result.e;
            int id = e.terms.size() == 1 ? e.terms.begin()->first : -1;
            if (id < 0 || !(e == atom(id)) || is_product(id) || changing.count(id) || results.count(id)) {
                if (!changes || e.is_constant()) continue;
                id = new_atom("", kNoLow, kNoHigh);
                equal(atom(id), e);
                used.insert(id);
            }
            if (!used.count(id)) continue;
            results.insert(id);
            Application other{call.name, call.args, integer(atom(id))};
            (changes ? out.others : out.fixed).push_back(other);
            if (changes) changing.insert(id);
        }
        if (side && !one_sided(out, all.result, side)) return false;
        size_t facts = 0;
        for (auto list : {&out.le, &out.ne}) for (auto &l : *list) facts += has_any(l, changing);
        return facts <= 16 && out.others.size() <= 4;
    }
    // Follows the function for arguments for which the facts of the claim hold.
    // Returns whether that is impossible.
    bool impossible(const Hypothesis &all, const Claim &claim) {
        auto &params = bodies.at(all.name).second;
        State s;
        s.le = claim.le; s.ne = claim.ne;
        s.applied = claim.fixed;
        for (auto &other : claim.others) if (other.name == "/") s.applied.push_back(other);
        const size_t mine = s.applied.size();
        vector<Value> args;
        map<string, Value> locals;
        Application call{all.name, {}, integer(atom(all.result))};
        for (size_t i = 0; i < params.size(); ++i) {
            Value v = integer(atom(all.params[i]));
            v.base = params[i]->getType();
            call.args.push_back(v.e);
            args.push_back(v);
            locals[params[i]->getId()] = v;
        }
        call.result.base = functions.at(all.name)->getRetType();
        s.applied.push_back(call);
        if (no_path(s)) return true;
        States states{s};
        auto contract = in.contracts.find(all.name);
        if (contract != in.contracts.end()) states = assuming(states, contract->second.requires_, scope_for(contract->second, args, nullptr));
        for (auto &other : claim.others) {
            if (other.name == "/") continue;
            States next;
            for (auto &state : states) {
                Results results;
                States undefined; // not possible, as it was called
                vector<Lin> given;
                for (auto &arg : other.args) given.push_back(arg);
                if (!other_call(state, other.name, given, results, undefined)) { next.push_back(state); continue; }
                for (auto &r : results) {
                    rely(r.first, r.second);
                    if (assume_eq(r.first, combine(r.second.e, other.result.e, -1))) next.push_back(r.first);
                }
            }
            states = next;
            limit(states.size());
        }
        const Kept<const Hypothesis *> smaller(hypothesis, &all);
        for (auto &state : states)
            for (auto &end : inlined(state, all.name, locals)) {
                rely(end.first, end.second);
                if (!assume_eq(end.first, combine(end.second.e, end.first.applied[mine].result.e, -1))) continue;
                if (!no_path(end.first)) return false;
            }
        return true;
    }
    bool no_path(const State &s) const {
        auto c = condition(s);
        add_path(c, s);
        c.wants_example = false;
        count_question(c);
        return answer(unaided ? quick : prover, c, report_numbers).kind == Verdict::PROVED;
    }
    // Whether none of the states is possible, where the facts in `against` also
    // hold. Sets `relied` if that is only so as long as no integer wraps around.
    bool by_induction(const States &failing, const Facts &against) {
        if (quiet || supposing || failing.empty() || failing.size() > 4) return false;
        for (size_t at = 0; at < failing[0].applied.size(); ++at) {
            const string name = failing[0].applied[at].name;
            bool usable = defined.count(name) > 0;
            for (auto &s : failing) usable = usable && s.applied.size() > at && s.applied[at].name == name;
            if (!usable) continue;
            bool constant = true;
            for (auto &arg : failing[0].applied[at].args) constant = constant && arg.is_constant();
            if (constant) continue;
            for (int side : {0, 1, -1}) if (proved_for(failing, against, at, side)) return true;
        }
        return false;
    }
    bool proved_for(const States &failing, const Facts &against, size_t at, int side) {
        Hypothesis all;
        all.name = failing[0].applied[at].name;
        for (auto p : bodies.at(all.name).second) all.params.push_back(unknown(declared(p), "").e.terms.begin()->first);
        all.result = unknown(returned_by(all.name), "").e.terms.begin()->first;
        bool proved = true;
        int site = 0;
        {
            const Kept<size_t> own(work, 0), limited(most_work, kMostInductive);
            const Kept<int> silent(quiet, quiet + 1), reliance(relied, 0), wraps(wrapped_at, 0), outside(depth, 0);
            const Kept<Checking> code(checking, CODE);
            const Kept<bool> supposed(supposing, true);
            try {
                for (auto &s : failing) {
                    Claim claim;
                    proved = proved && claim_of(s, against, at, all, side, claim);
                    all.claims.push_back(claim);
                }
                if (!proved || ++inductions > kMostInductions) return false;
                for (auto &claim : all.claims) proved = proved && impossible(all, claim);
            } catch (const TooComplex &) { proved = false; }
            site = relied ? relied : wrapped_at;
        }
        if (proved && site && !strict && !relied) relied = site;
        return proved;
    }
    // The same for a clause that does not hold in these states.
    bool proved_by_induction(const States &no, const ContractSt *clause) {
        States open;
        for (auto &s : no) if (!no_path(s)) open.push_back(s);
        const int before = relied;
        relied = 0;
        const bool proved = by_induction(open, {});
        if (proved && relied) {
            keep(clause);
            found.assumed[clause].insert(relied);
        }
        if (before) relied = before;
        return proved;
    }

    // Follows the unit again if something is not proved and it has to do with
    // recursive functions. Removes what is proved in this way from the outcome.
    // Returns how the unit was followed.
    vector<Way> use_definitions(const string &name, const string &type, bool constructor, bool relations, Outcome &first) {
        vector<Way> ways;
        for (Way next : {UNFOLDING, INDUCTION}) {
            bool open = !first.warnings.empty();
            for (auto &d : first.risks) open = open || d.code == "array.unproved" || d.code == "division.unproved";
            if (!open || (next == UNFOLDING && !finds_definitions(name))) break;
            const Kept<std::set<string>> invariants(weak, weak);
            const Kept<Ending> end(ending, ending);
            const Kept<Way> now(way, next);
            const Kept<bool> thoroughly(thorough, relations);
            Outcome other;
            std::swap(other, found);
            const bool complete = follow_unit(name, type, constructor);
            std::swap(other, found);
            if (!complete) continue;
            ways.push_back(next);
            auto place = [](const Diagnostic &d) { return d.location + d.clause + d.target; };
            std::set<string> left; // not proved in this way either
            for (auto &d : other.warnings) left.insert(place(d));
            vector<Diagnostic> warnings;
            for (auto &d : first.warnings) {
                bool wrong = false;
                for (auto &error : other.errors)
                    if (place(error) == place(d)) { first.errors.push_back(error); wrong = true; break; }
                if (!wrong && left.count(place(d))) warnings.push_back(d);
            }
            first.warnings = warnings;
            vector<Diagnostic> risks;
            for (auto &d : first.risks) {
                const Diagnostic *same = nullptr;
                for (auto &risk : other.risks) if (place(risk) == place(d) && (!same || same->code == d.code)) same = &risk;
                if (d.code.find(".unproved") == string::npos) risks.push_back(d);
                else if (same) risks.push_back(same->code == d.code ? d : *same);
            }
            first.risks = risks;
            keep_common(first.kept, other.kept);
            keep_common(first.kept_requires, other.kept_requires);
            keep_common(first.kept_invariants, other.kept_invariants);
            for (auto &assumed : other.assumed) first.assumed[assumed.first].insert(assumed.second.begin(), assumed.second.end());
        }
        return ways;
    }

    // ----- Units -----

    // Returns false if it is too complex.
    bool follow_unit(const string &name, const string &type, bool constructor) {
        auto &body = bodies.at(name);
        unit = root = name; unit_type = type;
        ending = Ending();
        work = inference = filling = quantified = path_numbers = report_numbers = unfolded = inductions = 0;
        filled_in = false;
        location.clear();
        auto contract = in.contracts.find(name);
        static const ContractInfo none;
        const ContractInfo &info = contract == in.contracts.end() ? none : contract->second;
        bool complete = true;
        try {
            State s;
            if (!type.empty()) {
                bool is_struct = g_struct_defs.count(type) > 0;
                Value self;
                self.base = is_struct ? VarType::STRUCT : VarType::CLASS;
                self.type = type;
                self.e = constructor || is_struct ? number(objects++) : atom(new_atom("", 1, kNewObject - 1));
                if (constructor) clear_fields(s, self);
                s.vars.change()["this"] = s.entry.change()["this"] = self;
            }
            for (auto p : body.second) {
                Value v = rounded_unknown(unknown(declared(p), ""));
                s.vars.change()[p->getId()] = s.entry.change()[p->getId()] = v;
            }
            States states{s};
            if (!without_invariants()) states = assuming(states, info.entry, s.vars, OWN_CLAUSE);
            states = assuming(states, info.requires_, s.vars, OWN_CLAUSE);
            // The values for `old`, which the body cannot change.
            States ready;
            for (auto &state : states) {
                Evaluating clause_mode(checking, OWN_CLAUSE);
                for (auto &before : exec_olds(info.olds, state)) {
                    State begin = before;
                    for (auto &v : before.vars) begin.entry.change()[v.first] = v.second;
                    for (auto p : body.second) begin.vars.change()[p->getId()] = local(p->getId(), before.vars.at(p->getId()));
                    ready.push_back(begin);
                }
            }
            States ends;
            for (auto &begin : ready) {
                if (groups.count(name)) measures_at_entry = measured(begin, measures_of(name));
                auto more = exec(body.first, {begin});
                ends.insert(ends.end(), more.begin(), more.end());
                limit(ends.size());
            }
            for (auto &end : ends) {
                if (groups.count(name)) ending.paths.push_back(end.needs);
                map<string, Value> scope = end.entry;
                for (auto p : body.second) scope[p->getId() + "$in"] = end.entry.at(p->getId());
                scope["result$"] = end.returned ? end.result : integer(number(0));
                State last = end;
                last.returned = false;
                last.vars = scope;
                States finished{last};
                auto clauses = info.ensures;
                clauses.insert(clauses.end(), info.exit.begin(), info.exit.end());
                for (auto clause : clauses) {
                    States next;
                    for (auto &state : finished) {
                        auto more = demand({state}, clause, state.vars, "", OWN_CLAUSE);
                        next.insert(next.end(), more.begin(), more.end());
                    }
                    finished = next;
                }
            }
        } catch (const TooComplex &) {
            give_up(name, info);
            complete = false;
        }
        quiet = depth = 0;
        ending.complete = complete;
        return complete;
    }
    // While a clause is evaluated, nothing checks the contracts of the functions
    // that it calls, or that these call. So what such a contract says about the
    // result is only used if all of them are proved. Returns why not, or "".
    // What is proved with the help of a unit must not help to prove that unit.
    string relies_on(const string &name, const vector<string> &units) {
        for (auto &each : units) {
            if (!bodies.count(each)) return "nothing proves the contract of '" + name + "'";
            auto &all = behind(each);
            if (all.count(root)) return "the contract of '" + name + "' depends on '" + root + "' itself";
            for (auto &other : all)
                if (open.count(other))
                    return "the contract of '" + name + "' is not proved" + (other == each ? "" : " without that of '" + other + "'") +
                           ", and nothing checks it for a call in a contract";
        }
        return "";
    }
    // Checks a unit after all units that relies_on() asks for. That leaves no
    // choice: a unit that is being visited depends on the one that asks.
    void visit(const string &name) {
        if (!concerned(label_of(name)) || !visited.insert(name).second) return;
        for (auto &user : behind(name))
            for (auto &called : called_by_contract(user)) {
                auto &all = behind(called);
                if (!all.count(name)) for (auto &other : all) visit(other);
            }
        const size_t dot = name.find('.');
        check_unit(name, dot == string::npos ? "" : name.substr(0, dot), dot != string::npos && name.substr(dot + 1) == "constructor");
    }
    static string key(const Diagnostic &d) { return d.code + d.location + d.clause + d.target; }
    // Relations between loop variables take time, and are only true as long as
    // no integer wraps around. So they are left for when something is not
    // proved without them, and only used for that.
    // Without a contract, `only_risks` is set and the rest of the outcome is unused.
    void check_unit(const string &name, const string &type, bool constructor, bool only_risks = false) {
        Outcome all, first, second;
        std::swap(all, found);
        loops = false;
        relied = 0;
        doubted = false;
        bool complete = follow_unit(name, type, constructor);
        const bool followed = complete;
        endings[name] = ending;
        std::swap(first, found);
        bool relations = !(first.errors.empty() && first.warnings.empty());
        for (auto &d : first.risks) relations = relations || d.message.find(" loop") != string::npos; // in the reason
        if (complete && loops && relations) {
            const auto before = weak; // the first time was enough to tell
            thorough = true;
            complete = follow_unit(name, type, constructor);
            thorough = false;
            weak = before;
            std::swap(second, found);
            if (complete) {
                // It ends if either way of looking at it shows that.
                for (auto &l : ending.loops) {
                    auto before = endings[name].loops.find(l.first);
                    l.second = l.second || before == endings[name].loops.end() || before->second;
                }
                for (auto &d : endings[name].never) {
                    bool again = false;
                    for (auto &other : ending.never) again = again || key(other) == key(d);
                    if (!again) ending.never.push_back(d);
                }
                endings[name] = ending;
                std::set<string> open;
                for (auto list : {&first.errors, &first.warnings}) for (auto &d : *list) open.insert(d.location + d.clause + d.target);
                for (auto list : {&second.errors, &second.warnings})
                    list->erase(std::remove_if(list->begin(), list->end(), [&](const Diagnostic &d) {
                        return !open.count(d.location + d.clause + d.target);
                    }), list->end());
                std::set<string> risky;
                for (auto &d : first.risks) risky.insert(d.location + d.clause);
                first.risks.clear();
                for (auto &d : second.risks) if (risky.count(d.location + d.clause)) first.risks.push_back(d);
                first.errors = second.errors;
                first.warnings = second.warnings;
                keep_common(first.kept, second.kept);
                keep_common(first.kept_requires, second.kept_requires);
                keep_common(first.kept_invariants, second.kept_invariants);
                for (auto &assumed : second.assumed) first.assumed[assumed.first].insert(assumed.second.begin(), assumed.second.end());
            }
        }
        const bool related = loops && relations;
        const auto ways = complete ? use_definitions(name, type, constructor, related, first) : vector<Way>();
        if (!only_risks && doubted) confirm(name, type, constructor, first);
        if (!only_risks && relied) without_assuming(name, type, constructor, related, first, ways);
        found = all;
        add_risks(name, first.risks, followed);
        if (only_risks) return;
        if (!first.kept.empty()) open.insert(name);
        for (auto &assumed : first.assumed)
            for (int site : assumed.second) {
                auto &clauses = found.overflows[site];
                if (std::find(clauses.begin(), clauses.end(), assumed.first) == clauses.end()) clauses.push_back(assumed.first);
            }
        for (auto &d : first.errors) if (found.reported.insert(key(d)).second) found.errors.push_back(d);
        for (auto &d : first.warnings) if (found.reported.insert(key(d)).second) found.warnings.push_back(d);
        found.kept.insert(first.kept.begin(), first.kept.end());
        found.kept_requires.insert(first.kept_requires.begin(), first.kept_requires.end());
        found.kept_invariants.insert(first.kept_invariants.begin(), first.kept_invariants.end());
    }
    // A clause may not hold on a path that the program may never take, such as
    // after a loop that always returns, or only if an invariant does not hold.
    // Follows the unit again, where the invariants hold, but only for a few
    // iterations of each loop. What is found in this way is certain, even if
    // the unit is too complex to be followed to its end.
    void confirm(const string &name, const string &type, bool constructor, Outcome &first) {
        const auto before = weak;
        const int site = relied;
        found = Outcome();
        exact = true;
        follow_unit(name, type, constructor);
        exact = false;
        weak = before;
        relied = site;
        for (auto &d : found.errors) {
            auto same = std::remove_if(first.warnings.begin(), first.warnings.end(), [&](const Diagnostic &open) {
                return open.location == d.location && open.clause == d.clause && open.target == d.target;
            });
            if (same == first.warnings.end()) continue;
            first.warnings.erase(same, first.warnings.end());
            first.errors.push_back(d);
        }
        if (!weak.count(name)) return;
        for (auto &d : found.risks)
            for (auto &open : first.risks)
                if (d.code.find(".unproved") == string::npos && open.location == d.location && open.clause == d.clause) open = d;
    }
    // Integers were treated as if they had no limit. Follows the unit again,
    // where the result of a calculation that may wrap around is not known, and
    // keeps every clause that is not proved in this way. It may not even have been
    // checked before, as a path can be impossible for numbers without a limit.
    void without_assuming(const string &name, const string &type, bool constructor, bool relations, Outcome &first, const vector<Way> &ways) {
        const auto before = weak;
        const int site = relied;
        found = Outcome();
        strict = true;
        thorough = relations;
        helped = false;
        bool complete = follow_unit(name, type, constructor);
        if (!complete && helped) { // what it proved may have made this too complex
            found = Outcome();
            weak = before;
            unaided = true;
            complete = follow_unit(name, type, constructor);
            unaided = false;
        }
        for (Way next : complete ? ways : vector<Way>()) { // a clause is proved if one of them shows that
            Outcome all;
            std::swap(all, found);
            weak = before;
            const Kept<Way> now(way, next);
            if (follow_unit(name, type, constructor)) {
                keep_common(all.kept, found.kept);
                keep_common(all.kept_requires, found.kept_requires);
                keep_common(all.kept_invariants, found.kept_invariants);
            }
            std::swap(all, found);
        }
        strict = thorough = false;
        weak = before;
        if (!complete) { // all clauses are kept
            first.kept.insert(found.kept.begin(), found.kept.end());
            first.kept_requires.insert(found.kept_requires.begin(), found.kept_requires.end());
            first.kept_invariants.insert(found.kept_invariants.begin(), found.kept_invariants.end());
            if (first.assumed.empty() && first.warnings.empty()) first.warnings = found.warnings;
            return;
        }
        std::set<const ContractSt *> reported; // those that are not proved for numbers without a limit either
        for (auto clause : first.kept)
            for (auto list : {&first.errors, &first.warnings})
                for (auto &d : *list)
                    if ((d.clause == clause->clause && d.target == clause->target) || d.clause.empty()) reported.insert(clause);
        first.assumed.clear();
        first.kept = reported;
        first.kept_requires = found.kept_requires;
        first.kept_invariants = found.kept_invariants;
        first.kept.insert(found.kept.begin(), found.kept.end());
        for (auto clause : reported) {
            if (clause->getKind() == ContractSt::REQUIRES) first.kept_requires.insert(clause->location);
            if (clause->getKind() == ContractSt::INVARIANT) first.kept_invariants.insert(type_of(clause));
        }
        for (auto clause : found.kept) {
            if (reported.count(clause)) continue;
            first.assumed[clause] = found.assumed[clause];
            if (first.assumed[clause].empty()) first.assumed[clause] = {site};
        }
    }
    void report_overflows() {
        for (auto &overflow : found.overflows) {
            auto &site = sites[overflow.first - 1];
            auto &clauses = overflow.second;
            Diagnostic d = diagnostic(site.origin);
            d.code = site.certain ? "overflow.range" : "overflow.unproved";
            if (d.location.empty()) d.location = clauses[0]->location;
            d.message = (d.clause.empty() ? "a number" : "'" + d.clause + "'") + " in " + d.target + (site.certain ? " does not fit in " : " may not fit in ") + site.type;
            string example;
            for (auto &v : site.values) example += (example.empty() ? "" : ", ") + v.first + " = " + v.second;
            if (site.certain) { d.values = site.values; if (!example.empty()) d.message += " when " + example; }
            else if (!site.reason.empty()) d.message += ", because " + site.reason;
            vector<const ContractSt *> checked, unchecked;
            for (auto clause : clauses) {
                const int at = in_code.count({overflow.first, clause}) || in_contracts.count({overflow.first, clause}) ? overflow.first : 0;
                (in_contracts.count({at, clause}) && !in_code.count({at, clause}) ? unchecked : checked).push_back(clause);
                d.related.push_back(clause->location);
            }
            auto listed = [](const vector<const ContractSt *> &some) {
                string text;
                for (size_t i = 0; i < some.size() && i < 2; ++i) text += (i ? " and '" : "'") + some[i]->clause + "' of " + some[i]->target;
                return text + (some.size() > 2 ? " and " + to_string(some.size() - 2) + " more" : "");
            };
            if (!checked.empty()) d.message += ", so " + listed(checked) + " will be checked when the program runs";
            if (!unchecked.empty())
                d.message += (checked.empty() ? ", so " : ", and ") + listed(unchecked) + " may not hold for a call in a contract, which is not checked when the program runs";
            found.risks.push_back(d);
        }
    }
    string place_of(const string &name) const {
        for (auto &function : functions) if (source_name(function.first) == name) return function.second->location;
        size_t dot = name.find('.');
        string type = name.substr(0, dot);
        auto methods = dot == string::npos ? nullptr : methods_of(type);
        if (methods) for (auto &method : *methods)
            if (source_name(method.first) == name.substr(dot + 1) && !method.second->location.empty()) return method.second->location;
        if (g_class_defs.count(type)) return g_class_defs.at(type).location;
        return g_struct_defs.count(type) ? g_struct_defs.at(type).location : "";
    }
    void add_risks(const string &name, const vector<Diagnostic> &risks, bool complete) {
        std::set<string> wrong; // there is no doubt about these
        for (auto &d : risks) if (d.code.find(".unproved") == string::npos) wrong.insert(d.location + d.clause);
        for (auto &d : risks)
            if ((d.code.find(".unproved") == string::npos || !wrong.count(d.location + d.clause)) && found.reported.insert(key(d)).second)
                found.risks.push_back(d);
        if (complete) return;
        for (string kind : {"array", "division"}) {
            if (!(kind == "array" ? mentioned(name).count("[i]") > 0 : may_divide(name))) continue;
            Diagnostic d;
            d.code = kind + ".unproved"; d.target = label_of(name); d.location = place_of(name);
            d.message = (labels.count(name) ? d.target : "'" + name + "'") + " is too complex to follow, so its " +
                        (kind == "array" ? "array indices" : "divisors") + " are not checked at compile time";
            found.risks.push_back(d);
        }
    }
    template <class T> static void keep_common(std::set<T> &a, const std::set<T> &b) {
        for (auto it = a.begin(); it != a.end();) it = b.count(*it) ? std::next(it) : a.erase(it);
    }
    // Finds the units that call each other (Tarjan's algorithm). Returns the
    // lowest position on the `stack` that the unit can get back to.
    size_t find_groups(const string &name, map<string, size_t> &position, vector<string> &stack) {
        const size_t mine = position[name] = stack.size();
        size_t lowest = mine;
        stack.push_back(name);
        for (auto &callee : callees[name]) {
            auto known = position.find(callee);
            lowest = std::min(lowest, known == position.end() ? find_groups(callee, position, stack) : known->second);
        }
        if (lowest < mine) return lowest;
        const int group = (int)groups.size();
        if (stack.size() > mine + 1 || callees[name].count(name))
            for (size_t i = mine; i < stack.size(); ++i) groups[stack[i]] = group;
        for (size_t i = mine; i < stack.size(); ++i) position[stack[i]] = string::npos; // finished
        stack.resize(mine);
        return string::npos;
    }
    void find_calls() {
        for (auto &body : bodies) {
            auto &out = callees[body.first];
            auto it = facts.find(label_of(body.first));
            if (it == facts.end()) continue;
            for (auto fact : it->second) {
                vector<string> units;
                if (fact->kind == CodeFact::USE_FUNCTION) units = {fact->name};
                if (fact->kind == CodeFact::CALL_METHOD) units = units_behind(fact->type, fact->name);
                if (fact->kind == CodeFact::USE_TYPE && constructs(body.first, fact->type)) units = {fact->type + ".constructor"};
                for (auto &name : units) if (bodies.count(name)) out.insert(name);
            }
        }
        map<string, size_t> position;
        vector<string> stack;
        for (auto &body : bodies) if (!position.count(body.first)) find_groups(body.first, position, stack);
    }
    bool may_repeat(const string &name) { return groups.count(name) || mentioned(name).count("a loop"); }
    // The functions that a clause may call; a method counts for every type that has it.
    template <class T> std::set<string> called_by(const vector<T *> &clauses) {
        std::set<string> names, out;
        for (auto clause : clauses) assigned(clause, names);
        for (auto &body : bodies) {
            const string &name = body.first;
            if (names.count("()" + name.substr(name.find('.') == string::npos ? 0 : name.find('.') + 1))) out.insert(name);
        }
        return out;
    }
    // Reports the units that do not return, or whose `ensures` only holds if they do.
    void report_endings() {
        struct Reason { string text, location; };
        map<string, Reason> why; // units that may not return
        auto at = [](const string &location) { return (location.empty() ? "" : " at " + location) + " may never end"; };
        std::set<string> stuck;  // recursive units that cannot return: each way to do so needs another one that does
        for (auto &body : bodies) {
            const string &name = body.first;
            if (!may_repeat(name)) continue;
            auto &end = endings[name];
            if (!end.complete) { why[name] = {"'" + label_of(name) + "' is too complex to follow", place_of(name)}; continue; }
            for (auto &l : end.loops) if (!l.second && !why.count(name)) why[name] = {"the loop" + at(l.first), l.first};
            if (groups.count(name)) stuck.insert(name);
        }
        for (auto &group : groups) {
            if (why.count(group.first)) continue;
            vector<Step> steps;
            bool complete = true;
            for (auto &other : groups) {
                if (other.second != group.second) continue;
                auto &end = endings[other.first];
                complete = complete && end.complete;
                steps.insert(steps.end(), end.calls.begin(), end.calls.end());
            }
            const string &site = endings[group.first].call_site;
            if (!complete || !must_end(steps)) why[group.first] = {"the recursion" + at(site), site};
        }
        for (bool more = true; more;) {
            more = false;
            for (auto it = stuck.begin(); it != stuck.end();) {
                bool returns = false;
                for (auto &path : endings[*it].paths) {
                    bool needs = false;
                    for (auto &name : path) needs = needs || stuck.count(name);
                    returns = returns || !needs;
                }
                more = more || returns;
                it = returns ? stuck.erase(it) : std::next(it);
            }
        }
        for (auto &name : stuck) {
            auto &end = endings[name];
            if (end.paths.empty()) continue;
            string callee;
            for (auto &other : end.paths[0]) if (stuck.count(other) && callee != name) callee = other;
            Diagnostic d;
            d.code = "termination.never"; d.location = end.call_site; d.target = name;
            d.message = "'" + name + "' never returns, because it always calls " + (callee == name ? "itself" : "'" + callee + "'");
            end.never = {d}; // for all values, not only for some
        }
        for (auto &body : bodies) {
            auto contract = in.contracts.find(body.first);
            if (contract == in.contracts.end() || contract->second.ensures.empty()) continue;
            auto called = called_by(contract->second.ensures);
            called.erase(body.first);
            callees[body.first].insert(called.begin(), called.end());
        }
        for (bool more = true; more;) {
            more = false;
            for (auto &caller : callees)
                for (auto &name : caller.second) {
                    if (why.count(caller.first) || !why.count(name)) continue;
                    Reason reason = why.at(name);
                    if (reason.text.compare(0, 9, "it calls ")) reason.text = "it calls '" + name + "', and " + reason.text;
                    why[caller.first] = reason;
                    more = true;
                }
        }
        for (auto &body : bodies) {
            const string &name = body.first;
            auto end = endings.find(name);
            if (end != endings.end() && !end->second.never.empty()) {
                found.risks.insert(found.risks.end(), end->second.never.begin(), end->second.never.end());
                continue;
            }
            auto contract = in.contracts.find(name);
            if (!why.count(name) || contract == in.contracts.end() || contract->second.ensures.empty()) continue;
            Diagnostic d;
            d.code = "termination.unproved"; d.target = name;
            // At the cause, so that the settings for that file apply.
            d.location = why.at(name).location;
            d.related = {place_of(name), contract->second.ensures[0]->location};
            d.message = "'" + name + "' may not return, because " + why.at(name).text + ", and its 'ensures' only holds when it returns";
            found.risks.push_back(d);
        }
    }
    string severity_of(const Diagnostic &d) const {
        auto settings = in.settings.find(file_of(d.location));
        return settings ? verify_rules(*settings).at(d.code) : "warning";
    }
    void give_up(const string &name, const ContractInfo &info) {
        bool relevant = !info.ensures.empty() || !info.exit.empty();
        for (auto clause : info.ensures) keep(clause);
        for (auto clause : info.exit) keep(clause);
        auto known = facts.find(label_of(name));
        if (known != facts.end())
            for (auto fact : known->second) {
                string callee;
                if (fact->kind == CodeFact::USE_FUNCTION) callee = fact->name;
                if (fact->kind == CodeFact::CALL_METHOD) callee = fact->type + "." + fact->name;
                // An invariant may not hold in the middle of this unit.
                if (fact->kind == CodeFact::CALL_METHOD && fact->on_this && fact->type == unit_type && in.contracts.count(callee) &&
                    !in.contracts.at(callee).entry.empty()) weak.insert(callee);
                if (fact->kind == CodeFact::USE_TYPE && constructs(name, fact->type)) callee = fact->type + ".constructor";
                auto contract = in.contracts.find(callee);
                if (contract == in.contracts.end()) continue;
                for (auto clause : contract->second.requires_) { keep(clause); in_code.insert({0, clause}); relevant = true; }
            }
        if (!relevant) return;
        Diagnostic d;
        d.severity = "warning"; d.code = "contract.unproved"; d.target = name;
        auto function = functions.find(name);
        if (function != functions.end()) d.location = function->second->location;
        d.message = (labels.count(name) ? labels.at(name) : "'" + name + "'") + " is too complex to follow, so the contracts it uses will be checked when the program runs";
        found.warnings.push_back(d);
    }
    void record_proofs() {
        std::set<string> violated, unproved, overflow, kept;
        for (auto &d : found.errors) if (!d.clause.empty()) violated.insert(d.blame == "caller" ? d.related.at(0) : d.location);
        for (auto &d : found.warnings) if (!d.clause.empty()) unproved.insert(d.blame == "caller" ? d.related.at(0) : d.location);
        for (auto &o : found.overflows) for (auto clause : o.second) overflow.insert(clause->location);
        for (auto clause : found.kept) kept.insert(clause->location);
        kept.insert(found.kept_requires.begin(), found.kept_requires.end());
        auto record = [&](const ContractSt *clause, bool checked) {
            const string &at = clause->location;
            checked = checked || kept.count(at);
            in.proofs[at] = violated.count(at) ? Proof::VIOLATED : !checked ? Proof::PROVED :
                            overflow.count(at) && !unproved.count(at) ? Proof::OVERFLOW_ : Proof::UNPROVED;
        };
        for (auto &contract : in.contracts) {
            auto &c = contract.second;
            for (auto clause : c.requires_) record(clause, contract.first == "main");
            // Nothing implements the contract of the trait itself; see its types.
            if (!is_trait_name(c.self)) for (auto clause : c.ensures) record(clause, false);
            for (auto clause : c.exit) record(clause, checked_on_entry(clause));
        }
    }
    // The clauses that are checked when the program runs although nothing was said
    // about them. Only Strict Contracts mode asks for this.
    void report_silent_checks() {
        std::set<string> known, kept, done;
        bool lost = false; // the requirements that a function too complex to follow may break
        for (auto list : {&found.errors, &found.warnings})
            for (auto &d : *list) {
                known.insert(d.location);
                known.insert(d.related.begin(), d.related.end());
                lost = lost || d.clause.empty();
            }
        for (auto &overflow : found.overflows) for (auto clause : overflow.second) known.insert(clause->location);
        for (auto clause : found.kept) kept.insert(clause->location);
        for (auto &contract : in.contracts) {
            auto &c = contract.second;
            auto report = [&](const ContractSt *clause, const string &reason) {
                if (!in.strict.applies(clause->location) || known.count(clause->location) || !done.insert(clause->location).second) return;
                Diagnostic d;
                d.severity = "warning"; d.code = "contract.unproved";
                d.location = clause->location; d.target = clause->target; d.clause = clause->clause;
                d.message = "'" + clause->clause + "' in " + clause->target + " will be checked when the program runs, because " + reason;
                found.warnings.push_back(d);
            };
            for (auto clause : c.requires_) {
                if (contract.first == "main") report(clause, "nothing in the program calls 'main'");
                else if (!lost && found.kept_requires.count(clause->location)) report(clause, "a function in the program is too complex to follow");
            }
            for (auto clause : c.entry)
                if (checked_on_entry(clause) && !kept.count(clause->location)) report(clause, "other code may share the array and change its length");
        }
    }
    // Nothing else changes the fields, except arrays that are shared.
    static bool checked_on_entry(const ContractSt *invariant) { return invariant->clause.find(".length") != string::npos; }
    // Whether the unit has a contract or uses something that has one.
    bool concerned(const string &name) const {
        if (in.contracts.count(name)) return true;
        auto it = facts.find(name);
        if (it == facts.end()) return false;
        for (auto fact : it->second) {
            if (fact->kind == CodeFact::USE_FUNCTION && in.contracts.count(fact->name)) return true;
            if (fact->kind == CodeFact::CALL_METHOD && in.contracts.count(fact->type + "." + fact->name)) return true;
            if (fact->kind == CodeFact::USE_TYPE && in.contracts.count(fact->type + ".constructor")) return true;
        }
        return false;
    }

public:
    Verifier(const VerifyInput &in, const Prover &quick, const Prover &prover) : in(in), quick(quick), prover(prover) {
        for (auto f : in.functions) {
            if (auto header = dynamic_cast<const ImportCHeader *>(f)) c_headers.push_back(header->getHeaderPath());
            functions[f->getName()] = f;
            if (f->isImport() || f->generated) continue;
            const string name = f->label.empty() ? source_name(f->getName()) : f->getName();
            bodies[name] = {f->getBody(), f->getArgs()};
            if (f->getRetType() == VarType::INT || f->getRetType() == VarType::CHAR || is_float_type(f->getRetType())) narrow[name] = f->getRetType();
            if (!f->label.empty()) labels[f->getName()] = "example \"" + f->label + "\"";
        }
        for (auto &entry : g_class_defs) {
            auto &c = entry.second;
            if (c.is_trait) continue;
            for (auto &m : c.methods)
                if (m.second->class_name == c.name && !m.second->generated && m.second->body) {
                    const string name = c.name + "." + source_name(m.first);
                    bodies[name] = {m.second->body, m.second->params};
                    if (m.second->ret_type == VarType::INT || m.second->ret_type == VarType::CHAR || is_float_type(m.second->ret_type)) narrow[name] = m.second->ret_type;
                }
        }
        for (auto &fact : in.record.code)
            facts[fact.unit_type.empty() ? fact.unit : fact.unit_type + "." + fact.unit].push_back(&fact);
    }
    // The code of a constructor without the checks around it.
    void add_constructor(const string &type, const ConstructorInfo *constructor) {
        if (constructor && constructor->body) bodies[type + ".constructor"] = {constructor->body, constructor->param_decls};
    }
    void run() {
        find_calls();
        size_t known;
        do { // what a method can rely on depends on how others call it
            known = weak.size();
            found = Outcome();
            visited.clear();
            open.clear();
            in_code.clear();
            in_contracts.clear();
            for (auto &body : bodies) visit(body.first);
        } while (weak.size() != known);
        for (auto &body : bodies) {
            const string &name = body.first;
            if (concerned(label_of(name)) || !(mentioned(name).count("[i]") || may_divide(name) || may_repeat(name))) continue;
            size_t dot = name.find('.');
            const auto before = weak;
            check_unit(name, dot == string::npos ? "" : name.substr(0, dot), dot != string::npos && name.substr(dot + 1) == "constructor", true);
            weak = before;
        }
        report_endings();
        report_overflows();

        for (auto &contract : in.contracts) {
            auto &c = contract.second;
            // Nothing in the program calls `main`.
            for (auto clause : c.requires_) clause->needed = contract.first == "main" || found.kept_requires.count(clause->location) > 0;
            for (auto clause : c.ensures) clause->needed = found.kept.count(clause) > 0;
            for (auto clause : c.exit) clause->needed = found.kept.count(clause) > 0;
            for (auto clause : c.entry)
                clause->needed = found.kept_invariants.count(c.self) > 0 || checked_on_entry(clause);
        }
        record_proofs();
        report_silent_checks();
        for (auto &d : found.warnings) {
            in.strict.judge(d, d.location.empty() ? place_of(d.target) : d.location);
            (d.severity == "error" ? found.errors : in.warnings).push_back(d);
        }
        for (auto &d : found.risks) {
            d.severity = severity_of(d);
            if (d.code.compare(0, 9, "overflow.") == 0) in.strict.judge(d, d.location);
            if (d.severity != "off") (d.severity == "error" ? found.errors : in.warnings).push_back(d);
        }
        if (!found.errors.empty()) throw SpecError(found.errors);
    }
};
} // namespace

bool strict_setting(const Settings &settings) {
    auto verify = settings.root.get("verify", JsonValue::OBJECT, "verify");
    auto strict = verify ? verify->get("strict", JsonValue::BOOLEAN, "verify.strict") : nullptr;
    return strict && strict->boolean;
}

bool StrictContracts::applies(const string &location) const {
    auto settings = _settings.find(file_of(location));
    return (settings && strict_setting(*settings)) || (_option && settings == _settings.find(_main));
}

void StrictContracts::judge(Diagnostic &d, const string &location) const {
    if (applies(location)) { d.severity = "error"; return; }
    auto main = _settings.find(_main);
    if (d.severity == "error" || !(_option || (main && strict_setting(*main)))) return;
    d.severity = "warning";
    auto settings = _settings.find(file_of(location));
    d.message += "; not an error, because " + (settings ? settings->file + " does not set 'verify.strict'" : "no settings apply to this file");
}

map<string, string> verify_rules(const Settings &settings) {
    map<string, string> rules;
    for (string code : {"array.bounds", "array.unproved", "division.zero", "division.unproved", "termination.never", "termination.unproved",
                        "overflow.range", "overflow.unproved"}) rules[code] = "warning";
    auto verify = settings.root.get("verify", JsonValue::OBJECT, "verify");
    if (!verify) return rules;
    verify->allow_only({"rules", "strict"}, "verify");
    auto given = verify->get("rules", JsonValue::OBJECT, "verify.rules");
    if (!given) return rules;
    vector<string> codes;
    for (auto &rule : rules) codes.push_back(rule.first);
    given->allow_only(codes, "verify.rules");
    for (auto &item : given->items) {
        if (item.kind != JsonValue::STRING || (item.text != "off" && item.text != "warning" && item.text != "error"))
            settings_error(item.location, "the severity of 'verify.rules." + item.key + "' must be \"off\", \"warning\" or \"error\"");
        rules[item.key] = item.text;
    }
    return rules;
}

void verify_contracts(const VerifyInput &in) {
    const LinearProver linear;
    const Z3Prover z3(in.z3);
    const ProverPair prover(linear, z3);
    Verifier verifier(in, linear, condition_log ? (const Prover &)linear : prover);
    for (auto &entry : g_class_defs) verifier.add_constructor(entry.first, entry.second.constructor);
    for (auto &entry : g_struct_defs) verifier.add_constructor(entry.first, entry.second.constructor);
    verifier.run();
}
