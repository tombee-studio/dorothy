/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Checks each contract by itself, before its implementation exists: whether
// the cases written with `==>` leave out an input (a gap), and whether the
// clauses ask for different results for the same input (a conflict). See
// chapter 4.10 of docs/spec/spec-block.md.
//
// Every value that a contract reads is an unknown ("atom") in a linear
// expression. The outputs are those that the call decides, such as `result`.
// A conflict is an input for which no outputs satisfy the clauses, so the
// outputs are eliminated first and the rest is a condition on the input.
//
// An atom with a `tag` stands for something this analysis does not know. What
// depends on one is reported as undecided.
#include <algorithm>
#include <climits>
#include <functional>

#include "../include/condition_text.hpp"
#include "../include/linear.hpp"
#include "../include/parser.hpp"

using namespace linear;

namespace {

const size_t kMostSolves = 20000; // for one contract
const long long kLiteral = 1LL << 50; // ids of the contents of strings
const long long kNoLow = LLONG_MIN / 4, kNoHigh = LLONG_MAX / 4;

// The values before and after the call. `old(...)` and `requires` read BEFORE.
enum Phase { BEFORE, AFTER };

struct Clause {
    Expression *exp;
    string text, location;
    bool inherited = false; // from the trait, which is checked by itself
};

struct Contract {
    const SpecDef *spec;
    const SpecMethod *method;
    bool is_constructor = false;
    string self; // the type of `this`, or ""
    vector<Clause> requires_, ensures, invariants;
    map<string, Expression *> olds;  // variables that stand for `old(...)`
    map<string, TypeInfo> variables; // the parameters and `result$`

    string target() const {
        if (spec->kind == SpecDef::FUNCTION) return spec->name;
        return spec->name + "." + (is_constructor ? "constructor" : method->signature->name);
    }
};

struct Program {
    const vector<SpecDef> &specs;
    const vector<FlowDef> &flows;
    const vector<Function *> &functions;
};

class CaseChecker {
    enum Kind { NUMBER, REAL, TEXT, REFERENCE };
    struct Atom {
        string text; // as in the source, or "" for what is only used by the solver
        Kind kind;
        string tag, flow;
        bool before = false; // can only be written with `old`
        bool output = false;
        bool loose = false; // not an output, but the call may change it
        vector<Lin> facts; // each <= 0, always
    };
    struct Path { // the conditions that lead to a case
        vector<Lin> le, ne;
        string vague;
    };
    typedef vector<Path> Paths;
    struct Value { Kind kind = NUMBER; Lin e; };
    typedef vector<pair<Path, Value>> Results;
    // One requirement: when all of `conditions` hold, so does `then`.
    struct Item {
        vector<const Expression *> conditions;
        const Expression *then;
        const Clause *clause;
    };
    struct Witness {
        enum { NONE, UNDECIDED, DEFINITE } found = NONE;
        string reason;
        vector<pair<string, string>> values;
    };
    // A property, element or call, whose value can differ before and after.
    struct Use { bool stated = false, as_value = false, in_old = false, after = false, writable = false, of_result = false; };

    const Program &program;
    const Contract &contract;
    vector<Diagnostic> &errors, &warnings;
    vector<Atom> atoms;
    map<string, int> ids;
    map<string, long long> literals;
    map<string, Use> uses;
    vector<Item> items;
    size_t solves = 0;

    // ----- Types -----

    const SpecDef *type_spec(const string &name) const {
        for (auto &spec : program.specs) if (spec.kind == SpecDef::TYPE && spec.name == name) return &spec;
        return nullptr;
    }
    // The implementation may not exist yet, so the specs come first.
    bool find_field(const string &owner, const string &name, TypeInfo &type, bool &weak) const {
        auto search = [&](const SpecDef &spec) {
            for (auto &field : spec.fields) if (field.name == name) { type = field.type; weak = field.is_weak; return true; }
            return false;
        };
        if (auto spec = type_spec(owner)) {
            if (search(*spec)) return true;
            for (auto &role : program.specs)
                if (role.kind == SpecDef::STEREOTYPE && role.name == spec->stereotype.name && search(role)) return true;
        }
        const vector<FieldInfo> *fields = g_struct_defs.count(owner) ? &g_struct_defs.at(owner).fields :
                                          g_class_defs.count(owner) ? &g_class_defs.at(owner).fields : nullptr;
        if (fields) for (auto &field : *fields) {
            if (field.name != name) continue;
            type = field.type_info;
            type.base_type = field.type; type.is_nullable = field.is_nullable;
            if (type.type_name.empty()) type.type_name = field.struct_name;
            weak = field.is_weak;
            return true;
        }
        return false;
    }
    static TypeInfo simple(VarType base) { TypeInfo type; type.base_type = base; return type; }
    static TypeInfo result_of(const MethodInfo &method) {
        auto type = method.ret_type_info;
        type.base_type = method.ret_type; type.is_nullable = method.is_ret_nullable;
        if (type.type_name.empty()) type.type_name = method.ret_type_name;
        return type;
    }
    TypeInfo method_type(const string &owner, const string &name) const {
        for (auto &spec : program.specs)
            if ((spec.kind == SpecDef::TYPE || spec.kind == SpecDef::TRAIT || spec.kind == SpecDef::IMPL) && spec.name == owner)
                for (auto &method : spec.methods) if (method.signature->name == name) return result_of(*method.signature);
        auto methods = methods_of(owner);
        return methods && methods->count(name) ? result_of(*methods->at(name)) : simple(VarType::LONG);
    }
    TypeInfo type_of(const Expression *e) const {
        if (dynamic_cast<const ThisExpr *>(e)) {
            auto type = simple(VarType::CLASS);
            type.type_name = contract.self;
            return type;
        }
        if (auto x = dynamic_cast<const Variable *>(e)) {
            auto old = contract.olds.find(x->getVarName());
            if (old != contract.olds.end()) return type_of(old->second);
            auto known = contract.variables.find(x->getVarName());
            return known == contract.variables.end() ? simple(VarType::LONG) : known->second;
        }
        if (auto x = dynamic_cast<const MemberAccess *>(e)) {
            auto owner = type_of(x->getObject());
            TypeInfo type = simple(owner.is_array() ? VarType::INT : VarType::LONG);
            bool weak;
            if (!owner.is_array()) find_field(owner.type_name, x->getMember(), type, weak);
            return type;
        }
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return type_of(x->getPointer()).get_element_type();
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) return method_type(type_of(x->getObject()).type_name, x->getMethodName());
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) {
            for (auto &spec : program.specs)
                if (spec.kind == SpecDef::FUNCTION && spec.name == x->getId()) return result_of(*spec.methods[0].signature);
            for (auto function : program.functions) {
                if (function->getName() != x->getId()) continue;
                auto type = function->getReturnTypeInfo();
                type.base_type = function->getRetType(); type.is_nullable = function->isRetNullable();
                return type;
            }
            return simple(VarType::LONG);
        }
        if (dynamic_cast<const FloatExp *>(e)) return simple(VarType::DOUBLE);
        if (dynamic_cast<const StringExp *>(e)) return simple(VarType::STRING);
        if (dynamic_cast<const NullExp *>(e)) return simple(VarType::POINTER);
        if (auto x = dynamic_cast<const AsExp *>(e)) {
            auto type = simple(VarType::CLASS);
            type.type_name = x->getClassName(); type.is_nullable = true;
            return type;
        }
        if (arithmetic_operator(e)[0]) {
            auto children = e->children();
            auto a = type_of(children[0]).base_type, b = type_of(children[1]).base_type;
            if (a == VarType::STRING || b == VarType::STRING) return simple(VarType::STRING);
            if (is_float_type(a) || is_float_type(b)) return simple(VarType::DOUBLE);
        }
        return simple(VarType::LONG);
    }
    static Kind kind_of(const TypeInfo &type) {
        if (is_float_type(type.base_type)) return REAL;
        if (type.base_type == VarType::STRING) return TEXT;
        return type.base_type == VarType::CLASS || type.base_type == VarType::ARRAY || type.base_type == VarType::POINTER ||
               type.base_type == VarType::STRUCT ? REFERENCE : NUMBER;
    }

    // ----- Source text -----

    static const char *arithmetic_operator(const Expression *e) {
        return dynamic_cast<const AddExp *>(e) ? "+" : dynamic_cast<const SubExp *>(e) ? "-" : dynamic_cast<const MulExp *>(e) ? "*" :
               dynamic_cast<const DivExp *>(e) ? "/" : dynamic_cast<const ModExp *>(e) ? "%" : "";
    }
    static const char *comparison_operator(const Expression *e) {
        return dynamic_cast<const EQExp *>(e) ? "==" : dynamic_cast<const NEExp *>(e) ? "!=" : dynamic_cast<const LTExp *>(e) ? "<" :
               dynamic_cast<const LEExp *>(e) ? "<=" : dynamic_cast<const GTExp *>(e) ? ">" : dynamic_cast<const GEExp *>(e) ? ">=" : "";
    }
    // The shortest text that is only right for this number, and never that of an integer: `n / 2.0` is not `n / 2`.
    static string text_of(double value) {
        char text[40];
        for (int digits = 15; digits <= 17; ++digits) {
            snprintf(text, sizeof(text), "%.*g", digits, value);
            if (strtod(text, nullptr) == value) break;
        }
        return string(text) + (string(text).find_first_not_of("-0123456789") == string::npos ? ".0" : "");
    }
    // Two expressions with the same text have the same value in the same phase.
    string text_of(const Expression *e) const {
        auto inner = [&](const Expression *part) {
            bool compound = dynamic_cast<const LogicalExp *>(part) || dynamic_cast<const QuantifierExp *>(part) || arithmetic_operator(part)[0] || comparison_operator(part)[0];
            return compound ? "(" + text_of(part) + ")" : text_of(part);
        };
        auto list = [&](const vector<Expression *> &args) {
            string text;
            for (auto arg : args) text += (text.empty() ? "" : ", ") + text_of(arg);
            return "(" + text + ")";
        };
        if (auto x = dynamic_cast<const IntExp *>(e)) return to_string(x->getValue());
        if (dynamic_cast<const ThisExpr *>(e)) return "this";
        if (dynamic_cast<const NullExp *>(e)) return "null";
        if (auto x = dynamic_cast<const StringExp *>(e)) return "\"" + x->getString() + "\"";
        if (auto x = dynamic_cast<const FloatExp *>(e)) return text_of(x->getValue());
        if (auto x = dynamic_cast<const Variable *>(e)) {
            auto old = contract.olds.find(x->getVarName());
            if (old != contract.olds.end()) return "old(" + text_of(old->second) + ")";
            return x->getVarName().substr(0, x->getVarName().find('$'));
        }
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return inner(x->getObject()) + "." + x->getMember();
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return inner(x->getPointer()) + "[" + text_of(x->getIndex()) + "]";
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) return x->getId() + list(x->getArgs());
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) return inner(x->getObject()) + "." + x->getMethodName() + list(x->getArgs());
        if (auto x = dynamic_cast<const AsExp *>(e)) return "(" + text_of(x->getValue()) + " as " + x->getClassName() + ")";
        if (auto x = dynamic_cast<const QuantifierExp *>(e))
            return (x->all ? "forall " : "exists ") + x->name + " in " + text_of(x->getLow()) + ".." + text_of(x->getHigh()) + " : " + text_of(x->getBody());
        auto parts = e->children();
        string op = string(arithmetic_operator(e)) + comparison_operator(e);
        if (auto x = dynamic_cast<const LogicalExp *>(e)) {
            if (x->getOp() == LogicalExp::NOT) return "!" + inner(x->getLeft());
            op = x->getOp() == LogicalExp::AND ? "&&" : "||";
        }
        if (op.empty() || parts.size() != 2) throw TooComplex();
        // Not the same as `0 - x` if x is 0.0.
        if (auto x = dynamic_cast<const SubExp *>(e)) if (x->negates) return "-" + inner(x->getRight());
        return inner(parts[0]) + " " + op + " " + inner(parts[1]);
    }

    // ----- Places: what the call may change -----

    typedef std::function<void(const Expression *, const string &text, Phase)> Visit;
    void places(const Expression *e, Phase phase, const Visit &visit) const {
        auto x = dynamic_cast<const Variable *>(e);
        if (x) {
            auto old = contract.olds.find(x->getVarName());
            if (old != contract.olds.end()) return places(old->second, BEFORE, visit);
            if (x->getVarName() == "result$") visit(e, "result", phase);
            return;
        }
        if (auto call = dynamic_cast<const CallFuncExp *>(e)) {
            bool reads = false;
            for (auto arg : call->getArgs()) { reads = reads || kind_of(type_of(arg)) == REFERENCE; places(arg, phase, visit); }
            if (reads) visit(e, text_of(e), phase);
            return;
        }
        auto call = dynamic_cast<const CallMethodExp *>(e);
        auto index = dynamic_cast<const ArrayIndex *>(e);
        if (call || index || dynamic_cast<const MemberAccess *>(e)) visit(e, text_of(e), phase);
        if (call) for (auto arg : call->getArgs()) places(arg, phase, visit);
        if (index) places(index->getIndex(), phase, visit);
        if (call || index || dynamic_cast<const MemberAccess *>(e)) return;
        for (auto part : e->children()) places(part, phase, visit);
    }
    static bool lists(const SpecList &list, const string &owner, const string &field) {
        for (auto &item : list.names) if (item.owner == owner && item.name == field) return true;
        return false;
    }
    // Whether the spec lets the call change the value of a place.
    bool writable(const Expression *e) const {
        if (contract.is_constructor) return true;
        auto &own = contract.method->writes;
        auto type = contract.self.empty() ? contract.spec : type_spec(contract.self);
        if (auto x = dynamic_cast<const MemberAccess *>(e)) {
            string owner = type_of(x->getObject()).type_name;
            auto &field = x->getMember();
            bool allowed = owner == contract.self && !owner.empty()
                               ? !own.present || lists(own, "this", field) || lists(own, owner, field)
                               : type && lists(type->writes, owner, field) && (!own.present || lists(own, owner, field));
            return allowed || writable(x->getObject());
        }
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return writable(x->getPointer());
        if (dynamic_cast<const CallMethodExp *>(e) || dynamic_cast<const CallFuncExp *>(e))
            return contract.self.empty() ? !contract.spec->writes.names.empty() : !own.present || !own.names.empty();
        return false;
    }
    // The result itself, or something in it.
    bool of_result(const Expression *e) const {
        if (auto x = dynamic_cast<const Variable *>(e)) return x->getVarName() == "result$";
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return of_result(x->getObject());
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return of_result(x->getPointer());
        if (auto x = dynamic_cast<const AsExp *>(e)) return of_result(x->getValue());
        vector<Expression *> parts;
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) parts = x->getArgs();
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) { parts = x->getArgs(); parts.push_back(x->getObject()); }
        for (auto part : parts) if (of_result(part)) return true;
        return false;
    }
    Use use_of(const Expression *place, const string &text) const {
        auto known = uses.find(text);
        if (known != uses.end()) return known->second;
        Use use;
        use.writable = writable(place);
        use.of_result = of_result(place);
        return use;
    }
    // The contract says how the call changes it.
    bool changes(const Use &use) const { return contract.is_constructor || use.stated || (use.in_old && use.after); }
    bool is_output(const Use &use) const {
        return use.of_result || changes(use) || (use.as_value && use.writable);
    }
    bool reads_output(const Expression *e, Phase phase, const std::set<string> *among = nullptr) const {
        bool found = false;
        places(e, phase, [&](const Expression *place, const string &text, Phase at) {
            found = found || (at == AFTER && is_output(use_of(place, text)) && (!among || among->count(text)));
        });
        return found;
    }
    std::set<string> outputs_of(const Item &item) const {
        std::set<string> found;
        auto visit = [&](const Expression *place, const string &text, Phase at) {
            if (at == AFTER && is_output(use_of(place, text))) found.insert(text);
        };
        for (auto condition : item.conditions) places(condition, AFTER, visit);
        places(item.then, AFTER, visit);
        return found;
    }

    // `==` with `result` or a property on one side.
    bool decides(const Expression *e, string &target, string &value) const {
        auto equal = dynamic_cast<const EQExp *>(e);
        if (!equal) return false;
        const Expression *sides[] = {equal->getLeft(), equal->getRight()};
        for (bool result : {true, false})
            for (int i : {0, 1}) {
                auto variable = dynamic_cast<const Variable *>(sides[i]);
                if (result ? !(variable && variable->getVarName() == "result$") : !dynamic_cast<const MemberAccess *>(sides[i])) continue;
                target = text_of(sides[i]);
                value = text_of(sides[1 - i]);
                bool inside = false;
                places(sides[1 - i], AFTER, [&](const Expression *, const string &text, Phase at) { inside = inside || (at == AFTER && text == target); });
                if (!inside) return true;
            }
        return false;
    }

    void split(const Expression *e, vector<const Expression *> conditions, const Clause &clause) {
        auto logical = dynamic_cast<const LogicalExp *>(e);
        if (logical && logical->getOp() == LogicalExp::AND) {
            split(logical->getLeft(), conditions, clause);
            split(logical->getRight(), conditions, clause);
        } else if (logical && logical->implication) {
            conditions.push_back(static_cast<const LogicalExp *>(logical->getLeft())->getLeft());
            split(logical->getRight(), conditions, clause);
        } else {
            items.push_back({conditions, e, &clause});
        }
    }
    void collect_uses() {
        for (auto &item : items) {
            auto note = [&](const Expression *e, bool stated, bool as_value) {
                places(e, AFTER, [&](const Expression *place, const string &text, Phase at) {
                    auto &use = uses[text];
                    use.writable = writable(place);
                    use.of_result = of_result(place);
                    if (at == BEFORE) { use.in_old = true; return; }
                    use.after = true;
                    use.stated = use.stated || stated;
                    use.as_value = use.as_value || as_value;
                });
            };
            for (auto condition : item.conditions) note(condition, false, false);
            string target, value;
            bool result = decides(item.then, target, value) && target == "result";
            note(item.then, !result, result);
        }
    }

    // ----- Atoms -----

    // The phase only matters when the value may differ.
    Phase phase_of(const Expression *e, Phase phase) const {
        if (phase == BEFORE) return BEFORE;
        bool differs = false;
        places(e, phase, [&](const Expression *place, const string &text, Phase at) {
            auto use = use_of(place, text);
            differs = differs || (at == AFTER && (use.writable || is_output(use)));
        });
        return differs ? AFTER : BEFORE;
    }
    static string key_of(const string &text, Phase phase) { return (phase == AFTER ? "after " : "before ") + text; }
    int new_atom(const string &key, const Atom &atom, long long low, long long high) {
        int id = (int)atoms.size();
        ids[key] = id;
        atoms.push_back(atom);
        if (low > kNoLow) atoms[id].facts.push_back(combine(number(low), linear::atom(id), -1));
        if (high < kNoHigh) atoms[id].facts.push_back(combine(number(-high), linear::atom(id), 1));
        return id;
    }
    int atom_for(const vector<const Expression *> &read, const string &text, Phase phase, const TypeInfo &type, const string &tag) {
        Phase at = BEFORE;
        bool output = false, has_place = false, in_old = false;
        for (auto e : read) {
            if (phase_of(e, phase) == AFTER) at = AFTER;
            output = output || reads_output(e, phase);
            places(e, phase, [&](const Expression *, const string &name, Phase) {
                has_place = true;
                in_old = in_old || (uses.count(name) && uses.at(name).in_old);
            });
        }
        string key = key_of(text, at);
        auto known = ids.find(key);
        if (known != ids.end()) return known->second;
        Atom atom;
        atom.text = text; atom.kind = kind_of(type); atom.tag = tag; atom.flow = type.flow;
        atom.output = output;
        atom.loose = at == AFTER && !output;
        atom.before = at == BEFORE && has_place && in_old;
        long long low = kNoLow, high = kNoHigh;
        if (type.base_type == VarType::INT) { low = INT_MIN; high = INT_MAX; }
        if (type.base_type == VarType::CHAR) { low = -128; high = 127; }
        if (output && atom.kind == NUMBER) { low = kNoLow; high = kNoHigh; } // numbers do not wrap around
        for (auto &flow : program.flows) if (flow.name == type.flow) { low = 0; high = (long long)flow.states.size() - 1; }
        if (atom.kind == REFERENCE || atom.kind == TEXT) low = type.is_nullable ? 0 : 1;
        if (!read.empty())
            if (auto member = dynamic_cast<const MemberAccess *>(read[0]))
                if (read.size() == 1 && type_of(member->getObject()).is_array()) low = 0; // the length
        return new_atom(key, atom, low, high);
    }
    // Why the value of a place is not known exactly, or "".
    string tag_of(const Expression *e) const {
        if (auto x = dynamic_cast<const MemberAccess *>(e)) {
            TypeInfo type;
            bool weak = false;
            auto owner = type_of(x->getObject());
            if (!owner.is_array() && find_field(owner.type_name, x->getMember(), type, weak) && weak)
                return "the weak reference '" + text_of(e) + "' can become null";
            return tag_of(x->getObject());
        }
        if (dynamic_cast<const ArrayIndex *>(e)) return "the elements of arrays are not followed";
        if (dynamic_cast<const AsExp *>(e)) return "it depends on the type of an object";
        if (dynamic_cast<const CallMethodExp *>(e) || dynamic_cast<const CallFuncExp *>(e))
            return "it depends on the result of '" + text_of(e) + "'";
        if (dynamic_cast<const QuantifierExp *>(e)) return "it depends on '" + text_of(e) + "'";
        return "";
    }

    // ----- Conditions -----

    // `n >= 0 && n != 0 && n != 1` is `n >= 2`. The solver gives up when it has
    // to try many values one by one. Returns false when no value is left.
    static bool tighten(vector<Lin> &rows, vector<Lin> &different) {
        struct Range { long long low = kNoLow, high = kNoHigh; std::set<long long> excluded; };
        map<int, Range> ranges;
        vector<Lin> rest;
        for (auto &d : different) {
            if (d.terms.size() != 1 || std::abs(d.terms.begin()->second) != 1) { rest.push_back(d); continue; }
            ranges[d.terms.begin()->first].excluded.insert(-d.constant * d.terms.begin()->second);
        }
        for (auto &row : rows) {
            if (row.terms.size() != 1 || std::abs(row.terms.begin()->second) != 1) continue;
            auto range = ranges.find(row.terms.begin()->first);
            if (range == ranges.end()) continue;
            if (row.terms.begin()->second > 0) range->second.high = std::min(range->second.high, -row.constant);
            else range->second.low = std::max(range->second.low, row.constant);
        }
        for (auto &entry : ranges) {
            auto &range = entry.second;
            while (range.excluded.erase(range.low)) range.low++;
            while (range.excluded.erase(range.high)) range.high--;
            if (range.low > range.high) return false;
            if (range.low > kNoLow) rows.push_back(combine(number(range.low), linear::atom(entry.first), -1));
            if (range.high < kNoHigh) rows.push_back(combine(number(-range.high), linear::atom(entry.first), 1));
            for (long long value : range.excluded)
                if (value > range.low && value < range.high) rest.push_back(combine(number(-value), linear::atom(entry.first), 1));
        }
        different = rest;
        return true;
    }
    // Uses the equations among `rows` first. Without this, the solver can only
    // tell that a remainder exists as a fraction.
    Answer solve_equal(vector<Lin> rows, vector<Lin> different, Model &model) const {
        vector<pair<int, Lin>> replacements;
        for (bool found = true; found;) {
            found = false;
            const std::set<Lin> all(rows.begin(), rows.end());
            for (auto &row : all) {
                if (row.is_constant() || !all.count(scaled(row, -1))) continue;
                int chosen = -1; // prefer what the source mentions
                for (auto &term : row.terms)
                    if (std::abs(term.second) == 1 && (chosen < 0 || atoms[chosen].text.empty())) chosen = term.first;
                if (chosen < 0) continue;
                Lin rest = row;
                long long sign = rest.terms.at(chosen);
                rest.terms.erase(chosen);
                Lin value = scaled(rest, -sign);
                for (auto &r : rows) r = replaced(r, chosen, value);
                for (auto &d : different) d = replaced(d, chosen, value);
                replacements.push_back({chosen, value});
                found = true;
                break;
            }
        }
        for (auto &d : different) if (d.is_constant() && d.constant == 0) return IMPOSSIBLE;
        if (!tighten(rows, different)) return IMPOSSIBLE;
        if (proof::condition_log) proof::write_rows(*proof::condition_log, rows, different);
        auto answer = solve(rows, different, model);
        if (answer == POSSIBLE)
            for (auto r = replacements.rbegin(); r != replacements.rend(); ++r) model[r->first] = value_in(r->second, model);
        return answer;
    }

    struct Solution { Answer answer; std::set<int> used; Model model; };
    // `used` starts as what the question is about, and grows to everything that has to do with it.
    Solution solution(const Path &path, std::set<int> used) {
        if (++solves > kMostSolves) throw TooComplex();
        vector<Lin> rows, different;
        vector<bool> taken(path.le.size() + path.ne.size());
        std::set<int> known;
        for (bool grown = true; grown;) {
            grown = false;
            for (size_t i = 0; i < taken.size(); ++i) {
                auto &row = i < path.le.size() ? path.le[i] : path.ne[i - path.le.size()];
                bool touches = row.is_constant();
                for (auto &term : row.terms) touches = touches || used.count(term.first);
                if (taken[i] || !touches) continue;
                taken[i] = grown = true;
                for (auto &term : row.terms) used.insert(term.first);
                (i < path.le.size() ? rows : different).push_back(row);
            }
            for (int id : vector<int>(used.begin(), used.end())) {
                if (!known.insert(id).second) continue;
                grown = true;
                for (auto &fact : atoms[id].facts) {
                    rows.push_back(fact);
                    for (auto &term : fact.terms) used.insert(term.first);
                }
            }
        }
        Solution result;
        result.answer = solve_equal(rows, different, result.model);
        result.used = used;
        return result;
    }
    static std::set<int> atoms_in(const Lin &row) {
        std::set<int> found;
        for (auto &term : row.terms) found.insert(term.first);
        return found;
    }
    // These return false when the path becomes impossible.
    bool assume_le(Path &path, const Lin &row) {
        if (row.is_constant()) return row.constant <= 0;
        path.le.push_back(row);
        return solution(path, atoms_in(row)).answer != IMPOSSIBLE;
    }
    bool assume_ne(Path &path, const Lin &row) {
        if (row.is_constant()) return row.constant != 0;
        path.ne.push_back(row);
        return solution(path, atoms_in(row)).answer != IMPOSSIBLE;
    }
    bool assume_eq(Path &path, const Lin &row) {
        if (row.is_constant()) return row.constant == 0;
        path.le.push_back(row);
        path.le.push_back(scaled(row, -1));
        return solution(path, atoms_in(row)).answer != IMPOSSIBLE;
    }

    Results eval(const Expression *e, Phase phase, const Path &path) {
        auto value = [&](const Lin &lin, Kind kind = NUMBER) { return Results{{path, {kind, lin}}}; };
        auto unknown = [&](const string &tag) {
            auto type = type_of(e);
            return value(linear::atom(atom_for({e}, text_of(e), phase, type, tag)), kind_of(type));
        };
        if (auto x = dynamic_cast<const IntExp *>(e)) return value(number(x->getValue()));
        if (dynamic_cast<const NullExp *>(e)) return value(number(0), REFERENCE);
        if (dynamic_cast<const FloatExp *>(e)) return value(number(0), REAL);
        if (auto x = dynamic_cast<const StringExp *>(e)) {
            auto known = literals.insert({x->getString(), kLiteral + (long long)literals.size()});
            return value(number(known.first->second), TEXT);
        }
        if (auto x = dynamic_cast<const Variable *>(e)) {
            auto old = contract.olds.find(x->getVarName());
            return old == contract.olds.end() ? unknown("") : eval(old->second, BEFORE, path);
        }
        if (dynamic_cast<const ThisExpr *>(e)) return unknown("");
        if (dynamic_cast<const MemberAccess *>(e) || dynamic_cast<const ArrayIndex *>(e) || dynamic_cast<const AsExp *>(e) ||
            dynamic_cast<const CallMethodExp *>(e) || dynamic_cast<const CallFuncExp *>(e) ||
            dynamic_cast<const QuantifierExp *>(e)) return unknown(tag_of(e));
        if (dynamic_cast<const LogicalExp *>(e) || comparison_operator(e)[0]) {
            Paths yes, no;
            branch(e, phase, path, yes, no);
            Results out;
            for (auto &p : yes) out.push_back({p, {NUMBER, number(1)}});
            for (auto &p : no) out.push_back({p, {NUMBER, number(0)}});
            return out;
        }
        string op = arithmetic_operator(e);
        if (op.empty()) throw TooComplex();
        auto kind = kind_of(type_of(e));
        if (kind == REAL) return value(number(0), REAL); // compared by its text
        if (kind == TEXT) return unknown("the contents of strings are not followed");
        Results out;
        for (auto &a : eval(e->children()[0], phase, path))
            for (auto &b : eval(e->children()[1], phase, a.first)) {
                auto &left = a.second.e, &right = b.second.e;
                auto add = [&](const Path &p, const Lin &lin) { out.push_back({p, {NUMBER, lin}}); };
                if (a.second.kind != NUMBER || b.second.kind != NUMBER) throw TooComplex();
                if (op == "+") add(b.first, combine(left, right, 1));
                else if (op == "-") add(b.first, combine(left, right, -1));
                else if (op == "*" && left.is_constant()) add(b.first, scaled(right, left.constant));
                else if (op == "*" && right.is_constant()) add(b.first, scaled(left, right.constant));
                else if (op != "*" && right.is_constant() && right.constant > 0) divide(e, phase, b.first, left, right.constant, op == "%", add);
                else add(b.first, linear::atom(atom_for({e}, text_of(e), phase, type_of(e), op == "*" ? "it multiplies two values that are not constant" :
                                                                       "it divides by a value that is not a positive constant")));
            }
        return out;
    }
    // The quotient is rounded towards 0, so it depends on the sign.
    template <class Add> void divide(const Expression *e, Phase phase, const Path &path, const Lin &left, long long by, bool remainder, const Add &add) {
        if (left.is_constant()) return add(path, number(remainder ? left.constant % by : left.constant / by));
        for (int sign : {1, -1}) {
            Path p = path;
            if (!assume_le(p, sign > 0 ? scaled(left, -1) : combine(left, number(1), 1))) continue;
            string key = to_string(sign) + " " + to_string(by) + " " + to_string(left.constant);
            for (auto &term : left.terms) key += " " + to_string(term.first) + ":" + to_string(term.second);
            if (!ids.count("quotient " + key)) {
                Atom part;
                part.kind = NUMBER;
                part.output = reads_output(e, phase);
                int q = new_atom("quotient " + key, part, kNoLow, kNoHigh);
                int r = new_atom("remainder " + key, part, sign > 0 ? 0 : 1 - by, sign > 0 ? by - 1 : 0);
                // left == by * q + r
                Lin rest = combine(combine(left, linear::atom(q), -by), linear::atom(r), -1);
                atoms[q].facts = {rest, scaled(rest, -1)};
                atoms[r].facts.insert(atoms[r].facts.end(), {rest, scaled(rest, -1)});
            }
            add(p, linear::atom(ids.at((remainder ? "remainder " : "quotient ") + key)));
        }
    }

    void branch(const Expression *e, Phase phase, const Path &path, Paths &yes, Paths &no) {
        if (auto logical = dynamic_cast<const LogicalExp *>(e)) {
            Paths left_yes, left_no;
            branch(logical->getLeft(), phase, path, left_yes, left_no);
            if (logical->getOp() == LogicalExp::NOT) std::swap(left_yes, left_no);
            bool both = logical->getOp() == LogicalExp::AND;
            auto &decided = both ? left_no : left_yes, &open = both ? left_yes : left_no;
            (both ? no : yes).insert((both ? no : yes).end(), decided.begin(), decided.end());
            if (logical->getOp() == LogicalExp::NOT) no.insert(no.end(), left_no.begin(), left_no.end());
            else for (auto &p : open) branch(logical->getRight(), phase, p, yes, no);
            return;
        }
        string op = comparison_operator(e);
        if (op.empty()) {
            for (auto &r : eval(e, phase, path)) {
                if (r.second.kind != NUMBER) throw TooComplex(); // an error of the type checker
                compare(r.first, r.second.e, "!=", yes, no);
            }
            return;
        }
        const Expression *left = e->children()[0], *right = e->children()[1];
        if (op[0] == '>') { std::swap(left, right); op[0] = '<'; }
        if (kind_of(type_of(left)) == REAL || kind_of(type_of(right)) == REAL) {
            string a = text_of(left), b = text_of(right);
            bool negated = op == "!=";
            if (negated) op = "==";
            if (op == "==" && b < a) std::swap(a, b);
            TypeInfo truth = simple(VarType::LONG);
            int id = atom_for({left, right}, a + " " + op + " " + b, phase, truth, "it uses floating-point numbers");
            if (atoms[id].facts.empty()) atoms[id].facts = {scaled(linear::atom(id), -1), combine(linear::atom(id), number(1), -1)};
            atoms[id].kind = REAL;
            return compare(path, linear::atom(id), negated ? "==" : "!=", yes, no);
        }
        for (auto &a : eval(left, phase, path))
            for (auto &b : eval(right, phase, a.first)) {
                Lin difference = combine(a.second.e, b.second.e, -1);
                size_t first = yes.size(), other = no.size();
                compare(b.first, difference, op, yes, no);
                if (a.second.kind != REFERENCE || difference.terms.size() < 2) continue;
                auto &same = op == "==" ? yes : no;
                for (size_t i = op == "==" ? first : other; i < same.size(); ++i) same[i].vague = "two references are to the same object";
            }
    }
    // `row` compared with 0.
    void compare(const Path &path, const Lin &row, const string &op, Paths &yes, Paths &no) {
        Path t = path, f = path;
        bool can_be, can_fail;
        if (op == "==" || op == "!=") {
            bool equal = op == "==";
            can_be = equal ? assume_eq(t, row) : assume_ne(t, row);
            can_fail = equal ? assume_ne(f, row) : assume_eq(f, row);
        } else {
            long long strict = op == "<";
            can_be = assume_le(t, combine(row, number(strict), 1));
            can_fail = assume_le(f, combine(number(1 - strict), row, -1));
        }
        if (can_be) yes.push_back(t);
        if (can_fail) no.push_back(f);
    }
    Paths where(const Paths &paths, const Expression *e, Phase phase) {
        Paths yes, no;
        for (auto &path : paths) branch(e, phase, path, yes, no);
        return yes;
    }
    // Where some condition of the item does not hold.
    Paths outside(const Paths &paths, const Item &item) {
        Paths inside = paths, out;
        for (auto condition : item.conditions) {
            Paths yes;
            for (auto &path : inside) branch(condition, AFTER, path, yes, out);
            inside = yes;
        }
        return out;
    }
    Paths satisfying(const Paths &paths, const Item &item) {
        Paths inside = paths;
        for (auto condition : item.conditions) inside = where(inside, condition, AFTER);
        Paths out = outside(paths, item), then = where(inside, item.then, AFTER);
        out.insert(out.end(), then.begin(), then.end());
        return out;
    }

    // ----- Answers -----

    string shown(const Atom &atom, long long value) const {
        if (atom.kind == REFERENCE) return value ? "not null" : "null";
        if (atom.kind == TEXT) {
            for (auto &literal : literals) if (literal.second == value) return "\"" + literal.first + "\"";
            return value ? "another string" : "null";
        }
        for (auto &flow : program.flows)
            if (flow.name == atom.flow && value >= 0 && value < (long long)flow.states.size()) return flow.states[value].name;
        return to_string(value);
    }
    // An input on the path, or why there may be none. `from` is the path where the question starts.
    Witness witness(const Path &path, const Path &from, bool for_conflict) {
        std::set<int> about;
        for (size_t i = from.le.size(); i < path.le.size(); ++i) for (int id : atoms_in(path.le[i])) about.insert(id);
        for (size_t i = from.ne.size(); i < path.ne.size(); ++i) for (int id : atoms_in(path.ne[i])) about.insert(id);
        auto answer = solution(path, about);
        Witness result;
        if (answer.answer == IMPOSSIBLE) return result;
        result.reason = path.vague;
        for (int id : answer.used) {
            auto &atom = atoms[id];
            if (result.reason.empty()) result.reason = atom.tag;
            if (result.reason.empty() && for_conflict && atom.loose) result.reason = changing(atom.text);
        }
        if (result.reason.empty() && answer.answer == UNSURE) result.reason = "the condition is too complex";
        result.found = result.reason.empty() ? Witness::DEFINITE : Witness::UNDECIDED;
        for (int id : answer.used) {
            auto &atom = atoms[id];
            if (atom.text.empty() || atom.kind == REAL || atom.text == "this") continue;
            auto value = answer.model.find(id);
            bool before = atom.before || (!atom.loose && !atom.output && ids.count(key_of(atom.text, AFTER)));
            result.values.push_back({before ? "old(" + atom.text + ")" : atom.text, shown(atom, value == answer.model.end() ? 0 : value->second)});
        }
        return result;
    }
    static string changing(const string &text) { return "the call may change '" + text + "'"; }
    static void keep_best(Witness &best, const Witness &other) { if (other.found > best.found) best = other; }

    // ----- Conflicts -----

    // Conditions without outputs that hold when some outputs satisfy the rest.
    struct Limits { vector<Lin> le, ne; bool exact = true; };
    bool has_output(const Lin &row) const {
        for (auto &term : row.terms) if (atoms[term.first].output) return true;
        return false;
    }
    void eliminate(vector<Lin> rows, vector<Lin> different, vector<Limits> &out) {
        for (size_t i = 0; i < different.size(); ++i) {
            if (!has_output(different[i])) continue;
            Lin row = different[i];
            different.erase(different.begin() + i);
            auto below = rows, above = rows;
            below.push_back(combine(row, number(1), 1));
            above.push_back(combine(number(1), row, -1));
            eliminate(below, different, out);
            return eliminate(above, different, out);
        }
        std::set<int> known;
        for (size_t i = 0; i < rows.size(); ++i)
            for (int id : atoms_in(rows[i]))
                if (atoms[id].output && known.insert(id).second) rows.insert(rows.end(), atoms[id].facts.begin(), atoms[id].facts.end());
        Limits limits;
        limits.ne = different;
        while (true) {
            map<int, pair<long long, long long>> signs;
            for (auto &row : rows)
                for (auto &term : row.terms)
                    if (atoms[term.first].output) (term.second > 0 ? signs[term.first].first : signs[term.first].second)++;
            if (signs.empty()) break;
            int best = signs.begin()->first;
            for (auto &sign : signs)
                if (sign.second.first * sign.second.second < signs.at(best).first * signs.at(best).second) best = sign.first;
            std::set<Lin> next;
            for (auto &a : rows) {
                if (!a.terms.count(best)) { next.insert(a); continue; }
                for (auto &b : rows) {
                    if (!b.terms.count(best)) continue;
                    long long p = a.terms.at(best), n = b.terms.at(best);
                    if (p < 0 || n > 0) continue;
                    if (p > 1 && n < -1) limits.exact = false; // there may only be a fraction in between
                    next.insert(combine(scaled(a, -n), b, p));
                }
            }
            if (next.size() > 400 || ++solves > kMostSolves) throw TooComplex();
            rows.assign(next.begin(), next.end());
        }
        for (auto &row : rows) {
            if (!row.is_constant()) limits.le.push_back(row);
            else if (row.constant > 0) return; // no outputs at all
        }
        if (out.size() > 200) throw TooComplex();
        out.push_back(limits);
    }

    // Some outputs satisfy the items when one of these holds.
    vector<Limits> limits_of(const Path &region, const vector<const Item *> &active, const vector<const Clause *> &invariants) {
        Paths satisfied{region};
        std::set<string> outputs;
        for (auto item : active) {
            satisfied = satisfying(satisfied, *item);
            auto more = outputs_of(*item);
            outputs.insert(more.begin(), more.end());
        }
        for (auto invariant : invariants)
            if (reads_output(invariant->exp, AFTER, &outputs)) satisfied = where(satisfied, invariant->exp, AFTER);
        vector<Limits> limits;
        for (auto &path : satisfied)
            eliminate(vector<Lin>(path.le.begin() + region.le.size(), path.le.end()),
                      vector<Lin>(path.ne.begin() + region.ne.size(), path.ne.end()), limits);
        return limits;
    }
    // A clause without conditions can restrict the input by itself, as in
    // `old(this.state) == A && this.state == B`. So does one that only
    // mentions the input. The rest is about the inputs that are left.
    Paths accepted(const Paths &inputs, const Item &item) {
        if (!item.conditions.empty() && !outputs_of(item).empty()) return inputs;
        Paths out;
        for (auto &input : inputs) {
            auto limits = limits_of(input, {&item}, {});
            bool open = false;
            for (auto &limit : limits) open = open || (limit.le.empty() && limit.ne.empty());
            if (open) { out.push_back(input); continue; }
            for (auto &limit : limits) {
                Path path = input;
                bool possible = true;
                for (auto &row : limit.le) possible = possible && assume_le(path, row);
                for (auto &row : limit.ne) possible = possible && assume_ne(path, row);
                if (possible) out.push_back(path);
            }
        }
        if (out.size() > 200) throw TooComplex();
        return out;
    }

    // An input in `region` for which no outputs satisfy the items.
    Witness conflict(const Path &region, const Path &start, const vector<const Item *> &active, const vector<const Clause *> &invariants) {
        auto limits = limits_of(region, active, invariants);
        Paths failing{region};
        bool exact = true;
        for (auto &limit : limits) {
            exact = exact && limit.exact;
            Paths next;
            for (auto &path : failing) {
                Path rest = path;
                bool open = true;
                for (auto &row : limit.le) {
                    Path broken = rest;
                    if (open && assume_le(broken, combine(number(1), row, -1))) next.push_back(broken);
                    open = open && assume_le(rest, row);
                }
                for (auto &row : limit.ne) {
                    Path broken = rest;
                    if (open && assume_eq(broken, row)) next.push_back(broken);
                    open = open && assume_ne(rest, row);
                }
            }
            failing = next;
        }
        Witness best;
        for (auto &path : failing) keep_best(best, witness(path, start, true));
        if (best.found == Witness::NONE && !exact) { best.found = Witness::UNDECIDED; best.reason = "the condition is too complex"; }
        return best;
    }

    // Where the conditions on the input hold. Those on outputs are left to satisfying().
    Paths where_it_applies(Paths paths, const Item &item) {
        for (auto condition : item.conditions) if (!reads_output(condition, AFTER)) paths = where(paths, condition, AFTER);
        return paths;
    }

    static string when(const Witness &found) {
        string text;
        for (auto &value : found.values) text += (text.empty() ? " when " : ", ") + value.first + " = " + value.second;
        return text;
    }
    Diagnostic make(const string &severity, const string &code, const Clause &at, const string &message) const {
        Diagnostic d;
        d.severity = severity; d.code = code; d.location = at.location; d.clause = at.text; d.target = contract.target(); d.message = message;
        return d;
    }
    // The clauses in the order they are written. The last one is where the conflict is reported.
    static vector<const Clause *> clauses_of(const vector<const Item *> &active) {
        vector<const Clause *> clauses;
        for (auto item : active) if (clauses.empty() || clauses.back() != item->clause) clauses.push_back(item->clause);
        return clauses;
    }
    static string quoted(const vector<const Clause *> &clauses) {
        string text;
        for (size_t i = 0; i < clauses.size(); ++i) text += (i == 0 ? "'" : i + 1 == clauses.size() ? " and '" : ", '") + clauses[i]->text + "'";
        return text;
    }
    void report_conflict(const vector<const Item *> &active, const Witness &found) {
        auto clauses = clauses_of(active);
        string subject = quoted(clauses) + " of " + contract.target(), together = clauses.size() > 1 ? " hold together" : " hold";
        bool definite = found.found == Witness::DEFINITE;
        auto d = definite ? make("error", "contract.conflict", *clauses.back(), subject + " cannot" + together + when(found))
                          : make("warning", "contract.undecided", *clauses.back(), "cannot decide whether " + subject + " can" + together +
                                 " for every input, because " + found.reason);
        if (definite) d.values = found.values;
        for (size_t i = 0; i + 1 < clauses.size(); ++i) d.related.push_back(clauses[i]->location);
        (definite ? errors : warnings).push_back(d);
    }

    void check_conflicts(const Paths &inputs, const vector<const Clause *> &invariants) {
        vector<std::set<string>> outputs;
        for (auto &item : items) outputs.push_back(outputs_of(item));
        bool found = false;
        vector<const Item *> undecided;
        Witness why;
        std::set<vector<const Clause *>> reported;
        auto examine = [&](const vector<const Item *> &active, const Paths &regions, const Paths &starts) {
            bool inherited = true, cases = false;
            for (auto item : active) { inherited = inherited && item->clause->inherited; cases = cases || !item->conditions.empty(); }
            if (inherited) return Witness();
            Witness best;
            for (auto &region : regions)
                // Every region grew out of the inputs, so its first rows are theirs.
                keep_best(best, conflict(region, starts[0], active, invariants));
            if (best.found == Witness::DEFINITE) {
                found = true;
                if (reported.insert(clauses_of(active)).second) report_conflict(active, best);
            }
            if (best.found == Witness::UNDECIDED && cases && undecided.empty()) { undecided = active; why = best; }
            return best;
        };
        vector<bool> broken(items.size());
        for (auto &input : inputs) {
            for (size_t i = 0; i < items.size(); ++i) {
                auto regions = where_it_applies({input}, items[i]);
                if (regions.empty()) continue;
                if (examine({&items[i]}, regions, {input}).found == Witness::DEFINITE) { broken[i] = true; continue; }
                for (size_t j = 0; j < i; ++j) {
                    bool shared = false;
                    for (auto &output : outputs[i]) shared = shared || outputs[j].count(output);
                    if (!shared || broken[j]) continue;
                    examine({&items[j], &items[i]}, where_it_applies(regions, items[j]), {input});
                }
            }
        }
        // Three or more clauses may only be impossible together.
        if (!found && items.size() > 2) {
            vector<const Item *> all;
            for (auto &item : items) all.push_back(&item);
            // Often they can hold together whatever the conditions are.
            auto always = items;
            vector<const Item *> strict;
            for (auto &item : always) { item.conditions.clear(); strict.push_back(&item); }
            for (auto &input : inputs) {
                if (conflict(input, input, strict, invariants).found == Witness::NONE) continue;
                Paths regions{input};
                for (auto &item : items) {
                    Item known = item;
                    known.conditions.clear();
                    for (auto condition : item.conditions) if (!reads_output(condition, AFTER)) known.conditions.push_back(condition);
                    if (known.conditions.empty()) continue;
                    auto more = outside(regions, known);
                    regions = where_it_applies(regions, known);
                    regions.insert(regions.end(), more.begin(), more.end());
                }
                for (auto &region : regions) {
                    auto best = conflict(region, input, all, invariants);
                    if (best.found != Witness::DEFINITE) {
                        if (best.found == Witness::UNDECIDED && undecided.empty()) examine(all, {region}, {input});
                        continue;
                    }
                    auto needed = all; // leave out those that have nothing to do with it
                    for (size_t i = 0; i < needed.size();) {
                        auto fewer = needed;
                        fewer.erase(fewer.begin() + i);
                        auto still = conflict(region, input, fewer, invariants);
                        if (still.found == Witness::DEFINITE) { needed = fewer; best = still; } else ++i;
                    }
                    examine(needed, {region}, {input});
                    return;
                }
            }
        }
        if (!found && !undecided.empty()) report_conflict(undecided, why);
    }

    // ----- Gaps -----

    // Clauses with conditions that give the same target different values are
    // the cases of a decision, which should cover every input.
    void check_gaps(const Paths &inputs, const vector<const Clause *> &invariants) {
        struct Table { const Item *first; std::set<string> conditions, values; bool own = false; };
        map<string, Table> tables;
        std::set<string> settled; // given by a clause without conditions
        for (auto &item : items) {
            string target, value;
            if (!decides(item.then, target, value)) continue;
            if (item.conditions.empty()) { settled.insert(target); continue; }
            auto &table = tables.insert({target, {&item, {}, {}, false}}).first->second;
            string conditions;
            for (auto condition : item.conditions) conditions += text_of(condition) + "\n";
            table.conditions.insert(conditions);
            table.values.insert(value);
            table.own = table.own || !item.clause->inherited;
        }
        for (auto &entry : tables) {
            auto &table = entry.second;
            if (table.conditions.size() < 2 || table.values.size() < 2 || settled.count(entry.first) || !table.own) continue;
            Witness found;
            try {
                found = find_gap(entry.first, inputs, invariants);
            } catch (const TooComplex &) {
                found.found = Witness::UNDECIDED;
                found.reason = "the contract is too complex";
            }
            if (found.found == Witness::NONE) continue;
            bool definite = found.found == Witness::DEFINITE;
            string cases = "the cases of " + contract.target();
            auto d = make("warning", definite ? "contract.incomplete" : "contract.undecided", *table.first->clause,
                          definite ? cases + " do not decide '" + entry.first + "'" + when(found)
                                   : "cannot decide whether " + cases + " decide '" + entry.first + "' for every input, because " + found.reason);
            d.clause.clear(); // it is about all of them
            if (definite) d.values = found.values;
            warnings.push_back(d);
        }
    }
    Witness find_gap(const string &target, const Paths &inputs, const vector<const Clause *> &invariants) {
        vector<const Item *> cases;
        std::set<string> read; // outputs in the conditions
        for (auto &item : items) {
            auto outputs = outputs_of({{}, item.then, item.clause});
            if (item.conditions.empty() || !(outputs.empty() || outputs.count(target))) continue;
            cases.push_back(&item);
            for (auto condition : item.conditions) {
                auto more = outputs_of({{}, condition, item.clause});
                read.insert(more.begin(), more.end());
            }
        }
        Witness best;
        for (auto &input : inputs) {
            Paths left{input};
            for (auto &item : items)
                if (item.conditions.empty() && reads_output(item.then, AFTER, &read)) left = where(left, item.then, AFTER);
            for (auto invariant : invariants)
                if (reads_output(invariant->exp, AFTER, &read)) left = where(left, invariant->exp, AFTER);
            for (auto item : cases) left = outside(left, *item);
            // Look first for an input where the call changes nothing that the
            // contract does not mention.
            bool changed = false;
            string what;
            for (auto path : left) {
                bool same = true;
                string first;
                for (auto &id : map<string, int>(ids)) {
                    auto &atom = atoms[id.second];
                    auto use = uses.find(atom.text);
                    if (id.first != key_of(atom.text, AFTER) || use == uses.end() || changes(use->second)) continue;
                    auto before = ids.find(key_of(atom.text, BEFORE));
                    if (before == ids.end()) continue;
                    if (same && !assume_eq(path, combine(linear::atom(id.second), linear::atom(before->second), -1))) {
                        same = false;
                        first = atom.text;
                    }
                }
                if (same) keep_best(best, witness(path, input, false));
                else { changed = true; what = first; }
            }
            if (changed && best.found == Witness::NONE) { best.found = Witness::UNDECIDED; best.reason = changing(what); }
        }
        return best;
    }

public:
    CaseChecker(const Program &program, const Contract &contract, vector<Diagnostic> &errors, vector<Diagnostic> &warnings)
        : program(program), contract(contract), errors(errors), warnings(warnings) {}

    void run() {
        for (auto &clause : contract.ensures) split(clause.exp, {}, clause);
        bool cases = false;
        for (auto &item : items) cases = cases || !item.conditions.empty();
        if (items.size() < 2 && !cases) return;
        size_t known = errors.size();
        try {
            collect_uses();
            Paths inputs{{}};
            vector<const Clause *> invariants; // those that the call has to restore
            if (!contract.is_constructor)
                for (auto &clause : contract.invariants) inputs = where(inputs, clause.exp, BEFORE);
            for (auto &clause : contract.requires_) inputs = where(inputs, clause.exp, BEFORE);
            for (auto &clause : contract.invariants) {
                if (reads_output(clause.exp, AFTER)) invariants.push_back(&clause);
                else inputs = where(inputs, clause.exp, AFTER);
            }
            for (auto &item : items) inputs = accepted(inputs, item);
            check_gaps(inputs, invariants);
            solves = 0;
            check_conflicts(inputs, invariants);
        } catch (const TooComplex &) {
            if (!cases || errors.size() > known) return;
            warnings.push_back(make("warning", "contract.undecided", contract.ensures[0], "cannot decide whether the clauses of " + contract.target() +
                                    " can hold together for every input, because the contract is too complex"));
            warnings.back().clause.clear();
        }
    }
};

} // namespace

vector<Diagnostic> Parser::check_case_specs() {
    vector<Diagnostic> errors;
    Program program{_specs, _flows, _functions};
    map<string, const SpecDef *> types, traits;
    for (auto &spec : _specs) {
        if (spec.kind == SpecDef::TYPE) types.insert({spec.name, &spec});
        if (spec.kind == SpecDef::TRAIT) traits.insert({spec.name, &spec});
    }
    for (auto &spec : _specs) {
        if (spec.kind == SpecDef::STEREOTYPE) continue;
        vector<const SpecMethod *> methods;
        if (spec.constructor.signature) methods.push_back(&spec.constructor);
        for (auto &method : spec.methods) methods.push_back(&method);
        for (auto method : methods) {
            if (method->ensures.empty()) continue;
            Contract contract;
            contract.spec = &spec;
            contract.method = method;
            contract.is_constructor = method == &spec.constructor;
            if (spec.kind != SpecDef::FUNCTION) contract.self = spec.name;
            auto &params = method->signature->params;
            // `declared` is the method of the trait, whose parameters may have other names.
            auto add = [&](const SpecDef &from, const SpecMethod &declared, bool inherited) {
                auto before = clause_scope(ContractSt::REQUIRES, from, declared), after = clause_scope(ContractSt::ENSURES, from, declared);
                for (size_t i = 0; i < params.size() && i < declared.signature->params.size(); ++i)
                    for (auto scope : {&before, &after}) scope->names[declared.signature->params[i]->getId()] = params[i]->getId();
                for (auto &clause : declared.requires_) contract.requires_.push_back({parse_clause(clause, before), clause.text, clause.location, inherited});
                for (auto &clause : declared.ensures) contract.ensures.push_back({parse_clause(clause, after), clause.text, clause.location, inherited});
                for (auto statement : after.olds) {
                    auto variable = static_cast<InitializedDeclVar *>(static_cast<DeclVarSt *>(statement)->getDecl());
                    contract.olds[variable->getId()] = variable->getInit();
                }
            };
            auto trait = spec.kind == SpecDef::IMPL ? traits.find(spec.trait) : traits.end();
            if (trait != traits.end())
                for (auto &declared : trait->second->methods) if (declared.signature->name == method->signature->name) add(*trait->second, declared, true);
            add(spec, *method, false);
            auto type = types.find(spec.name);
            if ((spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL) && type != types.end()) {
                ClauseScope scope;
                scope.kind = ContractSt::INVARIANT;
                scope.has_this = true;
                scope.self = spec.name;
                for (auto &clause : type->second->invariants) contract.invariants.push_back({parse_clause(clause, scope), clause.text, clause.location, false});
            }
            for (auto param : params) {
                auto info = param->getTypeInfo();
                info.base_type = param->getType(); info.is_nullable = param->isNullable();
                if (info.type_name.empty()) info.type_name = param->getStructName();
                contract.variables[param->getId()] = info;
            }
            auto result = method->signature->ret_type_info;
            result.base_type = method->signature->ret_type; result.is_nullable = method->signature->is_ret_nullable;
            if (result.type_name.empty()) result.type_name = method->signature->ret_type_name;
            contract.variables["result$"] = result;
            CaseChecker(program, contract, errors, _warnings).run();
        }
    }
    return errors;
}
