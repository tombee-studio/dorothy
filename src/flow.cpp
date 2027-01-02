/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/flow.hpp"

#include <algorithm>

#include "../include/parser.hpp"

int FlowDef::index_of(const string &state) const {
    for (size_t i = 0; i < states.size(); ++i) if (states[i].name == state) return (int)i;
    return -1;
}

// ===== Parsing =====

// spec flow Name { initial A; A -> B; terminal B; }, with _pos at `spec`.
void Parser::parse_flow(const vector<Token> &tokens) {
    Token start = tokens[_pos];
    require_spec_file(start);
    auto expect = [&](Token::Type type, const char *what) {
        if (tokens[_pos].type != type) throw ParseError(string("expected ") + what, tokens[_pos]);
        return tokens[_pos++];
    };
    _pos += 2;
    Token name = expect(Token::TK_ID, "flow name");
    FlowDef flow;
    flow.name = name.id;
    flow.location = start.location();
    if (auto other = find_flow(name.id))
        throw ParseError("error[spec.duplicate]: '" + name.id + "' already has a spec at " + other->location, start);
    if (_class_defs.count(name.id) || _struct_defs.count(name.id) || !_defined_types.insert(name.id).second)
        throw ParseError("redefinition of type '" + name.id + "'", name);
    expect((Token::Type)'{', "'{'");
    auto state = [&]() {
        Token token = expect(Token::TK_ID, "the name of a state");
        if (flow.index_of(token.id) < 0) flow.states.push_back({token.id, token.location()});
        return token;
    };
    auto unique = [&](const vector<FlowState> &list, const Token &token, const char *what) {
        for (auto &other : list)
            if (other.name == token.id)
                throw ParseError("error[spec.duplicate]: '" + token.id + "' is already " + what + " at " + other.location, token);
    };
    while (tokens[_pos].type != (Token::Type)'}') {
        // `initial` and `terminal` can also be the names of states.
        bool marks = tokens[_pos].type == Token::TK_ID && tokens[_pos + 1].type == Token::TK_ID;
        if (marks && (tokens[_pos].id == "initial" || tokens[_pos].id == "terminal")) {
            bool initial = tokens[_pos++].id == "initial";
            auto &list = initial ? flow.initials : flow.terminals;
            Token token = state();
            unique(list, token, initial ? "initial" : "terminal");
            list.push_back({token.id, token.location()});
        } else {
            if (tokens[_pos].type != Token::TK_ID)
                throw ParseError("expected 'initial', 'terminal' or a transition 'A -> B;'", tokens[_pos]);
            Token from = state();
            expect(Token::TK_ARROW, "'->'");
            Token to = state();
            for (auto &other : flow.transitions)
                if (other.from == from.id && other.to == to.id)
                    throw ParseError("error[spec.duplicate]: '" + from.id + " -> " + to.id + "' is already written at " +
                                     other.location, from);
            flow.transitions.push_back({from.id, to.id, from.location()});
        }
        expect((Token::Type)';', "';'");
    }
    _pos++;
    if (!flow.initials.empty()) {
        auto first = flow.states.begin() + flow.index_of(flow.initials[0].name);
        std::rotate(flow.states.begin(), first, first + 1);
    }
    _flows.push_back(flow);
}

const FlowDef *Parser::find_flow(const string &name) const {
    for (auto &flow : _flows) if (flow.name == name) return &flow;
    return nullptr;
}

// Flow.State at _pos, or null.
Expression *Parser::parse_flow_state(const vector<Token> &tokens) {
    if (tokens[_pos].type != Token::TK_ID || tokens[_pos + 1].type != (Token::Type)'.') return nullptr;
    auto flow = find_flow(tokens[_pos].id);
    if (!flow) return nullptr;
    Token state = tokens[_pos + 2];
    if (state.type != Token::TK_ID) throw ParseError("expected the name of a state", state);
    if (flow->index_of(state.id) < 0) reject_state(state, *flow);
    _pos += 3;
    return new FlowStateExp(flow, state, true);
}

void Parser::reject_state(const Token &state, const FlowDef &flow) const {
    throw ParseError("error[flow.state]: '" + state.id + "' is not a state of " + flow.name, state);
}

// The name of a state in a contract, or null.
Expression *Parser::parse_clause_state(const vector<Token> &tokens) {
    if (auto state = parse_flow_state(tokens)) return state;
    const Token &token = tokens[_pos];
    if (tokens[_pos + 1].type == (Token::Type)'(') return nullptr;
    const FlowDef *found = nullptr;
    int count = 0;
    for (auto &flow : _flows)
        if (flow.index_of(token.id) >= 0) { found = &flow; count++; }
    if (!count) return nullptr;
    auto state = new FlowStateExp(count == 1 ? found : nullptr, token, false);
    if (count > 1) _clause->ambiguous.push_back(state);
    _pos++;
    return state;
}

// In a comparison, the other side decides which flow a state belongs to.
void Parser::resolve_states(Expression *&left, Expression *&right) {
    if (!_clause || _flows.empty() || !left || !right) return;
    auto type_of = [&](const Expression *exp) {
        return clause_type_of(exp, _clause->self, _spec_fields, [&](const string &name) { return clause_variable_type(name); });
    };
    for (auto sides : {std::make_pair(&left, &right), std::make_pair(&right, &left)}) {
        auto state = dynamic_cast<FlowStateExp *>(*sides.first);
        if (!state) continue;
        auto flow = find_flow(type_of(*sides.second).flow);
        if (!flow || flow->name == state->flow) continue;
        if (state->qualified || flow->index_of(state->name) < 0) reject_state(state->at, *flow);
        auto &ambiguous = _clause->ambiguous;
        ambiguous.erase(std::remove(ambiguous.begin(), ambiguous.end(), state), ambiguous.end());
        *sides.first = new FlowStateExp(flow, state->at, false);
    }
}

TypeInfo Parser::clause_variable_type(const string &name) const {
    for (auto statement : _clause->olds) {
        auto variable = static_cast<InitializedDeclVar *>(static_cast<DeclVarSt *>(statement)->getDecl());
        if (variable->getId() == name)
            return clause_type_of(variable->getInit(), _clause->self, _spec_fields,
                                  [&](const string &inner) { return clause_variable_type(inner); });
    }
    auto source = _clause->shown.find(name); // the parameter as it is written in the spec
    auto type = source == _clause->shown.end() ? _clause->types.end() : _clause->types.find(source->second);
    return type == _clause->types.end() ? TypeInfo() : type->second;
}

void Parser::reject_ambiguous_states() const {
    if (_clause->ambiguous.empty()) return;
    const Token at = _clause->ambiguous.front()->at;
    string names;
    for (auto &flow : _flows)
        if (flow.index_of(at.id) >= 0) names += (names.empty() ? "'" : " or '") + flow.name + "." + at.id + "'";
    throw ParseError("error[flow.state]: several flows have a state '" + at.id + "'; write " + names, at);
}

// The properties of the specs are needed to read contracts, which may be
// written before them.
void Parser::collect_spec_fields() {
    if (_flows.empty()) return;
    for (auto &tokens : _spec_tokens) {
        if (tokens[1].type != Token::KW_CLASS && tokens[1].type != Token::KW_STRUCT) continue;
        int depth = 0;
        for (size_t i = 2; i + 4 < tokens.size(); ++i) {
            if (tokens[i].type == (Token::Type)'{') depth++;
            if (tokens[i].type == (Token::Type)'}') depth--;
            if (depth != 1 || tokens[i].type != Token::KW_VAR || tokens[i + 3].type != Token::TK_ID) continue;
            auto after = tokens[i + 4].type;
            if (after != (Token::Type)';' && !(after == (Token::Type)'?' && tokens[i + 5].type == (Token::Type)';')) continue;
            TypeInfo type;
            (find_flow(tokens[i + 3].id) ? type.flow : type.type_name) = tokens[i + 3].id;
            _spec_fields[tokens[2].id][tokens[i + 1].id] = type;
        }
    }
}

vector<Diagnostic> Parser::check_flow_specs() {
    if (_flows.empty()) return {};
    return check_flows(_flows, _specs, spec_operations(), _spec_fields, _warnings);
}

// Every method, constructor and function in the specs, with its contract.
vector<FlowOperation> Parser::spec_operations() {
    map<string, const SpecDef *> types;
    for (auto &spec : _specs) if (spec.kind == SpecDef::TYPE) types.insert({spec.name, &spec});
    vector<FlowOperation> operations;
    auto add = [&](const SpecDef &spec, const SpecMethod *method) {
        FlowOperation operation;
        operation.spec = &spec;
        auto type = types.find(spec.name);
        operation.type = spec.kind == SpecDef::FUNCTION || type == types.end() ? nullptr : type->second;
        operation.method = method;
        operation.is_constructor = !method || method == &spec.constructor;
        if (method) {
            auto before = clause_scope(ContractSt::REQUIRES, spec, *method), after = clause_scope(ContractSt::ENSURES, spec, *method);
            for (auto &clause : method->requires_) operation.requires_.push_back(parse_clause(clause, before));
            for (auto &clause : method->ensures) operation.ensures.push_back(parse_clause(clause, after));
            for (auto statement : after.olds) {
                auto variable = static_cast<InitializedDeclVar *>(static_cast<DeclVarSt *>(statement)->getDecl());
                operation.olds[variable->getId()] = variable->getInit();
            }
        }
        if (operation.type) {
            ClauseScope invariant;
            invariant.kind = ContractSt::INVARIANT;
            invariant.has_this = true;
            invariant.self = spec.name;
            for (auto &clause : operation.type->invariants) operation.invariants.push_back(parse_clause(clause, invariant));
        }
        operations.push_back(operation);
    };
    for (auto &spec : _specs) {
        // The contract of a trait cannot use the fields of a type.
        if (spec.kind != SpecDef::TYPE && spec.kind != SpecDef::IMPL && spec.kind != SpecDef::FUNCTION) continue;
        if (spec.kind == SpecDef::TYPE) add(spec, spec.constructor.signature ? &spec.constructor : nullptr);
        for (auto &method : spec.methods) add(spec, &method);
    }
    return operations;
}

// ===== Expressions =====

TypeInfo clause_type_of(const Expression *exp, const string &self, const SpecFieldTypes &specified,
                        const std::function<TypeInfo(const string &)> &variable) {
    TypeInfo type;
    if (dynamic_cast<const ThisExpr *>(exp)) {
        type.type_name = self;
    } else if (auto v = dynamic_cast<const Variable *>(exp)) {
        return variable(v->getVarName());
    } else if (auto member = dynamic_cast<const MemberAccess *>(exp)) {
        string owner = clause_type_of(member->getObject(), self, specified, variable).type_name;
        auto fields = specified.find(owner);
        if (fields != specified.end()) {
            auto field = fields->second.find(member->getMember());
            if (field != fields->second.end()) return field->second;
        }
        auto find = [&](const vector<FieldInfo> &list) {
            for (auto &field : list) if (field.name == member->getMember()) type = field.type_info;
        };
        if (g_struct_defs.count(owner)) find(g_struct_defs.at(owner).fields);
        else if (g_class_defs.count(owner)) find(g_class_defs.at(owner).fields);
    }
    return type;
}

string FlowOperation::target() const {
    if (spec->kind == SpecDef::FUNCTION) return spec->name;
    return spec->name + "." + (is_constructor ? "constructor" : method->signature->name);
}

string FlowOperation::location() const { return method ? method->signature->location : spec->location; }

TypeInfo FlowOperation::type_of(const string &name) const {
    if (method)
        for (auto param : method->signature->params) if (param->getId() == name) return param->getTypeInfo();
    return TypeInfo();
}

void FlowOperation::walk(const Expression *exp, bool old, const std::function<void(const Expression *, bool)> &visit) const {
    if (!exp) return;
    visit(exp, old);
    if (auto variable = dynamic_cast<const Variable *>(exp)) {
        auto saved = olds.find(variable->getVarName());
        if (saved != olds.end()) walk(saved->second, true, visit);
    }
    if (auto member = dynamic_cast<const MemberAccess *>(exp)) walk(member->getObject(), old, visit);
    if (auto call = dynamic_cast<const CallFuncExp *>(exp)) for (auto arg : call->getArgs()) walk(arg, old, visit);
    if (auto call = dynamic_cast<const CallMethodExp *>(exp)) {
        walk(call->getObject(), old, visit);
        for (auto arg : call->getArgs()) walk(arg, old, visit);
    }
    for (auto child : exp->children()) walk(child, old, visit);
}

// this.a.b or parameter.a.b, or "" for anything else.
string path_of(const Expression *exp) {
    if (dynamic_cast<const ThisExpr *>(exp)) return "this";
    if (auto variable = dynamic_cast<const Variable *>(exp)) return variable->getVarName();
    auto member = dynamic_cast<const MemberAccess *>(exp);
    string object = member ? path_of(member->getObject()) : "";
    return object.empty() ? "" : object + "." + member->getMember();
}

namespace {

// Somewhere that an operation reads or changes the state of a flow.
struct Slot {
    string path;         // as it is written in the contract
    string owner, field; // the property
};

// The value of an expression when the state is known. Anything else is unknown.
struct Value {
    bool known = false;
    long number = 0;
};
Value value(long number) { return {true, number}; }

enum Truth { NO, UNKNOWN, YES };

typedef pair<int, int> Step; // from, to

class FlowChecker {
    const FlowDef &flow;
    const vector<SpecDef> &specs;
    const vector<FlowOperation> &operations;
    const SpecFieldTypes &fields;
    vector<Diagnostic> &errors, &warnings;
    int count; // of states
    std::set<Step> allowed, reachable;
    map<Step, std::set<string>> carried, possible, delegated; // -> operations

    Diagnostic make(const string &severity, const string &location, const string &code, const string &target, const string &message) {
        Diagnostic d;
        d.severity = severity; d.location = location; d.code = code; d.target = target; d.message = message;
        return d;
    }
    void error(const string &location, const string &code, const string &message) {
        errors.push_back(make("error", location, code, flow.name, message));
    }
    void report(const FlowOperation &operation, bool violation, const string &code, const string &message) {
        auto d = make(violation ? "error" : "warning", operation.location(), code, operation.target(), message);
        d.related.push_back(flow.location);
        (violation ? errors : warnings).push_back(d);
    }
    const string &name(int state) const { return flow.states[state].name; }
    string text(const Step &step) const { return name(step.first) + " -> " + name(step.second); }
    string text(const std::set<Step> &steps) const {
        string result;
        size_t shown = 0;
        for (auto &step : steps) {
            if (++shown > 5) return result + " and " + std::to_string(steps.size() - 5) + " more";
            result += (result.empty() ? "" : ", ") + text(step);
        }
        return result;
    }
    static string joined(const std::set<string> &names) {
        string result;
        for (auto &name : names) result += (result.empty() ? "" : ", ") + name;
        return result;
    }

    // ----- The flow -----

    std::set<int> reached(const std::set<int> &start, bool backwards) const {
        auto found = start;
        vector<int> pending(start.begin(), start.end());
        while (!pending.empty()) {
            int state = pending.back();
            pending.pop_back();
            for (auto &step : allowed) {
                int from = backwards ? step.second : step.first, to = backwards ? step.first : step.second;
                if (from == state && found.insert(to).second) pending.push_back(to);
            }
        }
        return found;
    }

    bool check_flow() {
        size_t before = errors.size();
        for (auto &t : flow.transitions) allowed.insert({flow.index_of(t.from), flow.index_of(t.to)});
        if (flow.initials.empty())
            error(flow.location, "flow.initial", flow.name + " has no initial state; write 'initial State;'");
        for (size_t i = 1; i < flow.initials.size(); ++i)
            error(flow.initials[i].location, "flow.initial", flow.name + " already has the initial state " + flow.initials[0].name +
                  " at " + flow.initials[0].location);
        if (flow.terminals.empty())
            error(flow.location, "flow.terminal", flow.name + " has no terminal state; write 'terminal State;'");
        std::set<int> initials, terminals;
        for (auto &state : flow.initials) initials.insert(flow.index_of(state.name));
        for (auto &state : flow.terminals) terminals.insert(flow.index_of(state.name));
        for (auto &t : flow.transitions)
            if (terminals.count(flow.index_of(t.from)))
                error(t.location, "flow.terminal", "'" + t.from + " -> " + t.to + "' leaves the terminal state " + t.from);
        auto forward = reached(initials, false), backward = reached(terminals, true);
        for (int i = 0; i < count; ++i) {
            if (!initials.empty() && !forward.count(i))
                error(flow.states[i].location, "flow.unreachable", name(i) + " cannot be reached from the initial state of " + flow.name);
            if (!terminals.empty() && !backward.count(i))
                error(flow.states[i].location, "flow.dead_end", name(i) + " cannot reach a terminal state of " + flow.name);
        }
        return errors.size() == before;
    }

    // ----- Contracts -----

    static bool mentions(const FlowOperation &operation, const Expression *exp, const Slot &slot, bool old, bool in_old) {
        bool found = false;
        operation.walk(exp, old, [&](const Expression *e, bool is_old) { found = found || (is_old == in_old && path_of(e) == slot.path); });
        return found;
    }

    // `before` and `after` are states. A `requires` is evaluated as if it were in `old`.
    static Value eval(const FlowOperation &operation, const Expression *exp, const Slot &slot, int before, int after, bool old) {
        auto of = [&](const Expression *e) { return eval(operation, e, slot, before, after, old); };
        if (auto number = dynamic_cast<const IntExp *>(exp)) return value(number->getValue());
        if (path_of(exp) == slot.path) return value(old ? before : after);
        if (auto variable = dynamic_cast<const Variable *>(exp)) {
            auto saved = operation.olds.find(variable->getVarName());
            return saved == operation.olds.end() ? Value() : eval(operation, saved->second, slot, before, after, true);
        }
        if (auto logical = dynamic_cast<const LogicalExp *>(exp)) {
            auto a = of(logical->getLeft());
            if (logical->getOp() == LogicalExp::NOT) return a.known ? value(!a.number) : a;
            auto b = of(logical->getRight());
            bool decides = logical->getOp() == LogicalExp::OR; // the value of one side that is enough
            if ((a.known && !!a.number == decides) || (b.known && !!b.number == decides)) return value(decides);
            return a.known && b.known ? value(!decides) : Value();
        }
        auto binary = [&](const Expression *left, const Expression *right, long (*apply)(long, long)) {
            auto a = of(left), b = of(right);
            return a.known && b.known ? value(apply(a.number, b.number)) : Value();
        };
        if (auto e = dynamic_cast<const EQExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a == b; });
        if (auto e = dynamic_cast<const NEExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a != b; });
        if (auto e = dynamic_cast<const LTExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a < b; });
        if (auto e = dynamic_cast<const LEExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a <= b; });
        if (auto e = dynamic_cast<const GTExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a > b; });
        if (auto e = dynamic_cast<const GEExp *>(exp)) return binary(e->getLeft(), e->getRight(), [](long a, long b) -> long { return a >= b; });
        return Value();
    }
    static Truth truth(const Value &v) { return !v.known ? UNKNOWN : v.number ? YES : NO; }

    // What the contract says about one slot.
    struct Contract {
        vector<const Expression *> requires_, ensures; // those that mention the slot
        bool from_stated = false, to_stated = false;
    };

    Contract contract_of(const FlowOperation &operation, const Slot &slot) const {
        Contract contract;
        for (auto clause : operation.requires_)
            if (mentions(operation, clause, slot, true, true)) { contract.requires_.push_back(clause); contract.from_stated = true; }
        for (auto clause : operation.ensures) {
            bool before = mentions(operation, clause, slot, false, true), after = mentions(operation, clause, slot, false, false);
            if (before || after) contract.ensures.push_back(clause);
            contract.from_stated = contract.from_stated || before;
            contract.to_stated = contract.to_stated || after;
        }
        return contract;
    }

    // NO: the contract excludes the step. YES: it allows the step, and says so.
    // UNKNOWN: it does not say which state comes before or after, or that
    // depends on something else.
    Truth allows(const FlowOperation &operation, const Slot &slot, const Contract &contract, int from, int to) const {
        if (slot.path.compare(0, 5, "this.") == 0)
            for (auto clause : operation.invariants)
                for (int state : {from, to})
                    if (state >= 0 && truth(eval(operation, clause, slot, state, state, false)) == NO) return NO;
        bool stated = contract.from_stated && contract.to_stated, limited = false;
        for (auto clause : contract.requires_) {
            auto holds = truth(eval(operation, clause, slot, from, to, true));
            if (holds == NO) return NO;
            if (holds == YES) continue;
            // It excludes some state, so it names the others. `count` stands for
            // a state that does not exist, as the flow may have only two.
            bool limits = false;
            for (int s = 0; s <= count; ++s) limits = limits || truth(eval(operation, clause, slot, s, s, true)) == NO;
            stated = stated && limits;
        }
        for (auto clause : contract.ensures) {
            auto holds = truth(eval(operation, clause, slot, from, to, false));
            if (holds == NO) return NO;
            bool limits = false;
            for (int s = 0; s <= count; ++s) limits = limits || truth(eval(operation, clause, slot, from, s, false)) == NO;
            limited = limited || limits;
            stated = stated && (holds == YES || limits);
        }
        return stated && limited ? YES : UNKNOWN;
    }

    static bool lists(const SpecList &list, const string &owner, const string &field) {
        for (auto &item : list.names) if (item.owner == owner && item.name == field) return true;
        return false;
    }

    // `writes` allows the operation itself to change the slot.
    static bool may_write(const FlowOperation &operation, const Slot &slot) {
        bool own = operation.type && operation.type->name == slot.owner;
        auto type = operation.type ? operation.type : operation.spec;
        if (!own && !lists(type->writes, slot.owner, slot.field)) return false;
        if (!operation.method || operation.spec->kind == SpecDef::FUNCTION || !operation.method->writes.present) return true;
        auto &writes = operation.method->writes;
        if (lists(writes, slot.owner, slot.field) || (own && lists(writes, "this", slot.field))) return true;
        // A struct value in a field is changed by writing to the field.
        size_t dot = slot.path.find('.', 5);
        return slot.path.compare(0, 5, "this.") == 0 && dot != string::npos && lists(writes, "this", slot.path.substr(5, dot - 5));
    }

    void check_creation(const FlowOperation &operation, const Slot &slot) {
        auto contract = contract_of(operation, slot);
        contract.from_stated = true;
        std::set<int> wrong, unknown;
        for (int state = 1; state < count; ++state) {
            auto result = allows(operation, slot, contract, -1, state);
            if (result != NO) (result == YES ? wrong : unknown).insert(state);
        }
        auto names = [&](const std::set<int> &states) {
            std::set<string> result;
            for (int state : states) result.insert(name(state));
            return joined(result);
        };
        if (!wrong.empty())
            report(operation, true, "flow.start", operation.target() + " allows " + slot.path + " to start in " + names(wrong) +
                   ", but the initial state of " + flow.name + " is " + name(0));
        else if (!unknown.empty())
            report(operation, false, "flow.unproved", "the contract of " + operation.target() + " does not prove that " + slot.path +
                   " starts in " + name(0) + ", the initial state of " + flow.name);
    }

    void check_steps(const FlowOperation &operation, const Slot &slot) {
        auto contract = contract_of(operation, slot);
        bool writes = may_write(operation, slot);
        std::set<Step> wrong, unknown;
        for (int from = 0; from < count; ++from) {
            for (int to = 0; to < count; ++to) {
                Step step(from, to);
                auto result = allows(operation, slot, contract, from, to);
                if (result == NO) continue;
                if (!writes) { // other operations change the state, in one or more steps
                    if (result != YES) continue;
                    if (!reachable.count(step)) wrong.insert(step);
                    else if (from != to) delegated[step].insert(operation.target());
                } else if (from == to || allowed.count(step)) {
                    (result == YES ? carried : possible)[step].insert(operation.target());
                } else {
                    (result == YES ? wrong : unknown).insert(step);
                }
            }
        }
        if (!wrong.empty())
            report(operation, true, "flow.transition", "the contract of " + operation.target() + " allows " + slot.path + " to go " +
                   text(wrong) + ", which " + flow.name + " does not allow");
        if (!unknown.empty()) {
            string why = !contract.from_stated ? "'requires' does not say the state before the call" :
                         !contract.to_stated ? "'ensures' does not say the state after the call" :
                         "the contract depends on something other than the state";
            report(operation, false, "flow.unproved", "cannot decide how " + operation.target() + " changes " + slot.path + ": " + why +
                   "; it may go " + text(unknown) + ", which " + flow.name + " does not allow");
        }
    }

    bool is_state(const string &owner, const string &field) const {
        auto type = fields.find(owner);
        if (type == fields.end()) return false;
        auto found = type->second.find(field);
        return found != type->second.end() && found->second.flow == flow.name;
    }

    void check_operation(const FlowOperation &operation) {
        map<string, Slot> slots;
        auto self = operation.type ? operation.type->name : "";
        auto variable = [&](const string &name) { return operation.type_of(name); };
        for (auto clauses : {&operation.requires_, &operation.ensures})
            for (auto clause : *clauses)
                operation.walk(clause, false, [&](const Expression *exp, bool) {
                    auto member = dynamic_cast<const MemberAccess *>(exp);
                    if (!member || path_of(exp).empty()) return;
                    string owner = clause_type_of(member->getObject(), self, fields, variable).type_name;
                    if (is_state(owner, member->getMember())) slots[path_of(exp)] = {path_of(exp), owner, member->getMember()};
                });
        // The states that the operation may change without saying so.
        std::set<pair<string, string>> mentioned;
        for (auto &slot : slots) mentioned.insert({slot.second.owner, slot.second.field});
        if (operation.type && fields.count(self))
            for (auto &field : fields.at(self)) {
                Slot slot{"this." + field.first, self, field.first};
                if (!is_state(self, field.first) || slots.count(slot.path)) continue;
                if (operation.is_constructor) check_creation(operation, slot);
                else if (may_write(operation, slot)) report_silent(operation, slot.path);
            }
        if (!operation.is_constructor) {
            for (auto param : operation.method->signature->params) {
                const string &type = param->getTypeInfo().type_name;
                if (!fields.count(type)) continue;
                for (auto &field : fields.at(type)) {
                    Slot slot{param->getId() + "." + field.first, type, field.first};
                    if (!is_state(type, field.first) || slots.count(slot.path) || !may_write(operation, slot)) continue;
                    report_silent(operation, slot.path);
                    mentioned.insert({type, field.first});
                }
            }
            for (auto &item : (operation.type ? operation.type : operation.spec)->writes.names) {
                Slot slot{"", item.owner, item.name};
                if (item.owner != "this" && item.owner != self && is_state(item.owner, item.name) &&
                    !mentioned.count({item.owner, item.name}) && may_write(operation, slot))
                    report_silent(operation, item.owner + "." + item.name);
            }
        }
        for (auto &entry : slots) {
            if (operation.is_constructor && entry.first.compare(0, 5, "this.") == 0) check_creation(operation, entry.second);
            else check_steps(operation, entry.second);
        }
    }

    void report_silent(const FlowOperation &operation, const string &state) {
        report(operation, false, "flow.unproved", "the contract of " + operation.target() + " does not say how it changes " + state +
               "; write its state in 'requires' and 'ensures', or leave it out of 'writes'");
    }

    void check_coverage() {
        for (auto &t : flow.transitions) {
            Step step(flow.index_of(t.from), flow.index_of(t.to));
            if (carried.count(step)) continue;
            if (possible.count(step)) {
                auto d = make("warning", t.location, "flow.unproved", flow.name, "cannot decide whether an operation takes " + text(step) +
                              "; the contract is not clear enough in " + joined(possible[step]));
                warnings.push_back(d);
                continue;
            }
            string hint;
            if (delegated.count(step))
                hint = "; " + joined(delegated[step]) + " promises it, but 'writes' does not allow it to change the state";
            error(t.location, "flow.missing", "no operation takes " + text(step) + " of " + flow.name + hint);
        }
    }

public:
    FlowChecker(const FlowDef &flow, const vector<SpecDef> &specs, const vector<FlowOperation> &operations,
                const SpecFieldTypes &fields, vector<Diagnostic> &errors, vector<Diagnostic> &warnings)
        : flow(flow), specs(specs), operations(operations), fields(fields), errors(errors), warnings(warnings),
          count((int)flow.states.size()) {}

    void run() {
        if (!check_flow()) return; // the classes are compared with a flow that makes sense
        bool used = false;
        for (auto &spec : specs)
            if (spec.kind == SpecDef::TYPE)
                for (auto &field : spec.fields) used = used || field.type.flow == flow.name;
        if (!used) {
            warnings.push_back(make("warning", flow.location, "flow.unused", flow.name, "no spec has a property of type " + flow.name +
                                    ", so no operation is compared with it"));
            return;
        }
        for (int state = 0; state < count; ++state)
            for (int to : reached({state}, false)) reachable.insert({state, to});
        for (auto &operation : operations) check_operation(operation);
        check_coverage();
    }
};

} // namespace

vector<Diagnostic> check_flows(const vector<FlowDef> &flows, const vector<SpecDef> &specs, const vector<FlowOperation> &operations,
                               const SpecFieldTypes &fields, vector<Diagnostic> &warnings) {
    vector<Diagnostic> errors;
    for (auto &flow : flows) FlowChecker(flow, specs, operations, fields, errors, warnings).run();
    return errors;
}

// ===== Diagram =====

void print_flow(const FlowDef &flow, std::ostream &out) {
    // The prefix keeps names such as `end` apart from the keywords of Mermaid.
    out << "stateDiagram-v2\n";
    for (auto &state : flow.states) out << "    state \"" << state.name << "\" as s_" << state.name << "\n";
    for (auto &state : flow.initials) out << "    [*] --> s_" << state.name << "\n";
    for (auto &t : flow.transitions) out << "    s_" << t.from << " --> s_" << t.to << "\n";
    for (auto &state : flow.terminals) out << "    s_" << state.name << " --> [*]\n";
}
