/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/contract.hpp"
#include "../include/parser.hpp"

ContractState g_contracts;

// ===== Reports =====

const char *ContractSt::code() const {
    switch (_kind) {
        case REQUIRES: return "contract.requires";
        case ENSURES: return "contract.ensures";
        case INVARIANT: return "contract.invariant";
        default: return "example.failed";
    }
}

vector<ContractPiece> contract_report(const ContractSt &check, bool record) {
    vector<ContractPiece> pieces;
    auto text = [&](const string &s) { pieces.push_back({ContractPiece::TEXT, s, nullptr}); };
    auto value = [&](const ContractValue &v) { pieces.push_back({ContractPiece::VALUE, "", &v}); };
    bool caller = check.getKind() == ContractSt::REQUIRES;
    bool expect = check.getKind() == ContractSt::EXPECT;
    auto related = [&]() {
        if (caller) pieces.push_back({ContractPiece::CALL_SITE, "", nullptr});
        else text(check.related);
    };
    if (record) {
        const string mark(1, kFieldMark);
        text(string(1, kRecordMark) + check.code() + mark + check.target + mark + check.clause + mark + check.location +
             mark + (expect ? "" : caller ? "caller" : "implementation") + mark);
        related();
        for (auto &v : check.values) {
            text(mark + v.text + mark);
            value(v);
        }
        text(string(1, kRecordMark) + "\n");
        return pieces;
    }
    text((check.location.empty() ? "" : check.location + ": ") + "error[" + check.code() + "]: " + check.target + ": '" +
         check.clause + "' does not hold\n");
    if (!expect) {
        text(caller ? "  called from: " : "  implemented at: ");
        related();
        text("\n");
    }
    for (auto &v : check.values) {
        const char *quote = v.type == VarType::STRING ? "\"" : "";
        text("  " + v.text + " = " + quote);
        value(v);
        text(string(quote) + "\n");
    }
    return pieces;
}

// ===== Bytecode =====

void compile_call_site(vector<Code> &codes, const string &callee, const string &location) {
    if (location.empty() || !g_contracts.required.count(callee)) return;
    codes.push_back(Code::makeCode(Code::CONTRACT, Code::CALL_SITE, (int)g_contracts.call_sites.size()));
    g_contracts.call_sites.push_back(location);
}

void ContractSt::compile(vector<Code> &codes, map<string, int> &vars, map<string, int> &functions, int offset) {
    if (!needed) return;
    QuantifierExp::declare(_cond, codes, vars, functions, offset);
    if (_kind != EXPECT) codes.push_back(Code::makeCode(Code::CONTRACT, Code::ENTER, 0));
    _cond->compile(codes, vars, functions, offset);
    if (_kind != EXPECT) codes.push_back(Code::makeCode(Code::CONTRACT, Code::LEAVE, 0));
    codes.push_back(Code::makeCode(Code::POP, 2, 0));
    codes.push_back(Code::makeCode(Code::JE, 0, 0));
    size_t holds = codes.size() - 1;
    for (auto &value : values) value.exp->compile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode(Code::CONTRACT, Code::FAIL, (int)g_contracts.checks.size()));
    g_contracts.checks.push_back(this);
    codes[holds].op1 = (int)codes.size() - 1 + offset;
}

void ContractModeSt::compile(vector<Code> &codes, map<string, int> &, map<string, int> &, int) {
    codes.push_back(Code::makeCode(Code::CONTRACT, _on ? Code::ENTER : Code::LEAVE, 0));
}

void InContractExp::compile(vector<Code> &codes, map<string, int> &, map<string, int> &, int) {
    codes.push_back(Code::makeCode(Code::CONTRACT, Code::ENTERED, 0));
}

// ===== Clauses =====

static string token_text(const Token &t) {
    switch ((int)t.type) {
        case Token::TK_INT: return to_string(t.int_val);
        case Token::TK_FLOAT: {
            std::ostringstream os;
            os << t.float_val;
            return os.str();
        }
        case Token::TK_RAWSTRING: {
            string s = "\"";
            for (char c : t.id) {
                if (c == '\n') s += "\\n";
                else if (c == '\t') s += "\\t";
                else if (c == '"' || c == '\\') s += string("\\") + c;
                else s += c;
            }
            return s + "\"";
        }
        case Token::KW_THIS: return "this";
        case Token::KW_NULL: return "null";
        case Token::KW_POINTER: return "pointer";
        case Token::TK_EQ: return "==";
        case Token::TK_NE: return "!=";
        case Token::TK_LE: return "<=";
        case Token::TK_GE: return ">=";
        case Token::TK_AND: return "&&";
        case Token::TK_OR: return "||";
        case Token::TK_IMPLIES: return "==>";
        case Token::TK_RANGE: return "..";
        default: break;
    }
    if (!t.id.empty()) return t.id;
    return t.type > 32 && t.type < 127 ? string(1, (char)t.type) : "?";
}

// The source text of the tokens, with any white space as one space.
string tokens_text(const vector<Token> &tokens, int from, int to) {
    string text;
    int end = 0;
    for (int i = from; i < to; ++i) {
        string word = token_text(tokens[i]);
        if (i > from && (tokens[i].line != tokens[i - 1].line || tokens[i].column > end)) text += " ";
        text += word;
        end = tokens[i].column + (int)word.size();
    }
    return text;
}

// The clause after the keyword at _pos, up to ';'.
SpecClause Parser::take_clause(vector<Token> &tokens, const ClauseScope &scope) {
    SpecClause clause;
    clause.location = tokens[_pos].location();
    int start = ++_pos;
    while (tokens[_pos].type != (Token::Type)';') {
        if (tokens[_pos].type == Token::TK_EOF || tokens[_pos].type == (Token::Type)'{' || tokens[_pos].type == (Token::Type)'}')
            throw ParseError("expected ';'", tokens[_pos]);
        _pos++;
    }
    clause.tokens.assign(tokens.begin() + start, tokens.begin() + _pos);
    Token end = tokens[_pos++];
    end.type = Token::TK_EOF;
    clause.tokens.push_back(end);
    clause.tokens.push_back(end); // the parser looks one token ahead
    clause.text = tokens_text(clause.tokens, 0, (int)clause.tokens.size() - 2);
    ClauseScope unused = scope;
    parse_clause(clause, unused); // report mistakes even when nothing uses it
    return clause;
}

Expression *Parser::parse_clause(const SpecClause &clause, ClauseScope &scope) {
    auto tokens = clause.tokens;
    int saved = _pos;
    _pos = 0;
    _clause = &scope;
    Expression *exp;
    try {
        exp = parse_expression(tokens);
        if (!exp || tokens[_pos].type != Token::TK_EOF) throw ParseError("expected an expression and ';'", tokens[_pos]);
        reject_ambiguous_states();
    } catch (...) {
        _clause = nullptr;
        throw;
    }
    _clause = nullptr;
    _pos = saved;
    return exp;
}

// forall i in low..high : condition
// `forall` and `exists` are only special before a name and `in`, so they can
// still be the names of parameters and functions.
Expression *Parser::parse_quantifier(vector<Token> &tokens) {
    ClauseScope &scope = *_clause;
    const Token word = tokens[_pos], name = tokens[_pos + 1];
    if ((word.id != "forall" && word.id != "exists") || name.type != Token::TK_ID || tokens[_pos + 2].type != Token::TK_ID ||
        tokens[_pos + 2].id != "in") return nullptr;
    auto fail = [&](const string &code, const string &message, const Token &at) { throw ParseError("error[" + code + "]: " + message, at); };
    if (scope.kind == ContractSt::INVARIANT) fail("invariant.expression", "an invariant cannot use '" + word.id + "'", word);
    if (scope.in_old) fail("contract.name", "'" + word.id + "' cannot be used in 'old'", word);
    if (scope.names.count(name.id) || scope.bound.count(name.id) || name.id == "result" || name.id == "old")
        fail("contract.name", "'" + name.id + "' already has a meaning here; use another name", name);
    _pos += 3;
    auto part = [&](Expression *exp, const string &what) {
        if (!exp) throw ParseError("expected " + what + "; write '" + word.id + " " + name.id + " in low..high : condition'", tokens[_pos]);
        return exp;
    };
    auto expect = [&](Token::Type type, const string &text) {
        if (consume(tokens, type).type == Token::NONE) part(nullptr, "'" + text + "'");
    };
    auto low = part(parse_add(tokens), "the first number");
    expect(Token::TK_RANGE, "..");
    auto high = part(parse_add(tokens), "the end of the range");
    expect((Token::Type)':', ":");
    const string id = name.id + "$q" + to_string(_quantifier_count++);
    scope.bound[name.id] = id;
    auto body = part(parse_expression(tokens), "a condition");
    scope.bound.erase(name.id);
    return new QuantifierExp(word.id == "forall", name.id, id, low, high, body);
}

// Names that mean something else in a clause. Returns null for the rest.
Expression *Parser::parse_clause_name(vector<Token> &tokens) {
    ClauseScope &scope = *_clause;
    const Token token = tokens[_pos];
    auto fail = [&](const string &code, const string &message) { throw ParseError("error[" + code + "]: " + message, token); };
    bool invariant = scope.kind == ContractSt::INVARIANT;
    if (token.type == Token::KW_THIS) {
        if (!scope.has_this) fail("contract.name", "'this' cannot be used here");
        if (scope.is_trait && !(tokens[_pos + 1].type == (Token::Type)'.' && tokens[_pos + 2].type == Token::TK_ID &&
                                tokens[_pos + 3].type == (Token::Type)'('))
            fail("contract.trait_field", "the contract of a trait can only use 'this' to call its methods");
        return nullptr;
    }
    if (token.type != Token::TK_ID) return nullptr;
    if (auto quantifier = parse_quantifier(tokens)) return quantifier;
    auto bound = scope.bound.find(token.id);
    if (bound != scope.bound.end() && tokens[_pos + 1].type != (Token::Type)'(') {
        if (scope.in_old) fail("contract.name", "'" + token.id + "' cannot be used in 'old', whose value is saved once before the call");
        _pos++;
        return new Variable(bound->second);
    }
    bool named = scope.names.count(token.id) || (token.id == "result" && scope.has_result);
    if (!named && !_flows.empty())
        if (auto state = parse_clause_state(tokens)) return state;
    if (invariant) fail("invariant.expression", "'" + token.id + "' cannot be used; an invariant can only use the fields of 'this'");
    if (tokens[_pos + 1].type == (Token::Type)'(') {
        if (_struct_defs.count(token.id) || _class_defs.count(token.id))
            fail("contract.impure", "a contract cannot create an object");
        if (token.id != "old" || (scope.kind != ContractSt::ENSURES && _defined_functions.count("old"))) return nullptr;
        if (!scope.has_old || scope.in_old) fail("contract.name", "'old' cannot be used here");
        int start = _pos;
        _pos += 2;
        scope.in_old = true;
        auto value = parse_expression(tokens);
        scope.in_old = false;
        if (!value || consume(tokens, (Token::Type)')').type == Token::NONE)
            throw ParseError("expected one expression in 'old'", tokens[_pos]);
        string name = "old$" + to_string(_old_count++);
        auto declaration = new DeclVarSt(new InitializedDeclVar(name, VarType::INFERRED, true, value));
        declaration->location = token.location();
        scope.olds.push_back(declaration);
        scope.shown[name] = tokens_text(tokens, start, _pos);
        return new Variable(name);
    }
    auto parameter = scope.names.find(token.id);
    if (parameter != scope.names.end()) {
        _pos++;
        scope.shown[parameter->second] = token.id;
        return new Variable(parameter->second);
    }
    if (token.id != "result") fail("contract.name", "'" + token.id + "' is not a parameter");
    if (!scope.has_result || scope.in_old) fail("contract.name", "'result' cannot be used here");
    _pos++;
    scope.shown["result$"] = "result";
    return new Variable("result$");
}

// What a clause of `method` can use. The parameters stand for themselves.
Parser::ClauseScope Parser::clause_scope(ContractSt::Kind kind, const SpecDef &spec, const SpecMethod &method) {
    ClauseScope scope;
    scope.kind = kind;
    bool constructor = &method == &spec.constructor;
    bool ensures = kind == ContractSt::ENSURES;
    scope.has_this = spec.kind != SpecDef::FUNCTION && !(constructor && !ensures);
    scope.is_trait = spec.kind == SpecDef::TRAIT;
    if (scope.has_this) scope.self = spec.name;
    if (kind == ContractSt::INVARIANT) return scope;
    scope.has_old = ensures && !constructor;
    scope.has_result = ensures && !constructor && method.signature->has_ret_type;
    if (scope.has_result) scope.types["result"] = method.signature->ret_type_info;
    for (auto parameter : method.signature->params) {
        scope.names[parameter->getId()] = parameter->getId();
        scope.types[parameter->getId()] = parameter->getTypeInfo();
    }
    return scope;
}

// ===== Weaving =====

void Parser::add_checks(vector<Statement *> &out, const vector<SpecClause> &clauses, ClauseScope &scope, const Checked &checked) {
    for (auto &clause : clauses) {
        auto check = new ContractSt(scope.kind, parse_clause(clause, scope));
        check->location = clause.location;
        check->target = checked.target;
        check->clause = clause.text;
        check->related = checked.location;
        check->shown = scope.shown;
        out.push_back(check);
        g_contracts.active = true;
    }
}

static void append(vector<ContractSt *> &out, const vector<Statement *> &checks, size_t from = 0) {
    for (size_t i = from; i < checks.size(); ++i) out.push_back(static_cast<ContractSt *>(checks[i]));
}

static vector<Expression *> forwarded(const vector<DeclVar *> &params) {
    vector<Expression *> args;
    for (auto param : params) args.push_back(new Variable(param->getId()));
    return args;
}

// { if (evaluating a contract) return inner(...);
//   invariants; requires; save old values; let result = inner(...); ensures; invariants; return result; }
Statement *Parser::checked_body(const Checked &checked, const vector<pair<const SpecDef *, const SpecMethod *>> &specs,
                                const vector<SpecClause> &invariants, const string &inner) {
    vector<Statement *> before, olds, after;
    ClauseScope invariant;
    invariant.kind = ContractSt::INVARIANT;
    invariant.has_this = true;
    invariant.self = checked.self;
    add_checks(before, invariants, invariant, checked);
    auto &contract = _contracts[checked.target];
    contract.self = checked.self;
    contract.params = checked.params;
    append(contract.entry, before);
    size_t first = before.size();
    for (auto &spec : specs) {
        auto &declared = spec.second->signature->params;
        auto scope_for = [&](ContractSt::Kind kind) {
            auto scope = clause_scope(kind, *spec.first, *spec.second);
            // A trait and its impl may use other parameter names.
            for (size_t i = 0; i < declared.size(); ++i) scope.names[declared[i]->getId()] = checked.params[i]->getId();
            return scope;
        };
        auto requires_ = scope_for(ContractSt::REQUIRES), ensures = scope_for(ContractSt::ENSURES);
        add_checks(before, spec.second->requires_, requires_, checked);
        add_checks(after, spec.second->ensures, ensures, checked);
        olds.insert(olds.end(), ensures.olds.begin(), ensures.olds.end());
        if (!spec.second->requires_.empty()) g_contracts.required.insert(checked.name);
    }
    append(contract.requires_, before, first);
    append(contract.ensures, after);
    contract.olds.insert(contract.olds.end(), olds.begin(), olds.end());
    first = after.size();
    add_checks(after, invariants, invariant, checked);
    append(contract.exit, after, first);

    auto call = [&]() -> Expression * {
        if (checked.self.empty()) return new CallFuncExp(inner, forwarded(checked.params));
        auto method = new CallMethodExp(new ThisExpr(), checked.name, forwarded(checked.params));
        method->target = inner;
        return method;
    };
    // The value is not converted to a narrower type than the caller would see.
    auto &r = checked.result;
    VarType type = r.ret_type == VarType::CHAR || r.ret_type == VarType::INT ? VarType::LONG :
                   r.ret_type == VarType::FLOAT ? VarType::DOUBLE : r.ret_type;
    auto info = r.ret_type_info;
    info.base_type = type;
    auto run = [&](const string &name) {
        return new DeclVarSt(new InitializedDeclVar(name, type, true, call(), r.ret_type_name, r.is_ret_nullable, info));
    };
    vector<Statement *> body{new IfSt(new InContractExp(),
        new Block({run("inner$"), new ReturnSt(new Variable("inner$"))}), nullptr)};
    body.insert(body.end(), before.begin(), before.end());
    if (!olds.empty()) {
        body.push_back(new ContractModeSt(true));
        body.insert(body.end(), olds.begin(), olds.end());
        body.push_back(new ContractModeSt(false));
    }
    body.push_back(run("result$"));
    body.insert(body.end(), after.begin(), after.end());
    body.push_back(new ReturnSt(new Variable("result$")));
    return new Block(body);
}

void Parser::weave_type(const string &type, const vector<const SpecDef *> &specs) {
    bool is_struct = g_struct_defs.count(type) > 0;
    auto &methods = is_struct ? g_struct_defs.at(type).methods : g_class_defs.at(type).methods;
    static const vector<SpecClause> none;
    const vector<SpecClause> *invariants = &none;
    for (auto spec : specs)
        if (spec->kind == SpecDef::TYPE) {
            invariants = &spec->invariants;
            weave_constructor(type, *spec);
        }

    auto find_function = [&](const string &name) {
        for (size_t i = 0; i < _functions.size(); ++i) if (_functions[i]->getName() == name) return i;
        throw CompileError(("missing function " + name).c_str());
    };
    // Set the body of a method, or add one that is only called directly.
    auto set_body = [&](MethodInfo *method, Statement *body) {
        method->body = body;
        if (is_struct) _functions[find_function(type + "." + method->name)]->setBody(body);
    };
    auto add = [&](const MethodInfo *original, const string &name, Statement *body, bool generated) {
        auto method = new MethodInfo(*original);
        method->name = name;
        method->body = body;
        method->generated = generated;
        method->vtable_index = -1;
        methods[name] = method;
        if (!is_struct) return;
        auto source = _functions[find_function(type + "." + original->name)];
        auto function = new Function(type + "." + name, original->params, body, source->getRetType(),
                                     source->getRetStructName(), true, source->isRetNullable());
        function->setReceiverStruct(type);
        function->setReturnTypeInfo(original->ret_type_info);
        function->location = original->location;
        function->generated = generated;
        _functions.push_back(function);
    };

    vector<MethodInfo *> originals;
    for (auto &entry : methods) originals.push_back(entry.second);
    for (auto method : originals) {
        vector<pair<const SpecDef *, const SpecMethod *>> clauses;
        for (int pass = 0; pass < 2; ++pass) // those of the trait come first
            for (auto spec : specs) {
                string trait = spec->kind == SpecDef::TRAIT ? spec->name : spec->trait;
                if (trait != method->trait || (spec->kind == SpecDef::TRAIT) != (pass == 0)) continue;
                for (auto &item : spec->methods)
                    if (item.signature->name == method->name && !(item.requires_.empty() && item.ensures.empty()))
                        clauses.push_back({spec, &item});
            }
        if (clauses.empty() && invariants->empty()) continue;
        Checked checked;
        checked.target = type + "." + method->name;
        checked.location = method->location;
        checked.params = method->params;
        checked.result = *method;
        checked.self = type;
        checked.name = method->name;
        Statement *original = method->body;
        string body = method->name + "$body", self = method->name + "$self";
        add(method, body, original, false);
        if (invariants->empty()) {
            set_body(method, checked_body(checked, clauses, none, body));
        } else {
            // Calls on `this` go to the inner checks, which skip the invariants.
            if (!clauses.empty()) add(method, self, checked_body(checked, clauses, none, body), true);
            set_body(method, checked_body(checked, {}, *invariants, clauses.empty() ? body : self));
        }
        method->generated = true;
        if (is_struct) _functions[find_function(type + "." + method->name)]->generated = true;
        _unweave.push_back([=, &methods]() {
            method->body = original;
            method->generated = false;
            methods.erase(body);
            methods.erase(self);
            if (is_struct)
                for (auto function : _functions)
                    if (function->getName() == type + "." + method->name) function->setBody(original);
        });
    }
}

void Parser::weave_constructor(const string &type, const SpecDef &spec) {
    if (spec.invariants.empty() && spec.constructor.requires_.empty() && spec.constructor.ensures.empty()) return;
    auto &constructor = g_struct_defs.count(type) ? g_struct_defs.at(type).constructor : g_class_defs.at(type).constructor;
    auto previous = constructor;
    constructor = previous ? new ConstructorInfo(*previous) : new ConstructorInfo{{}, new Block({}), {}, true};
    _unweave.push_back([&constructor, previous]() { constructor = previous; });

    Checked checked;
    checked.target = type + ".constructor";
    checked.location = g_struct_defs.count(type) ? g_struct_defs.at(type).location : g_class_defs.at(type).location;
    vector<Statement *> body, before, after;
    if (spec.constructor.signature) {
        auto &declared = spec.constructor.signature->params;
        auto requires_ = clause_scope(ContractSt::REQUIRES, spec, spec.constructor);
        auto ensures = clause_scope(ContractSt::ENSURES, spec, spec.constructor);
        for (size_t i = 0; i < declared.size(); ++i) {
            auto param = constructor->param_decls[i];
            requires_.names[declared[i]->getId()] = param->getId();
            ensures.names[declared[i]->getId()] = param->getId() + "$in";
            if (spec.constructor.ensures.empty()) continue;
            // The body may assign to the parameter.
            body.push_back(new DeclVarSt(new InitializedDeclVar(param->getId() + "$in", param->getType(), true,
                new Variable(param->getId()), param->getStructName(), param->isNullable(), param->getTypeInfo())));
        }
        add_checks(before, spec.constructor.requires_, requires_, checked);
        add_checks(after, spec.constructor.ensures, ensures, checked);
        if (!before.empty()) g_contracts.required.insert(type);
    }
    auto &info = _contracts[checked.target];
    info.self = type;
    info.params = constructor->param_decls;
    append(info.requires_, before);
    append(info.ensures, after);
    ClauseScope invariant;
    invariant.kind = ContractSt::INVARIANT;
    invariant.has_this = true;
    invariant.self = type;
    size_t first = after.size();
    add_checks(after, spec.invariants, invariant, checked);
    append(info.exit, after, first);
    if (!before.empty()) body.insert(body.begin(), new ContractBlock(before));
    body.push_back(constructor->body);
    if (!after.empty()) body.push_back(new ContractBlock(after, true));
    constructor->body = new Block(body);
}

void Parser::weave_function(const SpecDef &spec) {
    auto &item = spec.methods[0];
    if (item.requires_.empty() && item.ensures.empty()) return;
    for (size_t i = 0; i < _functions.size(); ++i) {
        auto function = _functions[i];
        if (function->isImport() || function->getName() != spec.name) continue;
        Checked checked;
        checked.target = checked.name = spec.name;
        checked.location = function->location;
        checked.params = function->getArgs();
        checked.result.ret_type = function->getRetType();
        checked.result.ret_type_name = function->getRetStructName();
        checked.result.ret_type_info = function->getReturnTypeInfo();
        checked.result.is_ret_nullable = function->isRetNullable();
        auto original = function->getBody();
        auto body = new Function(spec.name + "$body", function->getArgs(), original, function->getRetType(),
                                 function->getRetStructName(), function->hasExplicitRetType(), function->isRetNullable());
        body->setReturnTypeInfo(function->getReturnTypeInfo());
        body->location = function->location;
        function->setBody(checked_body(checked, {{&spec, &item}}, {}, body->getName()));
        function->generated = true;
        _functions.insert(_functions.begin() + i, body);
        _unweave.push_back([=]() { function->setBody(original); function->generated = false; });
        return;
    }
}

void Parser::weave_contracts() {
    map<string, vector<const SpecDef *>> types;
    for (auto &spec : _specs) {
        if (spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL) types[spec.name].push_back(&spec);
        if (spec.kind == SpecDef::TRAIT) {
            for (auto &entry : g_class_defs) if (entry.second.traits.count(spec.name)) types[entry.first].push_back(&spec);
            for (auto &entry : g_struct_defs) if (entry.second.traits.count(spec.name)) types[entry.first].push_back(&spec);
        }
        for (auto &clause : spec.invariants) {
            ClauseScope scope;
            scope.kind = ContractSt::INVARIANT;
            scope.has_this = true;
            scope.self = spec.name;
            collect_invariant_fields(parse_clause(clause, scope), spec.name, clause.location);
        }
    }
    for (auto &entry : types) weave_type(entry.first, entry.second);
    for (auto &spec : _specs) if (spec.kind == SpecDef::FUNCTION) weave_function(spec);
    // What a call through `any Trait` relies on.
    for (auto &spec : _specs) {
        if (spec.kind != SpecDef::TRAIT) continue;
        for (auto &item : spec.methods) {
            if (item.requires_.empty() && item.ensures.empty()) continue;
            Checked checked;
            checked.target = spec.name + "." + item.signature->name;
            checked.params = item.signature->params;
            vector<Statement *> before, after;
            auto requires_ = clause_scope(ContractSt::REQUIRES, spec, item), ensures = clause_scope(ContractSt::ENSURES, spec, item);
            add_checks(before, item.requires_, requires_, checked);
            add_checks(after, item.ensures, ensures, checked);
            auto &info = _contracts[checked.target];
            info.self = spec.name;
            info.params = checked.params;
            append(info.requires_, before);
            append(info.ensures, after);
            info.olds = ensures.olds;
        }
    }
}

// ===== Summary =====

void ContractCounts::add(const ContractCounts &o) {
    proved += o.proved; overflow += o.overflow; unproved += o.unproved; violated += o.violated;
    functions += o.functions; without += o.without;
}

string ContractCounts::text() const {
    string out = "none";
    if (clauses()) {
        out = to_string(proved) + " proved, " + to_string(unproved) + " unproved, " + to_string(overflow) +
              " may overflow, " + to_string(violated) + " violated (" + to_string(percent()) + "% proved)";
    }
    if (functions) out += "; " + to_string(without) + " of " + to_string(functions) + (functions == 1 ? " function" : " functions") + " without a contract";
    return out;
}

string ContractCounts::json() const {
    string out = "\"proved\":" + to_string(proved) + ",\"unproved\":" + to_string(unproved) + ",\"overflow\":" + to_string(overflow) +
                 ",\"violated\":" + to_string(violated);
    if (clauses()) out += ",\"percent\":" + to_string(percent());
    return out + ",\"functions\":" + to_string(functions) + ",\"withoutContract\":" + to_string(without);
}

string ContractSummary::json() const {
    string list; // the names are identifiers
    for (auto &unit : units) list += (list.empty() ? "{" : ",{") + ("\"name\":\"" + unit.first) + "\"," + unit.second.json() + "}";
    return "{\"code\":\"contract.summary\",\"severity\":\"info\",\"message\":\"contracts: " + total.text() + "\",\"contracts\":{" +
           total.json() + ",\"units\":[" + list + "]}}";
}

void Parser::find_units() {
    for (auto function : _functions)
        if (!function->isImport() && !function->generated && function->getReceiverStruct().empty() && function->getName() != "main")
            _units[function->getName()].insert(function->getName());
    auto add = [&](const string &type, const map<string, MethodInfo *> &methods, const ConstructorInfo *constructor) {
        auto &unit = _units[type];
        if (constructor) unit.insert(type + ".constructor");
        for (auto &method : methods)
            if (method.second->class_name == type && method.second->body) unit.insert(type + "." + method.first);
    };
    for (auto &entry : g_class_defs) if (!entry.second.is_trait) add(entry.first, entry.second.methods, entry.second.constructor);
    for (auto &entry : g_struct_defs) add(entry.first, entry.second.methods, entry.second.constructor);
}

// A clause counts once, where it is written.
void Parser::summarize_contracts() {
    _summary.verified = true;
    auto count = [&](const string &unit, const vector<SpecClause> &clauses) {
        for (auto &clause : clauses) {
            auto proof = _proofs.find(clause.location);
            if (proof == _proofs.end()) continue; // nothing has to satisfy it
            auto &counts = _summary.units[unit];
            (proof->second == Proof::PROVED ? counts.proved : proof->second == Proof::OVERFLOW_ ? counts.overflow :
             proof->second == Proof::UNPROVED ? counts.unproved : counts.violated)++;
        }
    };
    for (auto &spec : _specs) {
        count(spec.name, spec.invariants);
        count(spec.name, spec.constructor.requires_);
        count(spec.name, spec.constructor.ensures);
        for (auto &method : spec.methods) { count(spec.name, method.requires_); count(spec.name, method.ensures); }
    }
    for (auto &unit : _units)
        for (auto &function : unit.second) {
            auto &counts = _summary.units[unit.first];
            counts.functions++;
            if (!_contracts.count(function)) counts.without++;
        }
    for (auto &unit : _summary.units) _summary.total.add(unit.second);
}

// An invariant can only use what changes through `this`: the fields, those of
// struct values in them, and the length of arrays.
void Parser::collect_invariant_fields(const Expression *exp, const string &type, const string &location) {
    auto fail = [&](const string &message) {
        throw CompileError(((location.empty() ? "" : location + ": ") + "error[invariant.expression]: " + message).c_str());
    };
    if (!exp) return;
    if (dynamic_cast<const ThisExpr *>(exp)) fail("'this' can only be used to read a field in an invariant");
    if (dynamic_cast<const CallMethodExp *>(exp) || dynamic_cast<const ArrayIndex *>(exp) ||
        dynamic_cast<const AsExp *>(exp) || dynamic_cast<const ArrayLiteralExp *>(exp))
        fail("an invariant can only use the fields of 'this' and the length of arrays");
    if (auto member = dynamic_cast<const MemberAccess *>(exp)) {
        vector<string> path;
        const Expression *root = member;
        while (auto m = dynamic_cast<const MemberAccess *>(root)) {
            path.insert(path.begin(), m->getMember());
            root = m->getObject();
        }
        if (!dynamic_cast<const ThisExpr *>(root)) fail("an invariant can only use the fields of 'this'");
        _invariant_fields[type].insert(path[0]);
        string owner = type;
        for (size_t i = 0; i < path.size(); ++i) {
            auto &fields = g_struct_defs.count(owner) ? g_struct_defs.at(owner).fields : g_class_defs.at(owner).fields;
            const FieldInfo *field = nullptr;
            for (auto &f : fields) if (f.name == path[i]) field = &f;
            if (!field) return; // reported by the type checker
            if (field->is_weak) fail("weak field '" + path[i] + "' can change at any time, so an invariant cannot use it");
            if (i + 1 == path.size()) return;
            if (field->type == VarType::ARRAY && path[i + 1] == "length" && i + 2 == path.size()) return;
            if (field->type != VarType::STRUCT) fail("an invariant cannot use the fields of another object");
            owner = field->struct_name;
        }
    }
    for (auto child : exp->children()) collect_invariant_fields(child, type, location);
}

// ===== example =====

void Parser::parse_example(vector<Token> &tokens) {
    _pos = 1;
    Token name = consume(tokens, Token::TK_RAWSTRING);
    if (name.type == Token::NONE) throw ParseError("expected the name of the example", tokens[_pos]);
    _in_example = true;
    _example = name.id;
    _expect_count = 0;
    auto body = parse_block(tokens);
    _in_example = false;
    if (!body) throw ParseError("expected '{'", tokens[_pos]);
    if (!_expect_count) throw ParseError("error[example.no_expect]: example \"" + name.id + "\" has no 'expect'", tokens[0]);
    auto function = new Function("example$" + to_string(_examples.size()), {}, body);
    function->label = name.id;
    function->location = tokens[0].location();
    _examples.push_back(function);
}

// expect Expression ;
Statement *Parser::parse_expect(vector<Token> &tokens) {
    int start = ++_pos;
    auto exp = parse_expression(tokens);
    if (!exp) throw ParseError("expected an expression after 'expect'", tokens[_pos]);
    auto check = new ContractSt(ContractSt::EXPECT, exp);
    check->clause = tokens_text(tokens, start, _pos);
    check->target = _example;
    if (consume(tokens, (Token::Type)';').type == Token::NONE) throw ParseError("expected ';'", tokens[_pos]);
    _expect_count++;
    return check;
}
