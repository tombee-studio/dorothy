/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/relation.hpp"

#include <algorithm>
#include <climits>

#include "../include/parser.hpp"

string Multiplicity::text() const {
    if (unbounded) return to_string(low) + "..*";
    return low == high ? to_string(low) : to_string(low) + ".." + to_string(high);
}

string Relation::text() const { return left.type + " " + left.count.text() + " -> " + right.count.text() + " " + right.type; }

// ===== Parsing =====

// spec relation Name { A 1 -> 0..* B by B.a; invariant unique A.key in C.list; }
void Parser::parse_relation(const vector<Token> &tokens) {
    Token start = tokens[_pos];
    require_spec_file(start);
    auto at = [&](char symbol) { return tokens[_pos].type == (Token::Type)symbol; };
    auto expect = [&](Token::Type type, const string &what) {
        if (tokens[_pos].type != type) throw ParseError("expected " + what, tokens[_pos]);
        return tokens[_pos++];
    };
    auto property = [&]() {
        PropertyRef ref;
        ref.location = tokens[_pos].location();
        ref.type = expect(Token::TK_ID, "'Type.property'").id;
        expect((Token::Type)'.', "'.' and the name of a property");
        ref.name = expect(Token::TK_ID, "the name of a property").id;
        return ref;
    };
    auto multiplicity = [&]() {
        Multiplicity count;
        count.low = count.high = expect(Token::TK_INT, "a multiplicity such as '1', '0..1' or '0..*'").int_val;
        if (at('.')) expect(Token::TK_RANGE, "'..'");
        if (tokens[_pos].type != Token::TK_RANGE) return count;
        _pos++;
        if (at('*')) {
            _pos++;
            count.unbounded = true;
        } else {
            count.high = expect(Token::TK_INT, "a number or '*' after '..'").int_val;
        }
        return count;
    };
    _pos += 2;
    Token name = expect(Token::TK_ID, "relation name");
    RelationDef def;
    def.name = name.id;
    def.location = start.location();
    for (auto &other : _relations)
        if (other.name == name.id)
            throw ParseError("error[spec.duplicate]: '" + name.id + "' already has a spec at " + other.location, start);
    if (!_defined_types.insert(name.id).second) throw ParseError("redefinition of type '" + name.id + "'", name);
    expect((Token::Type)'{', "'{'");
    while (!at('}')) {
        Token first = tokens[_pos];
        if (at_word(tokens, "invariant") && tokens[_pos + 1].type == Token::TK_ID) {
            _pos++;
            if (!at_word(tokens, "unique")) throw ParseError("expected 'unique'; a relation has no other invariant", tokens[_pos]);
            _pos++;
            UniqueDef unique;
            unique.location = first.location();
            unique.key = property();
            if (at_word(tokens, "in")) {
                _pos++;
                unique.set = property();
            }
            def.uniques.push_back(unique);
        } else {
            Relation relation;
            relation.location = first.location();
            relation.left.type = expect(Token::TK_ID, "a relation 'A 1 -> 0..* B;' or 'invariant unique Type.property;'").id;
            relation.left.location = first.location();
            relation.left.count = multiplicity();
            expect(Token::TK_ARROW, "'->'");
            relation.right.count = multiplicity();
            relation.right.location = tokens[_pos].location();
            relation.right.type = expect(Token::TK_ID, "the name of a type").id;
            if (at_word(tokens, "by")) {
                do {
                    _pos++;
                    Token owner = tokens[_pos];
                    auto ref = property();
                    const string &left = relation.left.type, &right = relation.right.type;
                    if (ref.type != left && ref.type != right)
                        throw ParseError("expected a property of " + left + (left == right ? "" : " or " + right), owner);
                    for (auto &other : relation.by)
                        if (ref == other || relation.by.size() == 2 || (left != right && ref.type == other.type))
                            throw ParseError("expected at most one property for each end of the relation", owner);
                    relation.by.push_back(ref);
                } while (at(','));
            }
            def.relations.push_back(relation);
        }
        expect((Token::Type)';', "';'");
    }
    if (def.relations.empty() && def.uniques.empty()) throw ParseError("'" + def.name + "' has no relation", name);
    _pos++;
    _relations.push_back(def);
}

// ===== The contracts =====

namespace {

// The properties of a type, including those its stereotype requires.
typedef map<string, map<string, const SpecField *>> Fields;

struct Design {
    map<string, const SpecDef *> types;
    Fields fields;
    SpecFieldTypes field_types;

    explicit Design(const vector<SpecDef> &specs) {
        map<string, const SpecDef *> stereotypes;
        for (auto &spec : specs) {
            if (spec.kind == SpecDef::TYPE) types.insert({spec.name, &spec});
            if (spec.kind == SpecDef::STEREOTYPE) stereotypes.insert({spec.name, &spec});
        }
        for (auto &entry : types) {
            auto add = [&](const SpecDef *spec) {
                for (auto &field : spec->fields)
                    if (fields[entry.first].insert({field.name, &field}).second) field_types[entry.first][field.name] = field.type;
            };
            add(entry.second);
            auto role = stereotypes.find(entry.second->stereotype.name);
            if (role != stereotypes.end()) add(role->second);
        }
    }
    const SpecField *find(const PropertyRef &ref) const {
        auto type = fields.find(ref.type);
        if (type == fields.end()) return nullptr;
        auto field = type->second.find(ref.name);
        return field == type->second.end() ? nullptr : field->second;
    }
};

// The property of a type that holds its references to another type.
struct Link {
    string owner;
    const SpecField *field = nullptr;

    bool array() const { return field->type.is_array(); }
    string text() const { return owner + "." + field->name; }
};

string target_of(const TypeInfo &type) {
    if (!type.is_array()) return type.type_name;
    auto element = type.get_element_type();
    return element.is_array() ? "" : element.type_name;
}

// What a contract says about the number of references in one property: the
// length of an array, or 0 for null and 1 for an object.
struct Slot {
    string path; // as it is written in the contract, or "" for none
    bool array;
};

struct Value {
    bool known = false;
    long number = 0;
    bool reference = false; // null is 0, and any object is 1
};

// A condition that is not made of `&&`, `||` and `!`. `old`: it has the values
// from before the call.
struct Condition {
    const Expression *exp;
    bool negated, old;
};
typedef vector<Condition> Outcome; // all of them hold
const size_t kMaxOutcomes = 64, kMaxConstants = 6;

enum Compare { EQ, NE, LT, LE, GT, GE };

bool comparison(const Expression *exp, Compare &op, const Expression *&left, const Expression *&right) {
    auto take = [&](auto compare, Compare found) {
        if (!compare) return false;
        op = found; left = compare->getLeft(); right = compare->getRight();
        return true;
    };
    return take(dynamic_cast<const EQExp *>(exp), EQ) || take(dynamic_cast<const NEExp *>(exp), NE) ||
           take(dynamic_cast<const LTExp *>(exp), LT) || take(dynamic_cast<const LEExp *>(exp), LE) ||
           take(dynamic_cast<const GTExp *>(exp), GT) || take(dynamic_cast<const GEExp *>(exp), GE);
}

Compare opposite(Compare op) {
    switch (op) {
        case EQ: return NE;
        case NE: return EQ;
        case LT: return GE;
        case LE: return GT;
        case GT: return LE;
        default: return LT;
    }
}

Compare swapped(Compare op) { return op == LT ? GT : op == GT ? LT : op == LE ? GE : op == GE ? LE : op; }

bool compare(long a, Compare op, long b) {
    switch (op) {
        case EQ: return a == b;
        case NE: return a != b;
        case LT: return a < b;
        case LE: return a <= b;
        case GT: return a > b;
        default: return a >= b;
    }
}

// The numbers that a value other than the slot can still have.
struct Range {
    long low = LONG_MIN, high = LONG_MAX;
    std::set<long> excluded;

    bool narrow(Compare op, long n) { // false when nothing is left
        if (op == EQ || op == GE) low = std::max(low, n);
        if (op == EQ || op == LE) high = std::min(high, n);
        if (op == GT) low = std::max(low, n + 1);
        if (op == LT) high = std::min(high, n - 1);
        if (op == NE) excluded.insert(n);
        while (low <= high && excluded.count(low)) low++;
        while (low <= high && excluded.count(high)) high--;
        return low <= high;
    }
};

class ContractReader {
    const Design &design;
    const FlowOperation &operation;

    string self() const { return operation.type ? operation.type->name : ""; }

    // Adds the ways in which `exp` can hold. Returns false when there are too many.
    static bool split(const Expression *exp, bool negated, bool old, vector<Outcome> &out) {
        auto logical = dynamic_cast<const LogicalExp *>(exp);
        if (!logical) {
            out.push_back({{exp, negated, old}});
            return true;
        }
        if (logical->getOp() == LogicalExp::NOT) return split(logical->getLeft(), !negated, old, out);
        vector<Outcome> left, right;
        if (!split(logical->getLeft(), negated, old, left) || !split(logical->getRight(), negated, old, right)) return false;
        if ((logical->getOp() == LogicalExp::OR) != negated) {
            out = left;
            out.insert(out.end(), right.begin(), right.end());
        } else {
            out = both(left, right);
        }
        return out.size() <= kMaxOutcomes;
    }
    static vector<Outcome> both(const vector<Outcome> &a, const vector<Outcome> &b) {
        vector<Outcome> out;
        for (auto &x : a)
            for (auto &y : b) {
                out.push_back(x);
                out.back().insert(out.back().end(), y.begin(), y.end());
            }
        return out;
    }
    static bool add(const vector<Expression *> &clauses, bool old, vector<Outcome> &outcomes) {
        for (auto clause : clauses) {
            vector<Outcome> next;
            if (!split(clause, false, old, next)) return false;
            outcomes = both(outcomes, next);
            if (outcomes.size() > kMaxOutcomes) return false;
        }
        return true;
    }

public:
    ContractReader(const Design &design, const FlowOperation &operation) : design(design), operation(operation) {}

    // Every outcome that the contract describes, or none when there are too many.
    vector<Outcome> outcomes() const {
        vector<Outcome> result{{}};
        if (!add(operation.requires_, true, result) || !add(operation.ensures, false, result)) return {};
        return result;
    }
    vector<Outcome> invariants() const {
        vector<Outcome> result{{}};
        return add(operation.invariants, false, result) ? result : vector<Outcome>{{}};
    }

    TypeInfo type_of(const Expression *exp) const {
        return clause_type_of(exp, self(), design.field_types, [&](const string &name) { return operation.type_of(name); });
    }
    TypeInfo type_of(const string &name) const {
        if (name != "this") return operation.type_of(name);
        TypeInfo type;
        type.type_name = self();
        return type;
    }

    // Something with a value of its own, before or after the call.
    string key_of(const Expression *exp, bool old) const {
        if (auto variable = dynamic_cast<const Variable *>(exp)) {
            auto saved = operation.olds.find(variable->getVarName());
            if (saved != operation.olds.end()) return key_of(saved->second, true);
        }
        string path = path_of(exp);
        return path + (old && path.find('.') != string::npos ? " before" : "");
    }

    Value eval(const Expression *exp, bool old, const Slot &slot, long before, long after) const {
        auto of = [&](const Expression *e) { return eval(e, old, slot, before, after); };
        auto current = [&](bool reference) {
            long number = old ? before : after;
            return number < 0 ? Value() : Value{true, number, reference};
        };
        if (auto number = dynamic_cast<const IntExp *>(exp)) return {true, number->getValue(), false};
        if (dynamic_cast<const NullExp *>(exp)) return {true, 0, true};
        if (dynamic_cast<const ThisExpr *>(exp)) return {true, 1, true};
        if (!slot.path.empty() && !slot.array && path_of(exp) == slot.path) return current(true);
        if (auto variable = dynamic_cast<const Variable *>(exp)) {
            auto saved = operation.olds.find(variable->getVarName());
            if (saved != operation.olds.end()) return eval(saved->second, true, slot, before, after);
        }
        if (!slot.path.empty() && slot.array) { // `length` is the only thing that an array tells
            auto member = dynamic_cast<const MemberAccess *>(exp);
            auto call = dynamic_cast<const CallMethodExp *>(exp);
            if (path_of(member ? member->getObject() : call ? call->getObject() : nullptr) == slot.path) return current(false);
        }
        auto arithmetic = [&](const Expression *left, const Expression *right, long sign) {
            auto a = of(left), b = of(right);
            return a.known && b.known && !a.reference && !b.reference ? Value{true, a.number + sign * b.number, false} : Value();
        };
        if (auto sum = dynamic_cast<const AddExp *>(exp)) return arithmetic(sum->getLeft(), sum->getRight(), 1);
        if (auto sum = dynamic_cast<const SubExp *>(exp)) return arithmetic(sum->getLeft(), sum->getRight(), -1);
        auto type = type_of(exp);
        if (design.types.count(type.type_name) && !type.is_nullable) return {true, 1, true};
        return {};
    }

    // False when the outcome cannot have this number of references. What it
    // does not decide is possible.
    bool possible(const Outcome &outcome, const Slot &slot, long before, long after) const {
        map<string, Range> others;
        for (auto &condition : outcome) {
            Compare op = NE;
            const Expression *left = condition.exp, *right = nullptr;
            comparison(condition.exp, op, left, right);
            if (condition.negated) op = opposite(op);
            auto a = eval(left, condition.old, slot, before, after);
            auto b = right ? eval(right, condition.old, slot, before, after) : Value{true, 0, false};
            if (a.known && b.known) {
                bool objects = a.reference && b.reference && a.number && b.number; // they may be the same
                if (!objects && !compare(a.number, op, b.number)) return false;
                continue;
            }
            if (!a.known && !b.known) continue;
            if (!a.known) {
                std::swap(a, b);
                std::swap(left, right);
                op = swapped(op);
            }
            if (a.reference && a.number) continue;
            string key = key_of(right ? right : left, condition.old);
            if (!key.empty() && !others[key].narrow(swapped(op), a.number)) return false;
        }
        return true;
    }

    // The places in `ensures` that hold the property.
    std::set<string> paths_to(const Link &link) const {
        std::set<string> paths;
        for (auto clause : operation.ensures)
            operation.walk(clause, false, [&](const Expression *exp, bool old) {
                auto member = dynamic_cast<const MemberAccess *>(exp);
                if (old || !member || member->getMember() != link.field->name || path_of(exp).empty()) return;
                if (type_of(member->getObject()).type_name == link.owner) paths.insert(path_of(exp));
            });
        return paths;
    }

    // The numbers that conditions compare the slot with.
    std::set<long> constants(const Slot &slot, const vector<Expression *> &clauses) const {
        std::set<long> numbers;
        for (auto clause : clauses) {
            bool mentioned = false;
            std::set<long> found;
            operation.walk(clause, false, [&](const Expression *exp, bool) {
                mentioned = mentioned || path_of(exp) == slot.path;
                if (auto number = dynamic_cast<const IntExp *>(exp)) found.insert(number->getValue());
            });
            if (mentioned) numbers.insert(found.begin(), found.end());
        }
        return numbers;
    }

    // `requires` may limit the slot through something else, such as another
    // property or a method.
    bool requires_more(const Slot &slot) const {
        bool more = false;
        for (auto clause : operation.requires_)
            operation.walk(clause, true, [&](const Expression *exp, bool) {
                bool call = dynamic_cast<const CallMethodExp *>(exp) || dynamic_cast<const CallFuncExp *>(exp);
                bool member = dynamic_cast<const MemberAccess *>(exp) != nullptr;
                string path = path_of(exp);
                more = more || call || (member && path != slot.path && path != slot.path + ".length");
            });
        return more;
    }
};

// ===== Checks =====

class RelationChecker {
    const vector<RelationDef> &defs;
    const vector<FlowOperation> &operations;
    Design design;
    vector<Diagnostic> &errors, &warnings;
    const RelationDef *def = nullptr; // being checked
    std::set<string> unproved_keys;   // reported for `invariant unique`

    void report(bool violation, const string &location, const string &code, const string &message, const string &related = "") {
        Diagnostic d;
        d.severity = violation ? "error" : "warning";
        d.location = location; d.code = code; d.target = def->name; d.message = message;
        if (!related.empty()) d.related.push_back(related);
        (violation ? errors : warnings).push_back(d);
    }
    string named(const Relation &relation) const { return "'" + relation.text() + "' of " + def->name + " at " + relation.location; }
    // About the property of a type, for a relation.
    void error(const Link &link, const Relation &relation, const string &code, const string &message) {
        report(true, link.field->location, code, link.text() + " " + message + " " + named(relation), relation.location);
    }
    void unproved(const string &location, const Relation &relation, const string &message) {
        report(false, location, "relation.unproved", message + " (" + named(relation) + ")", relation.location);
    }

    // ----- The relations by themselves -----

    bool check_type(const string &type, const string &location) {
        if (design.types.count(type)) return true;
        bool is_struct = g_struct_defs.count(type) > 0;
        auto found = g_class_defs.find(type);
        bool known = is_struct || (found != g_class_defs.end() && !found->second.is_trait);
        report(true, location, "relation.unknown", "'" + type + "' " +
               (known ? "has no spec; write 'spec " + string(is_struct ? "struct " : "class ") + type + "'" : "is not a class or struct"));
        return false;
    }

    bool check_end(const RelationEnd &end, const Relation &relation) {
        bool good = check_type(end.type, end.location);
        auto &count = end.count;
        if (!count.unbounded && (count.high < count.low || count.high == 0)) {
            string text = to_string(count.low) + ".." + to_string(count.high);
            report(true, relation.location, "relation.bounds", "'" + text + "' of " + end.type + " " +
                   (count.high == 0 ? "allows no object" : "has a lower bound above its upper bound"));
            return false;
        }
        return good;
    }

    // Two relations between the same types are the same one, unless `by` tells
    // them apart.
    static bool same_relation(const Relation &a, const Relation &b) {
        if (std::minmax(a.left.type, a.right.type) != std::minmax(b.left.type, b.right.type)) return false;
        if (a.by.empty() || b.by.empty()) return true;
        for (auto &x : a.by) if (std::find(b.by.begin(), b.by.end(), x) != b.by.end()) return true;
        return false;
    }
    static bool same_counts(const Relation &a, const Relation &b) {
        auto equal = [](const RelationEnd &x, const RelationEnd &y) { return x.type == y.type && x.count == y.count; };
        return (equal(a.left, b.left) && equal(a.right, b.right)) || (equal(a.left, b.right) && equal(a.right, b.left));
    }

    bool check_repeated(const Relation &relation, const vector<const Relation *> &earlier) {
        for (auto other : earlier) {
            if (!same_relation(relation, *other)) continue;
            bool same = same_counts(relation, *other);
            report(true, relation.location, same ? "spec.duplicate" : "relation.conflict", "'" + relation.text() + "' " +
                   (same ? "is already written" : "contradicts '" + other->text() + "'") + " at " + other->location +
                   "; if they are different relations, write 'by Type.property' for both", other->location);
            return false;
        }
        return true;
    }

    // ----- Finding the properties -----

    vector<Link> links_between(const string &owner, const string &target) const {
        vector<Link> links;
        auto fields = design.fields.find(owner);
        if (fields != design.fields.end())
            for (auto &field : fields->second)
                if (target_of(field.second->type) == target) links.push_back({owner, field.second});
        return links;
    }

    static bool many(const RelationEnd &end) { return end.count.unbounded || end.count.high > 1; }

    // `to_left` is a property of the right type, and `to_right` of the left one.
    bool find_links(const Relation &relation, Link &to_left, Link &to_right) {
        const string &left = relation.left.type, &right = relation.right.type;
        vector<Link> links;
        bool good = true;
        for (auto &ref : relation.by) {
            auto field = design.find(ref);
            string target = ref.type == left ? right : left;
            if (!field) {
                report(true, ref.location, "relation.missing", ref.type + " has no property '" + ref.name + "' in its spec for " +
                       named(relation), design.types.at(ref.type)->location);
                good = false;
            } else if (target_of(field->type) != target) {
                report(true, field->location, "relation.type", ref.text() + " is '" + type_text(field->type) + "', which does not refer to " +
                       target + " for " + named(relation), relation.location);
                good = false;
            } else {
                links.push_back({ref.type, field});
            }
        }
        if (!good) return false;
        bool itself = left == right;
        if (relation.by.empty()) {
            links = links_between(left, right);
            auto others = itself ? vector<Link>() : links_between(right, left);
            // With both, a property for one object and an array are the two ends.
            bool two_ends = itself && links.size() == 2 && links[0].array() != links[1].array();
            for (auto list : {&links, &others}) {
                if (list->size() < 2 || two_ends) continue;
                string names;
                for (auto &link : *list) names += (names.empty() ? "" : ", ") + link.text();
                report(true, relation.location, "relation.ambiguous", "several properties can be '" + relation.text() + "' of " + def->name +
                       ": " + names + "; write 'by " + list->front().text() + "'", list->front().field->location);
                return false;
            }
            links.insert(links.end(), others.begin(), others.end());
        }
        if (links.empty()) {
            report(true, relation.location, "relation.missing", "no property of " + left + (itself ? "" : " or " + right) +
                   " holds the references for '" + relation.text() + "' of " + def->name, design.types.at(left)->location);
            return false;
        }
        auto fits = [&](const Link &link, const RelationEnd &end) { return link.array() == many(end); };
        if (!itself) {
            for (auto &link : links) (link.owner == left ? to_right : to_left) = link;
        } else if (links.size() == 1) {
            (!fits(links[0], relation.right) && fits(links[0], relation.left) ? to_left : to_right) = links[0];
        } else {
            bool first_is_right = (fits(links[0], relation.right) && fits(links[1], relation.left)) ||
                                  !(fits(links[0], relation.left) && fits(links[1], relation.right));
            to_right = links[first_is_right ? 0 : 1];
            to_left = links[first_is_right ? 1 : 0];
        }
        return true;
    }

    // ----- The number of references in one property -----

    // The constructor of a type is always an operation, and has its invariants.
    const FlowOperation *constructor_of(const string &type) const {
        for (auto &operation : operations)
            if (operation.is_constructor && operation.type && operation.type->name == type) return &operation;
        return nullptr;
    }

    // Numbers on both sides of everything that the contract compares with.
    static std::set<long> around(const std::set<long> &numbers, long distance) {
        std::set<long> result;
        for (long n : numbers) for (long d = -distance; d <= distance; ++d) if (n + d >= 0) result.insert(n + d);
        return result;
    }
    static std::set<long> bounds(const Multiplicity &count) {
        std::set<long> numbers{0, 1, count.low};
        if (!count.unbounded) numbers.insert(count.high);
        return numbers;
    }

    // Whether the invariants of the type allow this number.
    bool kept(const Link &link, long number) const {
        auto constructor = constructor_of(link.owner);
        if (!constructor) return true;
        ContractReader reader(design, *constructor);
        Slot slot{"this." + link.field->name, link.array()};
        for (auto &outcome : reader.invariants()) if (reader.possible(outcome, slot, number, number)) return true;
        return false;
    }

    // Returns false when the property cannot follow the relation.
    bool check_property(const Link &link, const Relation &relation, const RelationEnd &end) {
        auto &type = link.field->type;
        auto &count = end.count;
        const string needed = "but each " + link.owner + " has " + count.text() + " " + end.type + " in";
        std::set<long> numbers{0, 1};
        if (link.array()) {
            if (!many(end)) return error(link, relation, "relation.count", "is an array, " + needed), false;
            if (type.is_nullable) return error(link, relation, "relation.null", "can be null instead of an empty array, " + needed), false;
            if (type.get_element_type().is_nullable)
                return error(link, relation, "relation.null", "can contain null instead of an object, " + needed), false;
            numbers = bounds(count);
            if (auto constructor = constructor_of(link.owner)) {
                auto compared = ContractReader(design, *constructor).constants({"this." + link.field->name, true}, constructor->invariants);
                numbers.insert(compared.begin(), compared.end());
            }
            numbers = around(numbers, 2);
        } else {
            if (many(end)) return error(link, relation, "relation.count", "holds at most one object, " + needed), false;
            if (!type.is_nullable && count.low == 0) return error(link, relation, "relation.null", "cannot be null, " + needed), false;
            if (link.field->is_weak && count.low > 0)
                return error(link, relation, "relation.null", "is weak and becomes null when the object is destroyed, " + needed), false;
            if (!type.is_nullable) return true;
        }
        std::set<long> lost, extra; // what only the relation or only the type allows
        bool some = false;
        for (long n : numbers) {
            bool can = kept(link, n);
            if (can && !count.allows(n)) extra.insert(n);
            if (!can && count.allows(n)) lost.insert(n);
            some = some || (can && count.allows(n));
        }
        if (!lost.empty())
            return error(link, relation, link.array() ? "relation.count" : "relation.null",
                         (some ? "cannot hold " + to_string(*lost.begin()) + " " + end.type : "never holds the right number") +
                         " because of the invariants of " + link.owner + ", " + needed), false;
        if (extra.empty()) return true;
        if (!link.array()) {
            if (!mentioned_by_invariants(link)) return error(link, relation, "relation.null", "can be null, " + needed), false;
            unproved(link.field->location, relation, "the invariants of " + link.owner + " do not decide whether " + link.text() +
                     " can be null, but each " + link.owner + " has " + count.text() + " " + end.type);
            return true;
        }
        string length = "this." + link.field->name + ".length", clauses;
        if (*extra.begin() < count.low) clauses = "'invariant " + length + " >= " + to_string(count.low) + ";'";
        if (!count.unbounded && *extra.rbegin() > count.high)
            clauses += (clauses.empty() ? "" : " and ") + string("'invariant ") + length + " <= " + to_string(count.high) + ";'";
        unproved(link.field->location, relation, "cannot decide whether " + link.text() + " always has " + count.text() + " " + end.type +
                 "; write " + clauses + " in the spec of " + link.owner);
        return true;
    }

    bool mentioned_by_invariants(const Link &link) const {
        bool found = false;
        if (auto constructor = constructor_of(link.owner))
            for (auto clause : constructor->invariants)
                constructor->walk(clause, false, [&](const Expression *exp, bool) {
                    found = found || path_of(exp) == "this." + link.field->name;
                });
        return found;
    }

    // An operation whose contract says that it leaves the wrong number.
    void check_updates(const Link &link, const Relation &relation, const RelationEnd &end) {
        for (auto &operation : operations) {
            ContractReader reader(design, operation);
            for (auto &path : reader.paths_to(link)) check_update(link, relation, end, operation, reader, {path, link.array()});
        }
    }

    void check_update(const Link &link, const Relation &relation, const RelationEnd &end, const FlowOperation &operation,
                      const ContractReader &reader, const Slot &slot) {
        auto outcomes = reader.outcomes();
        std::set<long> before{0, 1}, after{0, 1};
        if (slot.array) {
            auto clauses = operation.requires_;
            clauses.insert(clauses.end(), operation.ensures.begin(), operation.ensures.end());
            auto compared = reader.constants(slot, clauses);
            // The implementation is still compared with the invariants.
            if (compared.size() > kMaxConstants) return;
            auto numbers = bounds(end.count);
            numbers.insert(compared.begin(), compared.end());
            before = around(numbers, 2);
            after = before;
            for (long n : before) for (long c : compared) after.insert({n + c, n - c});
            after = around(after, 1);
        }
        std::set<long> allowed; // by the invariants
        for (long n : after) if (kept(link, n)) allowed.insert(n);
        if (operation.is_constructor && slot.path.compare(0, 5, "this.") == 0) {
            before = {-1}; // there is nothing yet
        } else {
            for (auto it = before.begin(); it != before.end();)
                it = end.count.allows(*it) && kept(link, *it) ? std::next(it) : before.erase(it);
        }
        bool good = false, bad = false;
        long from = -1, to = -1;
        for (long m : before) {
            bool any = false, fits_invariants = false;
            long wrong = -1;
            for (auto &outcome : outcomes) {
                bool some = false, right = false;
                long first = -1;
                for (long n : after) {
                    if (!reader.possible(outcome, slot, m, n)) continue;
                    any = true;
                    if (!allowed.count(n)) {
                        if (wrong < 0) wrong = n;
                        continue;
                    }
                    some = true;
                    if (end.count.allows(n)) right = true;
                    else if (first < 0) first = n;
                }
                fits_invariants = fits_invariants || some;
                if (some && !right && !bad) { bad = true; from = m; to = first; }
                if (some && right) good = true;
            }
            if (any && !fits_invariants && !bad) { bad = true; from = m; to = wrong; }
        }
        if (!bad) return;
        string change = slot.array ? "have " + to_string(to) + " " + end.type : to ? "refer to an object" : "be null";
        if (slot.array && from >= 0 && from != to) change += " when it had " + to_string(from);
        string text = operation.target() + " lets " + slot.path + " " + change + ", but each " + link.owner + " has " +
                      end.count.text() + " " + end.type + " in " + named(relation);
        // `requires` can rule the bad case out in a way that is not followed.
        bool violation = !good || !reader.requires_more(slot);
        report(violation, operation.location(), violation ? "relation.count" : "relation.unproved",
               violation ? "the contract of " + text : "cannot decide whether the contract of " + text, relation.location);
    }

    // ----- Shared objects -----

    // An operation that makes two different objects refer to the same one.
    void check_shared(const Link &link, const Relation &relation, const RelationEnd &holder) {
        if (link.array()) return;
        for (auto &operation : operations) {
            ContractReader reader(design, operation);
            if (reader.paths_to(link).empty()) continue;
            for (auto &outcome : reader.outcomes()) {
                string pair = shared_in(outcome, link, reader);
                if (pair.empty()) continue;
                report(true, operation.location(), "relation.unique", "the contract of " + operation.target() + " lets " + pair +
                       " refer to the same " + target_of(link.field->type) + ", but it has " + holder.count.text() + " " +
                       holder.type + " in " + named(relation), relation.location);
                break;
            }
        }
    }

    string shared_in(const Outcome &outcome, const Link &link, const ContractReader &reader) const {
        if (!reader.possible(outcome, {"", false}, -1, -1)) return "";
        map<string, string> parents;
        auto root = [&](string name) {
            while (parents.count(name) && parents[name] != name) name = parents[name];
            return name;
        };
        std::set<string> objects; // that are certainly not null
        vector<pair<string, string>> different;
        for (auto &condition : outcome) {
            Compare op;
            const Expression *left, *right;
            if (!comparison(condition.exp, op, left, right)) continue;
            if (condition.negated) op = opposite(op);
            string a = reader.key_of(left, condition.old), b = reader.key_of(right, condition.old);
            if (op == NE) {
                for (auto side : {&left, &right})
                    if (dynamic_cast<const NullExp *>(*side)) objects.insert(side == &left ? b : a);
                if (!a.empty() && !b.empty() && (a + b).find('.') == string::npos) different.push_back({a, b});
            }
            if (op != EQ || a.empty() || b.empty()) continue;
            for (auto side : {&left, &right}) {
                auto value = reader.eval(*side, condition.old, {"", false}, -1, -1);
                if (value.known && value.reference && value.number) objects.insert(side == &left ? a : b);
            }
            parents[root(a)] = root(b);
        }
        for (auto &names : different) {
            if (reader.type_of(names.first).type_name != link.owner || reader.type_of(names.second).type_name != link.owner) continue;
            string a = names.first + "." + link.field->name, b = names.second + "." + link.field->name;
            if (root(a) != root(b)) continue;
            bool object = !link.field->type.is_nullable;
            for (auto &name : objects) object = object || root(name) == root(a);
            if (object) return a + " and " + b;
        }
        return "";
    }

    // No property tells how many objects of `end` there are for one of the
    // other type, only `link` in the other direction does.
    void check_unheld(const Link &link, const Relation &relation, const RelationEnd &end) {
        auto &count = end.count;
        const string target = target_of(link.field->type);
        if (count.unbounded && count.low == 0) return;
        if (design.types.at(target)->is_struct) { // a value is a part of the object that has it
            if (!count.allows(1))
                error(link, relation, "relation.count", "holds a value, which belongs to exactly one " + link.owner + ", but each " + target +
                      " has " + count.text() + " " + end.type + " in");
            return;
        }
        if (count == Multiplicity{0, 1} && unproved_keys.count(link.text())) return;
        string why = count.unbounded ? "" : "several " + link.owner + " can refer to the same " + target;
        if (count.low > 0) why += (why.empty() ? "" : ", and ") + string("some ") + target + " may have no " + link.owner;
        unproved(link.field->location, relation, "cannot decide whether each " + target + " has " + count.text() + " " + end.type +
                 " from " + link.text() + " alone: " + why);
    }

    void check_design(const Relation &relation) {
        Link to_left, to_right;
        if (!find_links(relation, to_left, to_right)) return;
        auto check = [&](const Link &link, const RelationEnd &end, const RelationEnd &holder, bool other) {
            if (!link.field) return;
            if (check_property(link, relation, end) && (many(end) || end.count.low > 0)) check_updates(link, relation, end);
            if (!many(holder)) check_shared(link, relation, holder);
            if (!other) check_unheld(link, relation, holder);
        };
        check(to_right, relation.right, relation.left, to_left.field != nullptr);
        check(to_left, relation.left, relation.right, to_right.field != nullptr);
        if (to_left.field && to_right.field)
            unproved(to_right.field->location, relation, "cannot decide whether " + to_right.text() + " and " + to_left.text() +
                     " always agree");
    }

    // ----- Unique properties -----

    void check_unique(const UniqueDef &unique) {
        const string key = unique.key.text();
        if (!check_type(unique.key.type, unique.key.location)) return;
        auto missing = [&](const PropertyRef &ref) {
            report(true, ref.location, "relation.missing", ref.type + " has no property '" + ref.name + "' in its spec",
                   design.types.at(ref.type)->location);
        };
        auto field = design.find(unique.key);
        if (!field) return missing(unique.key);
        auto &type = field->type;
        bool real = type.type_name.empty() && (type.base_type == VarType::FLOAT || type.base_type == VarType::DOUBLE);
        if (type.is_array() || real || type.base_type == VarType::STRUCT)
            return report(true, field->location, "relation.key", key + " is '" + type_text(type) +
                          "', which cannot be a unique key; use an integer, a string or a reference to an object", unique.location);
        Link set;
        string why;
        if (!unique.set.type.empty()) {
            if (!check_type(unique.set.type, unique.set.location)) return;
            set = {unique.set.type, design.find(unique.set)};
            if (!set.field) return missing(unique.set);
            if (!set.array() || target_of(set.field->type) != unique.key.type)
                return report(true, set.field->location, "relation.type", set.text() + " is '" + type_text(set.field->type) +
                              "', but 'invariant unique " + key + "' needs an array of " + unique.key.type, unique.location);
        } else {
            vector<Link> sets;
            for (auto &entry : design.types)
                for (auto &link : links_between(entry.first, unique.key.type)) if (link.array()) sets.push_back(link);
            if (sets.size() == 1) set = sets[0];
            string names;
            for (auto &link : sets) names += (names.empty() ? "" : ", ") + link.text();
            if (sets.size() != 1)
                why = (sets.empty() ? "no property is an array of " + unique.key.type : "it can be in " + names) +
                      ", so the set is not known; write 'in Type.property'";
        }
        if (set.field) {
            bool small = true; // one object is always unique
            for (long n = 2; n <= 3 && small; ++n) small = !kept(set, n);
            if (small) return;
            why = "the contracts do not tell which objects are in " + set.text() + " after an update";
        }
        unproved_keys.insert(key);
        report(false, unique.location, "relation.unproved", "cannot decide whether " + key + " is unique" +
               (set.field ? " in " + set.text() : "") + ": " + why, field->location);
    }

public:
    RelationChecker(const vector<RelationDef> &defs, const vector<SpecDef> &specs, const vector<FlowOperation> &operations,
                    vector<Diagnostic> &errors, vector<Diagnostic> &warnings)
        : defs(defs), operations(operations), design(specs), errors(errors), warnings(warnings) {}

    void run() {
        vector<const Relation *> earlier;
        vector<const UniqueDef *> uniques;
        vector<pair<const RelationDef *, const Relation *>> good;
        for (auto &d : defs) {
            def = &d;
            auto type = design.types.find(d.name);
            if (type != design.types.end())
                report(true, d.location, "spec.duplicate", "'" + d.name + "' already has a spec at " + type->second->location);
            for (auto &relation : d.relations) {
                bool left = check_end(relation.left, relation), right = check_end(relation.right, relation);
                bool once = check_repeated(relation, earlier);
                if (left && right && once) good.push_back({&d, &relation});
                earlier.push_back(&relation);
            }
            for (auto &unique : d.uniques) {
                bool repeated = false;
                for (auto other : uniques)
                    if (!repeated && other->key == unique.key && other->set == unique.set) {
                        report(true, unique.location, "spec.duplicate", "'invariant unique " + unique.key.text() +
                               "' is already written at " + other->location);
                        repeated = true;
                    }
                if (!repeated) check_unique(unique);
                uniques.push_back(&unique);
            }
        }
        // The types are compared with the relations that make sense.
        for (auto &entry : good) {
            def = entry.first;
            check_design(*entry.second);
        }
    }
};

} // namespace

vector<Diagnostic> check_relations(const vector<RelationDef> &relations, const vector<SpecDef> &specs,
                                   const vector<FlowOperation> &operations, vector<Diagnostic> &warnings) {
    vector<Diagnostic> errors;
    RelationChecker(relations, specs, operations, errors, warnings).run();
    return errors;
}

// ===== Diagram =====

void print_relation(const RelationDef &def, const vector<SpecDef> &specs, std::ostream &out) {
    Design design(specs);
    vector<string> types; // in the order they are written
    map<string, vector<string>> keys;
    auto add = [&](const string &type) {
        if (std::find(types.begin(), types.end(), type) == types.end()) types.push_back(type);
    };
    for (auto &relation : def.relations) {
        add(relation.left.type);
        add(relation.right.type);
    }
    for (auto &unique : def.uniques) {
        add(unique.key.type);
        auto field = design.find(unique.key);
        string type; // without `?` and spaces, which are not allowed there
        for (char c : field ? type_text(field->type) : "unknown") if (isalnum((unsigned char)c) || c == '_') type += c;
        string line = type + " " + unique.key.name + " UK";
        auto &lines = keys[unique.key.type];
        if (std::find(lines.begin(), lines.end(), line) == lines.end()) lines.push_back(line);
    }
    // The prefix keeps names apart from the keywords of Mermaid.
    out << "erDiagram\n";
    for (auto &type : types) {
        out << "    n_" << type << "[\"" << type << "\"]";
        if (keys.count(type)) {
            out << " {\n";
            for (auto &line : keys[type]) out << "        " << line << "\n";
            out << "    }";
        }
        out << "\n";
    }
    for (auto &relation : def.relations) {
        // The marks only tell 0, 1 and many apart, so the label has the numbers.
        auto many = [](const Multiplicity &count) { return count.unbounded || count.high > 1; };
        auto &left = relation.left.count, &right = relation.right.count;
        string by;
        for (auto &ref : relation.by) by += (by.empty() ? " by " : ", ") + ref.text();
        out << "    n_" << relation.left.type << " " << (many(left) ? "}" : "|") << (left.low ? "|" : "o") << "--"
            << (right.low ? "|" : "o") << (many(right) ? "{" : "|") << " n_" << relation.right.type << " : \"" << left.text()
            << " -> " << right.text() << by << "\"\n";
    }
}
