#include <fstream>
#include <filesystem>
#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "../include/verify.hpp"
#include "../include/typechecker.hpp"
#include "../include/utils.hpp"

namespace fs = std::filesystem;

static bool is_type_keyword(Token::Type t) {
    return t == Token::KW_INT || t == Token::KW_CHAR || t == Token::KW_LONG ||
           t == Token::KW_FLOAT || t == Token::KW_DOUBLE || t == Token::KW_STRING || t == Token::KW_POINTER;
}

static VarType token_to_vartype(Token::Type t) {
    switch (t) {
        case Token::KW_CHAR:   return VarType::CHAR;
        case Token::KW_INT:    return VarType::INT;
        case Token::KW_LONG:   return VarType::LONG;
        case Token::KW_FLOAT:  return VarType::FLOAT;
        case Token::KW_DOUBLE: return VarType::DOUBLE;
        case Token::KW_STRING: return VarType::STRING;
        case Token::KW_POINTER: return VarType::POINTER;
        default:               return VarType::LONG;
    }
}

static bool is_dorothy_import(const string &path) {
    return (path.size() >= 8 && path.substr(path.size() - 8) == ".dorothy");
}

static bool is_spec_file(const string &file) {
    static const string suffix = ".spec.dorothy";
    return file.size() >= suffix.size() && file.compare(file.size() - suffix.size(), suffix.size(), suffix) == 0;
}

string Parser::resolve_path(const string &path, const string &base_dir) {
    fs::path p(path);
    if (p.is_absolute()) {
        if (fs::exists(p)) {
            return fs::weakly_canonical(p).string();
        }
        return path;
    }
    if (!base_dir.empty()) {
        fs::path candidate = fs::path(base_dir) / p;
        if (fs::exists(candidate)) {
            return fs::weakly_canonical(candidate).string();
        }
    }
    if (fs::exists(p)) {
        return fs::weakly_canonical(p).string();
    }
    if (!base_dir.empty()) {
        return (fs::path(base_dir) / p).string();
    }
    return p.string();
}

void Parser::import_dorothy_file(const string &file_path, const string &base_dir, Token import_tok) {
    string resolved = resolve_path(file_path, base_dir);
    if (!fs::exists(resolved)) {
        throw ParseError("cannot open file: " + file_path, import_tok);
    }
    string canonical_path = fs::weakly_canonical(fs::path(resolved)).string();
    if (_loaded_files.count(canonical_path)) {
        // Already loaded, skip to avoid circular/duplicate imports
        return;
    }
    _loaded_files.insert(canonical_path);

    std::ifstream ifs(canonical_path);
    if (!ifs.is_open()) {
        throw ParseError("cannot open file: " + file_path, import_tok);
    }
    string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    Lexer lexer;
    auto tokens = lexer.lex(content, display_path(canonical_path));

    string next_base_dir = fs::path(canonical_path).parent_path().string();
    parse_top_level(tokens, next_base_dir);
}

void Parser::parse_top_level(vector<Token> &tokens, const string &base_dir) {
    int saved_pos = _pos;
    string saved_base_dir = _base_dir;
    _pos = 0;
    _base_dir = base_dir;
    tokens.push_back(tokens.back()); // the parser looks one token ahead, also at the end of the file

    // Pre-scan for forward references of struct and class names
    for (int i = 0; i < (int)tokens.size(); i++) {
        if (tokens[i].type == Token::KW_ABSTRACT || tokens[i].type == Token::KW_OVERRIDE || tokens[i].type == Token::KW_SUPER)
            throw ParseError(string("error[removed.keyword]: '") +
                             (tokens[i].type == Token::KW_ABSTRACT ? "abstract" : tokens[i].type == Token::KW_OVERRIDE ? "override" : "super") +
                             "' was removed; use 'trait' and 'impl'", tokens[i]);
        auto keyword = tokens[i].type;
        bool in_spec = i > 0 && tokens[i - 1].type == Token::TK_ID && tokens[i - 1].id == "spec";
        if ((keyword == Token::KW_CLASS || keyword == Token::KW_STRUCT || (keyword == Token::KW_TRAIT && !in_spec)) &&
            i + 1 < (int)tokens.size() && tokens[i + 1].type == Token::TK_ID) {
            if (find_flow(tokens[i + 1].id)) throw ParseError("redefinition of type '" + tokens[i + 1].id + "'", tokens[i + 1]);
            declare_type(tokens[i + 1].id, keyword, in_spec);
        }
        // The states can be used anywhere in the file, so they are needed now.
        if (in_spec && keyword == Token::TK_ID && tokens[i].id == "flow") {
            _pos = i - 1;
            parse_flow(tokens);
            i = _pos - 1;
            _pos = 0;
        }
    }

    while (consume(tokens, Token::TK_EOF).type == Token::NONE) {
        if (tokens[_pos].type == Token::KW_STRUCT) {
            parse_struct_def(tokens);
        } else if (tokens[_pos].type == Token::KW_TRAIT) {
            parse_trait_def(tokens);
        } else if (at_word(tokens, "spec") && tokens[_pos + 1].type == Token::TK_ID && tokens[_pos + 1].id == "flow") {
            bool has_body;
            take_method(tokens, has_body); // already parsed
        } else if (at_word(tokens, "spec") && tokens[_pos + 1].type == Token::TK_ID && tokens[_pos + 1].id == "relation") {
            parse_relation(tokens);
        } else if (at_word(tokens, "spec") || at_word(tokens, "stereotype")) {
            take_spec(tokens);
        } else if (at_word(tokens, "example")) {
            if (tokens[_pos + 1].type != Token::TK_RAWSTRING)
                throw ParseError("expected the name of the example", tokens[_pos + 1]);
            bool has_body;
            _example_tokens.push_back(take_method(tokens, has_body));
        } else if (is_spec_file(tokens[_pos].file) &&
                   (tokens[_pos].type == Token::KW_IMPL || tokens[_pos].type == Token::KW_FUNC)) {
            throw ParseError("error[spec.implementation]: a .spec.dorothy file cannot contain 'impl' or functions", tokens[_pos]);
        } else if (tokens[_pos].type == Token::KW_IMPL) {
            parse_impl(tokens);
        } else if (tokens[_pos].type == Token::KW_CLASS) {
            parse_class_def(tokens);
        } else if (tokens[_pos].type == Token::KW_IMPORT &&
                   _pos + 1 < (int)tokens.size() &&
                   tokens[_pos + 1].type == Token::TK_RAWSTRING &&
                   is_dorothy_import(tokens[_pos + 1].id)) {
            Token import_tok = consume(tokens, Token::KW_IMPORT);
            Token path_tok = consume(tokens, Token::TK_RAWSTRING);
            if (consume(tokens, (Token::Type)';').type == Token::NONE) {
                throw ParseError("expected ';' after import path", tokens[_pos]);
            }
            import_dorothy_file(path_tok.id, _base_dir, import_tok);
        } else {
            Function *func = parse_function(tokens);
            if (!func->isImport()) {
                const string &name = func->getName();
                if (_defined_functions.count(name)) {
                    if (name == "main") {
                        throw ParseError("multiple definition of 'main' function", tokens[_pos]);
                    } else {
                        throw ParseError("multiple definition of function '" + name + "'", tokens[_pos]);
                    }
                }
                _defined_functions.insert(name);
            }
            _functions.push_back(func);
        }
    }

    _pos = saved_pos;
    _base_dir = saved_base_dir;
}

// Make a type known before its definition is parsed. A spec makes it known too,
// so other declarations can use a type that is not implemented yet; what the
// program itself declares takes its place.
void Parser::declare_type(const string &name, Token::Type keyword, bool in_spec) {
    bool known = _class_defs.count(name) || _struct_defs.count(name);
    if (in_spec) {
        if (known) return;
        _spec_types.insert(name);
    } else if (_spec_types.erase(name)) {
        _class_defs.erase(name);
        g_class_defs.erase(name);
        _struct_defs.erase(name);
        g_struct_defs.erase(name);
    }
    if (keyword == Token::KW_STRUCT) {
        if (_struct_defs.count(name)) return;
        StructDefInfo sdef;
        sdef.name = name;
        _struct_defs[name] = sdef;
        g_struct_defs[name] = sdef;
    } else if (!_class_defs.count(name)) {
        ClassDefInfo cdef;
        cdef.name = name;
        cdef.is_trait = keyword == Token::KW_TRAIT;
        _class_defs[name] = cdef;
        g_class_defs[name] = cdef;
    }
}

void Parser::reset() {
    _pos = 0;
    _current_class.clear();
    _struct_defs.clear();
    g_struct_defs.clear();
    _class_defs.clear();
    g_class_defs.clear();
    _functions.clear();
    _defined_functions.clear();
    _defined_types.clear();
    _spec_types.clear();
    _loaded_files.clear();
    _impls.clear();
    _traits.clear();
    _spec_tokens.clear();
    _specs.clear();
    _flows.clear();
    _relations.clear();
    _spec_fields.clear();
    _warnings.clear();
    _settings = SettingsFinder();
    _main_file.clear();
    _units.clear();
    _proofs.clear();
    _summary = ContractSummary();
    _z3 = proof::Z3Usage();
    _example_tokens.clear();
    _examples.clear();
    _invariant_fields.clear();
    _unweave.clear();
    _contracts.clear();
    _clause = nullptr;
    _in_example = false;
    _old_count = 0;
    g_contracts = ContractState();
}

void Parser::resolve_specs() {
    resolve_impls();
    collect_spec_fields();
    for (auto &tokens : _spec_tokens) {
        _pos = 0;
        _specs.push_back(parse_spec(tokens));
    }
}

void Parser::check_program() {
    // Report a mistake in the settings even when no type depends on them.
    for (auto &file : _loaded_files)
        if (auto settings = _settings.find(file)) { stereotype_rule(*settings); verify_rules(*settings); strict_setting(*settings); }
    resolve_specs();
    std::set<string> names;
    for (auto &tokens : _example_tokens) {
        if (!names.insert(tokens[0].file + "\n" + tokens[1].id).second)
            throw ParseError("error[example.duplicate]: this file already has an example \"" + tokens[1].id + "\"", tokens[1]);
        parse_example(tokens);
    }
    SpecChecker checker(_specs, _functions, _warnings, _settings);
    // A design can be compared with its flows and relations before it is implemented.
    auto design_errors = check_flow_specs();
    const StrictContracts strict(_settings, _main_file, _strict_contracts);
    for (auto it = _warnings.begin(); it != _warnings.end();) {
        if (it->code == "flow.unproved") strict.judge(*it, it->location);
        if (it->severity == "error") design_errors.push_back(*it);
        it = it->severity == "error" ? _warnings.erase(it) : it + 1;
    }
    if (!_relations.empty())
        for (auto &found : check_relations(_relations, _specs, spec_operations(), _warnings)) design_errors.push_back(found);
    for (auto &found : check_case_specs()) design_errors.push_back(found);
    try {
        checker.check_declarations(_require_spec);
    } catch (const SpecError &e) {
        design_errors.insert(design_errors.end(), e.diagnostics.begin(), e.diagnostics.end());
    }
    if (!design_errors.empty()) throw SpecError(design_errors);
    auto checked = _functions;
    checked.insert(checked.end(), _examples.begin(), _examples.end());
    check_names(checked);
    find_units();
    weave_contracts();
    checked = _functions;
    checked.insert(checked.end(), _examples.begin(), _examples.end());
    CodeRecord record;
    check_null_safety(checked, &record);
    if (_code_facts) write_code_facts(record.code, *_code_facts);
    checker.check_code(record, _invariant_fields);
    try {
        if (_verify)
            verify_contracts({checked, _contracts, record,
                              [&](const string &type, const string &name) { return checker.effects_of(type, name); },
                              _settings, strict, _warnings, _proofs, _z3});
    } catch (const SpecError &) {
        summarize_contracts();
        throw;
    }
    summarize_contracts();
    bool needed = false;
    for (auto &contract : _contracts)
        for (auto clauses : {&contract.second.requires_, &contract.second.ensures, &contract.second.entry, &contract.second.exit})
            for (auto clause : *clauses) needed = needed || clause->needed;
    // Without a clause to check, the program is the same as without contracts.
    if (_emit_runtime_checks && needed) {
        // A call on `this` skips the invariants, which may not hold until the
        // calling method ends.
        for (auto &call : record.self_calls) {
            if (!_invariant_fields.count(call.first)) continue;
            auto &methods = *methods_of(call.first);
            const string &name = call.second->getMethodName();
            if (methods.count(name + "$body"))
                call.second->target = name + (methods.count(name + "$self") ? "$self" : "$body");
        }
        return;
    }
    for (auto &undo : _unweave) undo();
    vector<Function *> original;
    for (auto function : _functions)
        if (function->getName().find('$') == string::npos) original.push_back(function);
    _functions = original;
    g_contracts = ContractState();
}

vector<Function *> Parser::parse(vector<Token> &tokens, const string &base_dir) {
    reset();
    _base_dir = base_dir;

    parse_top_level(tokens, base_dir);
    check_program();
    return _functions;
}

vector<Function *> Parser::parse_file(const string &filepath) {
    load_file(filepath);
    check_program();
    return _functions;
}

const vector<SpecDef> &Parser::parse_specs(const string &filepath) {
    load_file(filepath);
    resolve_specs();
    return _specs;
}

void Parser::load_file(const string &filepath) {
    fs::path p(filepath);
    if (!fs::exists(p)) {
        throw runtime_error("file not found: " + filepath);
    }
    string canonical_path = fs::weakly_canonical(p).string();
    reset();
    _main_file = canonical_path;
    _loaded_files.insert(canonical_path);

    std::ifstream ifs(canonical_path);
    if (!ifs.is_open()) {
        throw runtime_error("cannot open file: " + filepath);
    }
    string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    Lexer lexer;
    auto tokens = lexer.lex(content, display_path(canonical_path));

    string base_dir = p.parent_path().string();
    parse_top_level(tokens, base_dir);
}

Token Parser::parse_field(vector<Token> &tokens, TypeInfo &type) {
    consume(tokens, Token::KW_VAR);
    Token name = consume(tokens, Token::TK_ID);
    if (name.type == Token::NONE)
        throw ParseError("expected field name", tokens[_pos]);
    if (consume(tokens, (Token::Type)':').type == Token::NONE)
        throw ParseError("expected ':' in field declaration", tokens[_pos]);
    type = parse_type(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError("expected ';' after field declaration", tokens[_pos]);
    return name;
}

void Parser::parse_struct_def(vector<Token> &tokens) {
    consume(tokens, Token::KW_STRUCT);
    Token name_tok = consume(tokens, Token::TK_ID);
    if (name_tok.type == Token::NONE)
        throw ParseError("expected struct name", tokens[_pos]);

    string struct_name = name_tok.id;
    if (_defined_types.count(struct_name))
        throw ParseError("redefinition of type '" + struct_name + "'", name_tok);

    if (consume(tokens, (Token::Type)'{').type == Token::NONE)
        throw ParseError("expected '{' in struct definition", tokens[_pos]);

    StructDefInfo sdef;
    sdef.name = struct_name;
    sdef.location = name_tok.location();

    while (tokens[_pos].type != (Token::Type)'}') {
        if (tokens[_pos].type == Token::KW_VAR) {
            // field: var name: type;
            TypeInfo ti;
            Token fname = parse_field(tokens, ti);
            if (sdef.fieldIndex(fname.id) >= 0)
                throw ParseError("duplicate field '" + fname.id + "' in struct " + struct_name, fname);

            if (ti.is_array()) {
                string elem_name = ti.get_element_type().type_name.empty() ?
                    (ti.get_element_type().base_type == VarType::POINTER ? "pointer" :
                 ti.get_element_type().base_type == VarType::STRING ? "string" :
                     ti.get_element_type().base_type == VarType::INT ? "int" :
                     ti.get_element_type().base_type == VarType::DOUBLE ? "double" : "long")
                    : ti.get_element_type().type_name;
                string arr_type_name = "Array<" + elem_name + ">";
                sdef.fields.push_back({fname.id, VarType::ARRAY, arr_type_name, ti.is_nullable, ti});
            } else if (ti.base_type == VarType::STRUCT) {
                sdef.fields.push_back({fname.id, VarType::STRUCT, ti.type_name, false, ti});
            } else {
                sdef.fields.push_back({fname.id, ti.base_type, "", ti.is_nullable, ti});
            }
        } else if (tokens[_pos].type == Token::KW_CONSTRUCTOR) {
            // constructor(params) { body }
            if (sdef.constructor) {
                throw ParseError("duplicate constructor in struct " + struct_name, tokens[_pos]);
            }
            _pos++;
            auto params_decl = parse_declargs(tokens);
            for (auto *d : params_decl)
                if (d->getType() == VarType::STRUCT)
                    throw ParseError("struct types cannot be used as constructor parameters",
                                     tokens[_pos]);
            vector<pair<string, VarType>> params;
            for (auto *d : params_decl)
                params.push_back({d->getId(), d->getType()});
            auto body = parse_block(tokens);
            if (!body) throw ParseError("expected constructor body", tokens[_pos]);
            auto ci = new ConstructorInfo{params, body, params_decl};
            sdef.constructor = ci;
        } else if (tokens[_pos].type == Token::KW_FUNC) {
            reject_method(tokens, struct_name);
        } else {
            throw ParseError("expected field or constructor in struct body", tokens[_pos]);
        }
    }

    if (consume(tokens, (Token::Type)'}').type == Token::NONE)
        throw ParseError("expected '}' to close struct", tokens[_pos]);

    _struct_defs[struct_name] = sdef;
    g_struct_defs[struct_name] = sdef;
    _defined_types.insert(struct_name);
}

// Types hold data only: at `func` in the body of a class or struct.
void Parser::reject_method(const vector<Token> &tokens, const string &type_name) {
    if (tokens[_pos + 1].type == Token::KW_CONSTRUCTOR)
        throw ParseError("constructors must not use the 'func' keyword; use 'constructor(...)' instead", tokens[_pos + 1]);
    if (tokens[_pos + 1].id == type_name)
        throw ParseError("constructors must be declared with 'constructor(...)', not 'func " + type_name + "(...)'", tokens[_pos + 1]);
    throw ParseError("error[class.method]: method '" + tokens[_pos + 1].id + "' must be written in 'impl " + type_name + " { ... }'",
                     tokens[_pos]);
}

void Parser::parse_class_def(vector<Token> &tokens) {
    Token class_tok = consume(tokens, Token::KW_CLASS);
    if (class_tok.type == Token::NONE)
        throw ParseError("expected 'class'", tokens[_pos]);

    Token name_tok = consume(tokens, Token::TK_ID);
    if (name_tok.type == Token::NONE)
        throw ParseError("expected class name", tokens[_pos]);

    string class_name = name_tok.id;
    if (_defined_types.count(class_name))
        throw ParseError("redefinition of type '" + class_name + "'", name_tok);

    ClassDefInfo cdef;
    cdef.name = class_name;
    cdef.location = name_tok.location();

    if (tokens[_pos].type == (Token::Type)':')
        throw ParseError("error[class.inheritance]: class '" + class_name + "' cannot inherit; use a trait and 'impl Trait for " +
                         class_name + "'", tokens[_pos]);

    if (consume(tokens, (Token::Type)'{').type == Token::NONE)
        throw ParseError("expected '{' in class definition", tokens[_pos]);

    _class_defs[class_name] = cdef;
    g_class_defs[class_name] = cdef;
    _current_class = class_name;

    while (tokens[_pos].type != (Token::Type)'}' && tokens[_pos].type != Token::TK_EOF) {
        bool is_weak = false;
        if (tokens[_pos].type == Token::KW_WEAK) {
            // weak var fname: Class?;
            is_weak = true;
            _pos++;
            if (tokens[_pos].type != Token::KW_VAR)
                throw ParseError("expected 'var' after 'weak'", tokens[_pos]);
        }
        if (tokens[_pos].type == Token::KW_VAR) {
            // var fname: type;
            TypeInfo ti;
            Token fname = parse_field(tokens, ti);
            if (cdef.fieldIndex(fname.id) >= 0)
                throw ParseError("duplicate field '" + fname.id + "' in class " + class_name, fname);
            if (is_weak && is_trait_name(ti.type_name))
                throw ParseError("error[any.weak]: weak field '" + fname.id + "' cannot have an 'any' type", fname);
            if (is_weak && (ti.base_type != VarType::CLASS || !ti.is_nullable))
                throw ParseError("weak field '" + fname.id + "' must have a nullable class type", fname);

            if (ti.is_array()) {
                string elem_name = ti.get_element_type().type_name.empty() ?
                    (ti.get_element_type().base_type == VarType::POINTER ? "pointer" :
                 ti.get_element_type().base_type == VarType::STRING ? "string" :
                     ti.get_element_type().base_type == VarType::INT ? "int" :
                     ti.get_element_type().base_type == VarType::DOUBLE ? "double" : "long")
                    : ti.get_element_type().type_name;
                string arr_type_name = "Array<" + elem_name + ">";
                cdef.fields.push_back({fname.id, VarType::ARRAY, arr_type_name, ti.is_nullable, ti});
            } else if (ti.base_type == VarType::CLASS) {
                cdef.fields.push_back({fname.id, VarType::CLASS, ti.type_name, ti.is_nullable, ti, is_weak});
            } else if (ti.base_type == VarType::STRUCT) {
                cdef.fields.push_back({fname.id, VarType::STRUCT, ti.type_name, false, ti});
            } else {
                cdef.fields.push_back({fname.id, ti.base_type, "", ti.is_nullable, ti});
            }
        } else if (tokens[_pos].type == Token::KW_CONSTRUCTOR) {
            // constructor(params) { body }
            if (cdef.constructor) {
                throw ParseError("duplicate constructor in class '" + class_name + "'", tokens[_pos]);
            }
            _pos++;
            auto params_decl = parse_declargs(tokens);
            vector<pair<string, VarType>> params;
            for (auto *d : params_decl)
                params.push_back({d->getId(), d->getType()});
            auto body = parse_block(tokens);
            if (!body) throw ParseError("expected constructor body", tokens[_pos]);
            cdef.constructor = new ConstructorInfo{params, body, params_decl};
        } else if (tokens[_pos].type == Token::KW_FUNC) {
            reject_method(tokens, class_name);
        } else {
            throw ParseError("unexpected token in class body", tokens[_pos]);
        }
    }

    if (consume(tokens, (Token::Type)'}').type == Token::NONE)
        throw ParseError("expected '}' to close class", tokens[_pos]);

    _class_defs[class_name] = cdef;
    g_class_defs[class_name] = cdef;
    _defined_types.insert(class_name);
    _current_class.clear();
}

// ===== trait / impl =====

// Copy the tokens of the method at _pos, from `func` to its ';' or closing brace.
vector<Token> Parser::take_method(vector<Token> &tokens, bool &has_body) {
    vector<Token> method;
    int depth = 0;
    has_body = false;
    while (true) {
        const Token &token = tokens[_pos];
        if (token.type == Token::TK_EOF) throw ParseError("expected '}' to close the method", token);
        method.push_back(token);
        _pos++;
        if (token.type == (Token::Type)';' && depth == 0) break;
        if (token.type == (Token::Type)'{') { depth++; has_body = true; }
        if (token.type == (Token::Type)'}' && --depth <= 0) break;
    }
    Token end = Token::make_operator(Token::TK_EOF);
    end.line = method.back().line; end.column = method.back().column; end.file = method.back().file;
    method.push_back(end);
    method.push_back(end); // the parser looks one token ahead
    return method;
}

// func name(params) [-> type]
MethodInfo *Parser::parse_signature(vector<Token> &tokens, const string &type_name) {
    Token start = tokens[_pos];
    consume(tokens, Token::KW_FUNC);
    Token name = consume(tokens, Token::TK_ID);
    if (name.type == Token::NONE) throw ParseError("expected method name", tokens[_pos]);
    auto method = new MethodInfo();
    method->name = name.id;
    method->class_name = type_name;
    method->location = start.location();
    method->params = parse_declargs(tokens);
    method->ret_type = VarType::LONG;
    method->has_ret_type = tokens[_pos].type == Token::TK_ARROW || tokens[_pos].type == (Token::Type)':';
    if (consume(tokens, Token::TK_ARROW).type != Token::NONE ||
        consume(tokens, (Token::Type)':').type != Token::NONE)
        method->ret_type_info = parse_return_type(tokens, method->ret_type, method->ret_type_name,
                                                  method->is_ret_nullable);
    method->is_ret_nullable = method->is_ret_nullable || method->ret_type == VarType::POINTER;
    return method;
}

// A signature followed by a body or ';'.
MethodInfo *Parser::parse_method(vector<Token> &tokens, const string &type_name) {
    auto method = parse_signature(tokens, type_name);
    method->body = parse_block(tokens);
    if (!method->body && consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError("expected method body", tokens[_pos]);
    return method;
}

void Parser::parse_trait_def(vector<Token> &tokens) {
    consume(tokens, Token::KW_TRAIT);
    Token name = consume(tokens, Token::TK_ID);
    if (name.type == Token::NONE) throw ParseError("expected trait name", tokens[_pos]);
    if (_defined_types.count(name.id) || !_class_defs[name.id].is_trait)
        throw ParseError("redefinition of type '" + name.id + "'", name);
    if (tokens[_pos].type == (Token::Type)':')
        throw ParseError("error[trait.inheritance]: a trait cannot inherit from another one", tokens[_pos]);
    if (consume(tokens, (Token::Type)'{').type == Token::NONE)
        throw ParseError("expected '{' in trait definition", tokens[_pos]);

    ClassDefInfo tdef;
    tdef.name = name.id;
    tdef.is_trait = true;
    tdef.location = name.location();
    auto &methods = _traits[name.id];
    while (consume(tokens, (Token::Type)'}').type == Token::NONE) {
        Token at = tokens[_pos];
        if (at.type != Token::KW_FUNC)
            throw ParseError("error[trait.member]: a trait can only contain 'func'", at);
        bool has_body;
        auto method_tokens = take_method(tokens, has_body);
        int saved = _pos;
        _pos = 0;
        auto method = parse_method(method_tokens, name.id);
        _pos = saved;
        if (tdef.methods.count(method->name))
            throw ParseError("error[impl.duplicate_method]: '" + method->name + "' is already declared in trait " +
                             name.id + " at " + tdef.methods[method->name]->location, at);
        if (has_body) tdef.trait_defaults.push_back(new MethodInfo(*method));
        method->body = nullptr;
        tdef.methods[method->name] = method;
        methods.push_back({method, has_body ? method_tokens : vector<Token>()});
    }
    // The type behind `this` is unknown in a default method, so it can only be
    // the receiver of the trait's own methods.
    for (auto &method : methods)
        for (size_t i = 0; i + 3 < method.default_body.size(); ++i) {
            auto &t = method.default_body;
            if (t[i].type == Token::KW_THIS &&
                !(t[i + 1].type == (Token::Type)'.' && t[i + 2].type == Token::TK_ID &&
                  t[i + 3].type == (Token::Type)'(' && tdef.methods.count(t[i + 2].id)))
                throw ParseError("error[trait.default_this]: a default method can only use 'this' to call methods of trait " +
                                 name.id, t[i]);
        }
    _class_defs[name.id] = tdef;
    g_class_defs[name.id] = tdef;
    _defined_types.insert(name.id);
}

void Parser::parse_impl(vector<Token> &tokens) {
    PendingImpl impl;
    impl.keyword = consume(tokens, Token::KW_IMPL);
    impl.trait = Token::none();
    impl.type = consume(tokens, Token::TK_ID);
    if (impl.type.type == Token::NONE) throw ParseError("expected type or trait name after 'impl'", tokens[_pos]);
    if (consume(tokens, Token::KW_FOR).type != Token::NONE) {
        impl.trait = impl.type;
        impl.type = consume(tokens, Token::TK_ID);
        if (impl.type.type == Token::NONE) throw ParseError("expected type name after 'for'", tokens[_pos]);
    }
    if (consume(tokens, (Token::Type)'{').type == Token::NONE)
        throw ParseError("expected '{' in impl", tokens[_pos]);
    while (consume(tokens, (Token::Type)'}').type == Token::NONE) {
        Token at = tokens[_pos];
        if (at.type != Token::KW_FUNC)
            throw ParseError("error[impl.member]: an impl can only contain 'func'", at);
        bool has_body;
        impl.methods.push_back(take_method(tokens, has_body));
        if (!has_body) throw ParseError("error[impl.member]: a method in an impl needs a body", at);
    }
    _impls.push_back(impl);
}

// Give a class or struct one more method.
void Parser::add_method(MethodInfo *method, const Token &at) {
    const string &type_name = method->class_name;
    bool is_struct = _struct_defs.count(type_name) > 0;
    auto &methods = is_struct ? _struct_defs[type_name].methods : _class_defs[type_name].methods;
    auto existing = methods.find(method->name);
    if (existing != methods.end()) {
        const string &where = existing->second->location;
        throw ParseError("error[impl.duplicate_method]: " + type_name + " already has a method '" +
                         method->name + "'" + (where.empty() ? "" : " at " + where), at);
    }
    if (method->name == type_name)
        throw ParseError("constructors must be declared with 'constructor(...)', not 'func " + type_name + "(...)'", at);
    methods[method->name] = method;
    if (!is_struct) {
        auto &cdef = _class_defs[type_name];
        method->vtable_index = (int)cdef.vtable_methods.size();
        cdef.vtable_methods.push_back(method);
        return;
    }
    for (auto param : method->params)
        if (param->getType() == VarType::STRUCT)
            throw ParseError("struct method parameters must be primitive or reference types", at);
    if (method->ret_type == VarType::STRUCT)
        throw ParseError("struct-valued method returns are not supported", at);
    auto function = new Function(type_name + "." + method->name, method->params, method->body, method->ret_type,
                                 method->ret_type_info.type_name, true, method->is_ret_nullable);
    function->setReceiverStruct(type_name);
    function->setReturnTypeInfo(method->ret_type_info);
    function->location = method->location;
    _functions.push_back(function);
}

void Parser::resolve_impls() {
    auto parse_tokens = [&](vector<Token> method, const string &type_name) {
        _pos = 0;
        _current_class = _class_defs.count(type_name) ? type_name : "";
        auto result = parse_method(method, type_name);
        _current_class.clear();
        return result;
    };
    for (auto &impl : _impls) {
        const string &type_name = impl.type.id;
        if (_spec_types.count(type_name)) continue; // the spec reports that the type is missing
        bool is_struct = _struct_defs.count(type_name) > 0;
        if (!_defined_types.count(type_name) || (!is_struct && _class_defs[type_name].is_trait))
            throw ParseError("error[impl.unknown_type]: '" + type_name + "' is not a class or struct", impl.type);
        if (impl.trait.type == Token::NONE) {
            for (auto &method : impl.methods) add_method(parse_tokens(method, type_name), method[0]);
            continue;
        }

        const string &trait_name = impl.trait.id;
        if (!_traits.count(trait_name))
            throw ParseError("error[impl.unknown_trait]: '" + trait_name + "' is not a trait", impl.trait);
        auto &implemented = is_struct ? _struct_defs[type_name].traits : _class_defs[type_name].traits;
        if (implemented.count(trait_name))
            throw ParseError("error[impl.duplicate_trait]: " + type_name + " already implements " + trait_name +
                             " at " + implemented[trait_name], impl.trait);
        implemented[trait_name] = impl.trait.location();

        const auto &declared = _class_defs[trait_name].methods;
        std::set<string> provided;
        for (auto &tokens : impl.methods) {
            auto method = parse_tokens(tokens, type_name);
            method->trait = trait_name;
            auto signature = declared.find(method->name);
            if (signature == declared.end())
                throw ParseError("error[impl.extra_method]: trait " + trait_name + " has no method '" +
                                 method->name + "'", tokens[0]);
            if (!same_signature(signature->second, method))
                throw ParseError("error[impl.signature]: '" + signature_text(method) + "' differs from '" +
                                 signature_text(signature->second) + "' at " + signature->second->location, tokens[0]);
            add_method(method, tokens[0]);
            provided.insert(method->name);
        }
        string missing;
        for (auto &method : _traits[trait_name]) {
            if (provided.count(method.signature->name)) continue;
            if (method.default_body.empty())
                missing += "\n  missing: " + signature_text(method.signature) + " (" + method.signature->location + ")";
            else {
                auto adopted = parse_tokens(method.default_body, type_name);
                adopted->trait = trait_name;
                add_method(adopted, impl.trait);
            }
        }
        if (!missing.empty())
            throw ParseError("error[impl.missing_method]: " + type_name + " does not implement all of " +
                             trait_name + missing, impl.trait);
    }
    assign_trait_slots();
    for (auto &entry : _class_defs) g_class_defs[entry.first] = entry.second;
    for (auto &entry : _struct_defs) g_struct_defs[entry.first] = entry.second;
}

// Every trait method gets one vtable slot that is the same in all classes, so a
// call through `any Trait` needs nothing but the instance. The slots come first
// in the vtable of each class that implements a trait; those it does not
// implement are filled with a nameless method.
void Parser::assign_trait_slots() {
    static MethodInfo unused;
    vector<pair<string, string>> slots;
    for (auto &trait : _traits)
        for (auto &method : trait.second) slots.push_back({trait.first, method.signature->name});
    for (auto &entry : _class_defs) {
        auto &cdef = entry.second;
        if (!cdef.is_trait && cdef.traits.empty()) continue;
        vector<MethodInfo *> table;
        std::set<MethodInfo *> placed;
        for (auto &slot : slots) {
            bool has = cdef.is_trait ? cdef.name == slot.first : cdef.traits.count(slot.first) > 0;
            table.push_back(has ? cdef.methods.at(slot.second) : &unused);
            if (has) placed.insert(table.back());
        }
        for (auto method : cdef.vtable_methods)
            if (!placed.count(method)) table.push_back(method);
        for (size_t i = 0; i < table.size(); ++i)
            if (table[i] != &unused) table[i]->vtable_index = (int)i;
        cdef.vtable_methods = table;
    }
}

// ===== spec / stereotype =====

// The words of a spec are identifiers everywhere else.
bool Parser::at_word(const vector<Token> &tokens, const char *word) const {
    return tokens[_pos].type == Token::TK_ID && tokens[_pos].id == word;
}

void Parser::require_spec_file(const Token &at) const {
    if (!is_spec_file(at.file))
        throw ParseError("error[spec.location]: '" + at.id + "' can only be written in a .spec.dorothy file", at);
}

// Keep the declaration at _pos until every type and function is known.
void Parser::take_spec(vector<Token> &tokens) {
    require_spec_file(tokens[_pos]);
    bool has_body;
    _spec_tokens.push_back(take_method(tokens, has_body));
}

SpecDef Parser::parse_spec(vector<Token> &tokens) {
    SpecDef spec;
    spec.location = tokens[_pos].location();
    bool is_stereotype = at_word(tokens, "stereotype");
    _pos++;
    auto name = [&](const char *what) {
        Token token = consume(tokens, Token::TK_ID);
        if (token.type == Token::NONE) throw ParseError(string("expected ") + what, tokens[_pos]);
        return token.id;
    };
    auto open = [&]() {
        if (consume(tokens, (Token::Type)'{').type == Token::NONE) throw ParseError("expected '{'", tokens[_pos]);
    };
    if (is_stereotype) {
        spec.kind = SpecDef::STEREOTYPE;
        Token at = tokens[_pos];
        spec.name = name("stereotype name");
        if (_defined_types.count(spec.name)) throw ParseError("redefinition of type '" + spec.name + "'", at);
        if (consume(tokens, Token::KW_FOR).type != Token::NONE) {
            spec.is_struct = consume(tokens, Token::KW_STRUCT).type != Token::NONE;
            if (!spec.is_struct && consume(tokens, Token::KW_CLASS).type == Token::NONE)
                throw ParseError("expected 'class' or 'struct' after 'for'", tokens[_pos]);
            spec.only_kind = spec.is_struct ? "struct" : "class";
        }
        open();
        parse_spec_items(tokens, spec, nullptr, {"var", "weak", "func", "uses", "used", "writes", "exposes"});
        if (spec.no_fields && !spec.fields.empty())
            throw ParseError("'var none' cannot be used together with a property", at);
    } else if (tokens[_pos].type == Token::KW_FUNC) {
        spec.kind = SpecDef::FUNCTION;
        SpecMethod function;
        function.signature = parse_signature(tokens, "");
        spec.name = function.signature->name;
        spec.methods.push_back(function);
        if (consume(tokens, (Token::Type)';').type == Token::NONE) {
            open();
            parse_spec_items(tokens, spec, &spec.methods[0], {"requires", "ensures", "uses", "writes"});
        }
    } else if (consume(tokens, Token::KW_TRAIT).type != Token::NONE) {
        spec.kind = SpecDef::TRAIT;
        spec.name = name("trait name");
        open();
        parse_spec_items(tokens, spec, nullptr, {"func", "requires", "ensures"});
    } else if (consume(tokens, Token::KW_IMPL).type != Token::NONE) {
        spec.kind = SpecDef::IMPL;
        spec.trait = name("trait name");
        if (consume(tokens, Token::KW_FOR).type == Token::NONE)
            throw ParseError("expected 'for'; the methods of the type itself are written in 'spec class " + spec.trait + "' or 'spec struct " + spec.trait + "'", tokens[_pos]);
        spec.name = name("type name");
        open();
        parse_spec_items(tokens, spec, nullptr, {"func", "ensures", "writes"});
    } else {
        Token keyword = tokens[_pos];
        if (keyword.type == Token::TK_ID)
            throw ParseError("error[spec.kind]: write 'spec class " + keyword.id + "' or 'spec struct " + keyword.id + "'", keyword);
        if (keyword.type != Token::KW_CLASS && keyword.type != Token::KW_STRUCT)
            throw ParseError("expected 'class', 'struct', 'trait', 'impl' or 'func' after 'spec'", keyword);
        _pos++;
        spec.is_struct = keyword.type == Token::KW_STRUCT;
        spec.name = name("type name");
        if (at_word(tokens, "as")) {
            _pos++;
            spec.stereotype.location = tokens[_pos].location();
            spec.stereotype.name = name("stereotype name");
        }
        open();
        parse_spec_items(tokens, spec, nullptr,
                         {"var", "weak", "uses", "writes", "exposes", "invariant", "constructor", "func", "requires", "ensures", "example"});
    }
    if (tokens[_pos].type != Token::TK_EOF) throw ParseError("unexpected text after the declaration", tokens[_pos]);
    return spec;
}

// The items of a spec, or those of one of its methods, up to '}'.
void Parser::parse_spec_items(vector<Token> &tokens, SpecDef &spec, SpecMethod *method, const std::set<string> &allowed) {
    while (consume(tokens, (Token::Type)'}').type == Token::NONE) {
        Token at = tokens[_pos];
        string word = at.type == Token::KW_FUNC ? "func" : at.type == Token::KW_CONSTRUCTOR ? "constructor" :
                      at.type == Token::KW_VAR ? "var" : at.type == Token::KW_WEAK ? "weak" :
                      at.type == Token::TK_ID ? at.id : "";
        bool contract = word == "requires" || word == "ensures";
        bool misplaced = contract && !method; // in a type, trait or impl these only appear inside a method
        if (word.empty() || !allowed.count(word) || misplaced)
            throw ParseError(word.empty() ? "unexpected text in a spec" : "'" + word + "' cannot be used here", at);
        if (word == "var" && spec.kind == SpecDef::STEREOTYPE && tokens[_pos + 1].type == Token::TK_ID &&
            tokens[_pos + 1].id == "none" && tokens[_pos + 2].type == (Token::Type)';') {
            if (spec.no_fields) throw ParseError("'var none' can only be written once", at);
            spec.no_fields = true;
            _pos += 3;
        } else if (word == "var" || word == "weak") {
            SpecField field;
            field.location = at.location();
            field.is_weak = consume(tokens, Token::KW_WEAK).type != Token::NONE;
            if (field.is_weak && spec.is_struct) throw ParseError("'weak' cannot be used in a struct", at);
            if (tokens[_pos].type != Token::KW_VAR) throw ParseError("expected 'var' after 'weak'", tokens[_pos]);
            field.name = parse_field(tokens, field.type).id;
            for (auto &other : spec.fields)
                if (other.name == field.name)
                    throw ParseError("error[spec.duplicate]: '" + field.name + "' is already specified at " + other.location, at);
            spec.fields.push_back(field);
        } else if (word == "invariant") {
            ClauseScope scope;
            scope.kind = ContractSt::INVARIANT;
            scope.has_this = true;
            scope.self = spec.name;
            spec.invariants.push_back(take_clause(tokens, scope));
        } else if (contract) {
            bool ensures = word == "ensures";
            auto scope = clause_scope(ensures ? ContractSt::ENSURES : ContractSt::REQUIRES, spec, *method);
            for (auto name : {"result", "old"})
                if (ensures && scope.names.count(name))
                    throw ParseError(string("error[contract.name]: a method with 'ensures' cannot have a parameter named '") + name + "'", at);
            (ensures ? method->ensures : method->requires_).push_back(take_clause(tokens, scope));
        } else if (word == "example") {
            if (tokens[_pos + 1].type != Token::TK_RAWSTRING)
                throw ParseError("expected the name of the example", tokens[_pos + 1]);
            bool has_body;
            _example_tokens.push_back(take_method(tokens, has_body));
        } else if (word == "constructor") {
            if (spec.constructor.signature) throw ParseError("the constructor is already specified", at);
            _pos++;
            auto signature = spec.constructor.signature = new MethodInfo();
            signature->location = at.location();
            signature->params = parse_declargs(tokens);
            if (consume(tokens, (Token::Type)'{').type == Token::NONE) throw ParseError("expected '{'", tokens[_pos]);
            parse_spec_items(tokens, spec, &spec.constructor, {"requires", "ensures"});
        } else if (word == "func") {
            SpecMethod item;
            item.signature = parse_signature(tokens, spec.name);
            for (auto &other : spec.methods)
                if (other.signature->name == item.signature->name)
                    throw ParseError("error[spec.duplicate]: '" + item.signature->name + "' is already specified at " +
                                     other.signature->location, at);
            bool is_stereotype = spec.kind == SpecDef::STEREOTYPE;
            if (is_stereotype && tokens[_pos].type != (Token::Type)';')
                throw ParseError("expected ';'; a stereotype only gives the signature of a method", tokens[_pos]);
            bool only_signature = (is_stereotype || spec.kind == SpecDef::TYPE) && consume(tokens, (Token::Type)';').type != Token::NONE;
            if (!only_signature) {
                if (consume(tokens, (Token::Type)'{').type == Token::NONE) throw ParseError("expected '{'", tokens[_pos]);
                std::set<string> items{"ensures"};
                if (spec.kind != SpecDef::IMPL) items.insert("requires");
                if (spec.kind != SpecDef::TRAIT) items.insert("writes");
                parse_spec_items(tokens, spec, &item, items);
            }
            spec.methods.push_back(item);
        } else {
            // For a function, the constraints are those of the whole spec.
            bool in_method = method && spec.kind != SpecDef::FUNCTION;
            SpecList &list = in_method ? method->writes : word == "uses" ? spec.uses : word == "writes" ? spec.writes :
                             word == "used" ? spec.used_by : spec.exposes;
            if (list.present) throw ParseError("'" + word + "' can only be written once", at);
            list = parse_spec_list(tokens, word);
        }
    }
}

// uses only X;  |  writes X;  |  exposes only X;  |  used only by X;
// Two or more names are written in a block, one on each line: uses only { ... }
SpecList Parser::parse_spec_list(vector<Token> &tokens, const string &keyword) {
    SpecList list;
    list.present = true;
    _pos++;
    if (keyword != "writes") {
        if (!at_word(tokens, "only")) throw ParseError("expected 'only' after '" + keyword + "'", tokens[_pos]);
        _pos++;
    }
    if (keyword == "used") {
        if (!at_word(tokens, "by")) throw ParseError("expected 'by' after 'used only'", tokens[_pos]);
        _pos++;
        if (at_word(tokens, "none") && tokens[_pos + 1].type == (Token::Type)';')
            throw ParseError("'none' cannot be used here; nothing could use the types of this stereotype", tokens[_pos]);
    }
    if (at_word(tokens, "none") && tokens[_pos + 1].type == (Token::Type)';') {
        _pos += 2;
        return list;
    }
    auto reject_separator = [&](char separator) {
        if (tokens[_pos].type == (Token::Type)separator)
            throw ParseError(string("'") + separator + "' cannot be used here; write the names in '{ }', one on each line", tokens[_pos]);
    };
    auto parse_name = [&]() {
        SpecName item;
        item.location = tokens[_pos].location();
        if (keyword == "exposes") item.is_impl = consume(tokens, Token::KW_IMPL).type != Token::NONE;
        if (keyword == "writes") {
            item.owner = tokens[_pos].type == Token::KW_THIS ? "this" : tokens[_pos].id;
            if (tokens[_pos].type != Token::KW_THIS && tokens[_pos].type != Token::TK_ID)
                throw ParseError("expected 'this.field' or 'Type.field'", tokens[_pos]);
            _pos++;
            if (consume(tokens, (Token::Type)'.').type == Token::NONE)
                throw ParseError("expected 'this.field' or 'Type.field'", tokens[_pos]);
        }
        Token name = consume(tokens, Token::TK_ID);
        if (name.type == Token::NONE) throw ParseError("expected a name", tokens[_pos]);
        item.name = name.id;
        list.names.push_back(item);
        reject_separator(',');
    };
    if (consume(tokens, (Token::Type)'{').type != Token::NONE) {
        if (tokens[_pos].type == (Token::Type)'}') throw ParseError(string("expected a name") + (keyword == "used" ? "" : "; write 'none' to allow nothing"), tokens[_pos]);
        while (consume(tokens, (Token::Type)'}').type == Token::NONE) {
            if (at_word(tokens, "none")) throw ParseError("'none' cannot be used in a block", tokens[_pos]);
            if (!list.names.empty() && tokens[_pos].line == tokens[_pos - 1].line)
                throw ParseError("expected a new line; write one name on each line", tokens[_pos]);
            parse_name();
            reject_separator(';');
        }
        return list;
    }
    parse_name();
    if (consume(tokens, (Token::Type)';').type == Token::NONE) throw ParseError("expected ';'", tokens[_pos]);
    return list;
}

// Whether main() can have these parameters. The second one is an array of texts.
static bool takes_arguments_of_c(const vector<DeclVar *> &parameters) {
    if (parameters.size() > 2 || (!parameters.empty() && parameters[0]->getType() != VarType::INT)) return false;
    if (parameters.size() < 2) return true;
    const auto type = parameters[1]->getTypeInfo();
    const auto element = type.get_element_type().base_type;
    return parameters[1]->getType() == VarType::POINTER &&
           (type.generic_args.empty() || element == VarType::STRING || element == VarType::POINTER);
}

Function *Parser::parse_function(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_FUNC).type == Token::NONE) {
        if (consume(tokens, Token::KW_IMPORT).type == Token::NONE) {
            throw ParseError(format("position: %d", _pos), tokens[_pos]);
        }
        // C header import: import "stdio.h";
        if (tokens[_pos].type == Token::TK_RAWSTRING) {
            string header_path = tokens[_pos].id;
            _pos++;
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';' after header path", tokens[_pos]);
            return new ImportCHeader(header_path);
        }
        // Dorothy-style import: import funcname;
        {
            Token id_token = consume(tokens, Token::TK_ID);
            vector<DeclVar *> args;
            if (id_token.type == Token::NONE)
                throw ParseError("expected ID or header string", tokens[_pos]);
            if (consume(tokens, (Token::Type)';').type != Token::NONE) {
                auto function = new ImportFunction(id_token.id, args);
                function->location = id_token.location();
                return function;
            } else {
                throw ParseError("expected ';'", tokens[_pos]);
            }
        }
    }
    Token id_token = consume(tokens, Token::TK_ID);
    if (id_token.type == Token::NONE)
        throw ParseError(format("position: %d", _pos), tokens[_pos]);
    auto declargs = parse_declargs(tokens);
    VarType ret_type = VarType::LONG;
    string ret_struct_name = "";
    TypeInfo return_ti;
    bool has_explicit_ret_type = false;
    bool is_ret_nullable = false;
    if (consume(tokens, (Token::Type)':').type != Token::NONE ||
        consume(tokens, Token::TK_ARROW).type != Token::NONE) {
        has_explicit_ret_type = true;
        return_ti = parse_return_type(tokens, ret_type, ret_struct_name, is_ret_nullable);
    }
    auto block = parse_block(tokens);
    if (id_token.id == "main") {
        if (!is_number(ret_type)) throw ParseError("main must return an integer, not " + type_text(return_ti), id_token);
        if (!takes_arguments_of_c(declargs))
            throw ParseError("main can only have the parameters that C gives it: 'argc: int' and 'argv: pointer<string>'", id_token);
    }
    if (!block) throw ParseError("expected function body", tokens[_pos]);
    auto function = new Function(id_token.id, declargs, block, ret_type, ret_struct_name,
                                 has_explicit_ret_type, is_ret_nullable);
    function->setReturnTypeInfo(return_ti);
    function->location = id_token.location();
    return function;
}

vector<DeclVar *> Parser::parse_declargs(vector<Token> &tokens) {
    vector<DeclVar *> declargs;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("position: %d", _pos), tokens[_pos]);
    // Parameters use "name: type" syntax, optionally prefixed with let or var
    if (tokens[_pos].type == Token::TK_ID ||
        tokens[_pos].type == Token::KW_LET ||
        tokens[_pos].type == Token::KW_VAR) {
        declargs.push_back(parse_declparam(tokens));
        while (consume(tokens, (Token::Type)',').type == (Token::Type)',') {
            declargs.push_back(parse_declparam(tokens));
        }
    }
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("position: %d", _pos), tokens[_pos]);
    return declargs;
}

DeclVar *Parser::parse_declparam(vector<Token> &tokens) {
    bool is_const = false;
    if (tokens[_pos].type == Token::KW_LET) {
        is_const = true;
        _pos++;
    } else if (tokens[_pos].type == Token::KW_VAR) {
        _pos++;
    }
    Token id_token = consume(tokens, Token::TK_ID);
    if (id_token.type == Token::NONE)
        throw ParseError(format("expected parameter name at %d", _pos), tokens[_pos]);
    if (consume(tokens, (Token::Type)':').type == Token::NONE)
        throw ParseError("expected ':' after parameter name", tokens[_pos]);

    TypeInfo ti = parse_type(tokens);
    if (ti.is_array()) {
        string elem_name = ti.get_element_type().type_name.empty() ?
            (ti.get_element_type().base_type == VarType::POINTER ? "pointer" :
                 ti.get_element_type().base_type == VarType::STRING ? "string" :
             ti.get_element_type().base_type == VarType::INT ? "int" :
             ti.get_element_type().base_type == VarType::DOUBLE ? "double" : "long")
            : ti.get_element_type().type_name;
        string arr_type_name = "Array<" + elem_name + ">";
        return new DeclVar(id_token.id, VarType::ARRAY, is_const, arr_type_name, ti.is_nullable, ti);
    }
    if (ti.base_type == VarType::CLASS) {
        return new DeclVar(id_token.id, VarType::CLASS, is_const, ti.type_name, ti.is_nullable, ti);
    }
    if (ti.base_type == VarType::STRUCT) {
        return new DeclVar(id_token.id, VarType::STRUCT, is_const, ti.type_name, false, ti);
    }
    return new DeclVar(id_token.id, ti.base_type, is_const, "", ti.is_nullable, ti);
}

DeclVar *Parser::parse_declvar(vector<Token> &tokens) {
    if (!is_type_keyword(tokens[_pos].type)) return NULL;
    VarType vtype = token_to_vartype(tokens[_pos].type);
    _pos++;
    Token id_token = consume(tokens, Token::TK_ID);
    if (id_token.type == Token::NONE)
        throw ParseError(format("position: %d", _pos), tokens[_pos]);
    if (consume(tokens, (Token::Type)'[').type == Token::NONE) {
        return new DeclVar(id_token.id, vtype);
    } else {
        Token num_token;
        if ((num_token = consume(tokens, Token::TK_INT)).type != Token::NONE) {
            if (consume(tokens, (Token::Type)']').type != Token::NONE) {
                if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
                    return new InitializedDeclArrayVar(
                        id_token.id, num_token.int_val,
                        parse_array_initializer(tokens, vtype), vtype);
                } else {
                    return new DeclArrayVar(id_token.id, num_token.int_val, vtype);
                }
            } else {
                throw ParseError("expected ']'", tokens[_pos]);
            }
        } else {
            throw ParseError("array variable should be initialized with 'INT'",
                             tokens[_pos]);
        }
    }
}

vector<Expression *> Parser::parse_array_initializer(vector<Token> &tokens, VarType element) {
    // String literal shorthand: "hello" expands to {'h','e','l','l','o',0}
    if (tokens[_pos].type == Token::TK_RAWSTRING) {
        string s = tokens[_pos].id;
        _pos++;
        vector<Expression *> exprs;
        for (unsigned char c : s) exprs.push_back(new IntExp(element == VarType::CHAR ? (signed char)c : c)); // a `char` is signed
        exprs.push_back(new IntExp(0));
        return exprs;
    }
    if (consume(tokens, (Token::Type)'{').type == Token::NONE) {
        throw ParseError("expected '{'", tokens[_pos]);
    }
    vector<Expression *> exprs;
    auto exp = parse_expression(tokens);
    if (exp) {
        exprs.push_back(exp);
        while (consume(tokens, (Token::Type)',').type != Token::NONE) {
            exp = parse_expression(tokens);
            if (!exp)
                throw ParseError(format("expected 'expression' at %d", _pos),
                                 tokens[_pos]);
            exprs.push_back(exp);
        }
    }
    if (consume(tokens, (Token::Type)'}').type == Token::NONE) {
        throw ParseError("expected '}'", tokens[_pos]);
    }
    return exprs;
}

Block *Parser::parse_block(vector<Token> &tokens) {
    vector<Statement *> statements;
    if (consume(tokens, (Token::Type)'{').type == Token::NONE) return NULL;
    while (tokens[_pos].type != (Token::Type)'}') {
        auto st = parse_statement(tokens);
        if (st) {
            statements.push_back(st);
        } else {
            throw ParseError(format("position: %d", _pos), tokens[_pos]);
        }
    }
    if (consume(tokens, (Token::Type)'}').type == Token::NONE)
        throw ParseError(format("position: %d", _pos), tokens[_pos]);
    return new Block(statements);
}

Statement *Parser::parse_declvarst(vector<Token> &tokens) {
    Token::Type kw = tokens[_pos].type;
    if (kw != Token::KW_VAR && kw != Token::KW_LET) return NULL;

    bool is_const = (kw == Token::KW_LET);
    _pos++;

    Token id_token = consume(tokens, Token::TK_ID);
    if (id_token.type == Token::NONE)
        throw ParseError(format("expected identifier at %d", _pos), tokens[_pos]);

    // ===== Type inference: var/let x = expr; (no ':' type annotation) =====
    if (tokens[_pos].type == (Token::Type)'=') {
        _pos++;  // consume '='

        // Only a string literal → String type (VarType::STRING)
        if (tokens[_pos].type == Token::TK_RAWSTRING && tokens[_pos + 1].type == (Token::Type)';') {
            string s = tokens[_pos].id;
            _pos += 2;
            return new DeclVarSt(
                new InitializedDeclVar(id_token.id, VarType::STRING, is_const, new StringExp(s)));
        }

        Expression *init = parse_expression(tokens);
        if (!init)
            throw ParseError("expected expression after '='", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);

        auto* ci = dynamic_cast<ClassInit*>(init);
        if (ci) {
            return new DeclVarSt(new InitializedDeclVar(
                id_token.id, VarType::CLASS, is_const, init, ci->getClassName()));
        }

        auto* si = dynamic_cast<StructInit*>(init);
        if (si) {
            return new DeclVarSt(new InitializedDeclVar(
                id_token.id, VarType::STRUCT, is_const, init, si->getStructName()));
        }

        auto* ale = dynamic_cast<ArrayLiteralExp*>(init);
        if (ale) {
            TypeInfo ti;
            ti.base_type = VarType::ARRAY;
            ti.type_name = "Array";
            auto first = ale->getElements().empty() ? nullptr : dynamic_cast<StructInit*>(ale->getElements()[0]);
            string element = first ? first->getStructName() : "long";
            // The element type of other literals depends on all of their elements.
            if (first) ti.generic_args.push_back({VarType::STRUCT, element, false, {}});
            return new DeclVarSt(new InitializedDeclVar(
                id_token.id, VarType::ARRAY, is_const, init, "Array<" + element + ">", false, ti));
        }

        // All other expressions: defer type resolution to llvm_emit via INFERRED
        return new DeclVarSt(
            new InitializedDeclVar(id_token.id, VarType::INFERRED, is_const, init));
    }
    // ===== End type inference =====

    if (consume(tokens, (Token::Type)':').type == Token::NONE)
        throw ParseError("expected ':' or '=' after variable name", tokens[_pos]);

    // Fixed-size Array: var name: type[N] [= {vals}]; (check if next is type followed by '[' INT ']')
    if (is_type_keyword(tokens[_pos].type) &&
        _pos + 2 < (int)tokens.size() &&
        tokens[_pos + 1].type == (Token::Type)'[' &&
        tokens[_pos + 2].type == Token::TK_INT) {
        VarType vtype = token_to_vartype(tokens[_pos].type);
        _pos += 2; // consume type and '['
        Token num_token = consume(tokens, Token::TK_INT);
        if (consume(tokens, (Token::Type)']').type == Token::NONE)
            throw ParseError("expected ']'", tokens[_pos]);
        if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
            auto vals = parse_array_initializer(tokens, vtype);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';'", tokens[_pos]);
            return new DeclVarSt(
                new InitializedDeclArrayVar(id_token.id, num_token.int_val, vals, vtype, is_const));
        }
        if (is_const)
            throw ParseError("'let' array requires an initializer", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);
        return new DeclVarSt(new DeclArrayVar(id_token.id, num_token.int_val, vtype));
    }

    TypeInfo ti = parse_type(tokens);

    // Dynamic Array type: var name: Array<T> / T[] [= expr];
    if (ti.is_array()) {
        string elem_name = ti.get_element_type().type_name.empty() ?
            (ti.get_element_type().base_type == VarType::POINTER ? "pointer" :
                 ti.get_element_type().base_type == VarType::STRING ? "string" :
             ti.get_element_type().base_type == VarType::INT ? "int" :
             ti.get_element_type().base_type == VarType::DOUBLE ? "double" : "long")
            : ti.get_element_type().type_name;
        string arr_name = "Array<" + elem_name + ">";

        if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
            auto init = parse_expression(tokens);
            if (!init) throw ParseError("expected array initializer expression", tokens[_pos]);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';'", tokens[_pos]);
            if (!ti.is_nullable && dynamic_cast<NullExp*>(init)) {
                throw ParseError("cannot assign null to non-nullable array '" + id_token.id + "'", id_token);
            }
            return new DeclVarSt(
                new InitializedDeclVar(id_token.id, VarType::ARRAY, is_const, init, arr_name, ti.is_nullable, ti));
        }
        if (is_const)
            throw ParseError("'let' array variable requires an initializer", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);
        if (ti.is_nullable) {
            return new DeclVarSt(new InitializedDeclVar(id_token.id, VarType::ARRAY, false, new NullExp(), arr_name, true, ti));
        }
        return new DeclVarSt(new InitializedDeclVar(id_token.id, VarType::ARRAY, false, new ArrayLiteralExp({}), arr_name, false, ti));
    }

    // Class type: var name: ClassName [?] [= expr];
    if (ti.base_type == VarType::CLASS) {
        string class_name = ti.type_name;
        bool is_nullable = ti.is_nullable;
        if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
            auto init = parse_expression(tokens);
            if (!init) throw ParseError("expected class initializer expression", tokens[_pos]);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';'", tokens[_pos]);
            if (!is_nullable && dynamic_cast<NullExp*>(init)) {
                throw ParseError("cannot assign null to non-nullable variable '" + id_token.id + "' of type '" + class_name + "'", id_token);
            }
            return new DeclVarSt(
                new InitializedDeclVar(id_token.id, VarType::CLASS, is_const, init, class_name, is_nullable, ti));
        }
        if (is_const)
            throw ParseError("'let' class variable requires an initializer", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);
        if (!is_nullable) {
            throw ParseError("non-nullable variable '" + id_token.id + "' of type '" + class_name + "' must be initialized", id_token);
        }
        return new DeclVarSt(new InitializedDeclVar(id_token.id, VarType::CLASS, false, new NullExp(), class_name, true, ti));
    }

    // Struct type: var name: StructName = StructName(field=val, ...);
    if (ti.base_type == VarType::STRUCT) {
        string struct_name = ti.type_name;
        if (consume(tokens, (Token::Type)'=').type == Token::NONE)
            throw ParseError("struct variable requires an initializer", tokens[_pos]);
        auto init = parse_expression(tokens);
        if (!init) throw ParseError("expected struct initializer expression", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);
        return new DeclVarSt(
            new InitializedDeclVar(id_token.id, VarType::STRUCT, is_const, init, struct_name, false, ti));
    }

    VarType vtype = ti.base_type;

    // Scalar: var name: type [= expr];
    if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
        auto init = parse_expression(tokens);
        if (!init)
            throw ParseError("expected expression after '='", tokens[_pos]);
        if (consume(tokens, (Token::Type)';').type == Token::NONE)
            throw ParseError("expected ';'", tokens[_pos]);
        return new DeclVarSt(new InitializedDeclVar(id_token.id, vtype, is_const, init, "", ti.is_nullable, ti));
    }
    if (is_const)
        throw ParseError("'let' declaration requires an initializer", tokens[_pos]);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError("expected ';'", tokens[_pos]);
    return new DeclVarSt(new DeclVar(id_token.id, vtype, false, "", ti.is_nullable, ti));
}

Statement *Parser::parse_statement(vector<Token> &tokens) {
    string location = tokens[_pos].location();
    Statement *statement = parse_statement_body(tokens);
    if (statement) statement->location = location;
    return statement;
}

Statement *Parser::parse_statement_body(vector<Token> &tokens) {
    Statement *statement;
    Expression *exp;
    if (_in_example && at_word(tokens, "expect")) return parse_expect(tokens);
    if ((statement = parse_declvarst(tokens))) return statement;
    if ((statement = parse_block(tokens))) return statement;
    if ((statement = parse_ifst(tokens))) return statement;
    if ((statement = parse_forst(tokens))) return statement;
    if ((statement = parse_whilest(tokens))) return statement;
    if ((statement = parse_returnst(tokens))) return statement;
    if ((exp = parse_expression(tokens))) {
        if (consume(tokens, (Token::Type)';').type != Token::NONE) {
            auto *cme = dynamic_cast<CallMethodExp*>(exp);
            if (cme) return new CallMethodSt(cme);
            return new ExpressionSt(exp);
        } else {
            throw ParseError("expected ';'", tokens[_pos]);
        }
    }
    return NULL;
}

Statement *Parser::parse_returnst(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_RETURN).type == Token::NONE) return NULL;
    Expression *exp = parse_expression(tokens);
    if (!exp)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';'"), tokens[_pos]);
    return new ReturnSt(exp);
}

// A declaration without braces is a block, so that the variable does not hide one outside.
Statement *Parser::parse_body(vector<Token> &tokens) {
    Statement *statement = parse_statement(tokens);
    if (!dynamic_cast<DeclVarSt *>(statement)) return statement;
    auto block = new Block({statement});
    block->location = statement->location;
    return block;
}

Statement *Parser::parse_ifst(vector<Token> &tokens) {
    Statement *true_statement = NULL;
    Statement *else_statement = NULL;
    if (consume(tokens, Token::KW_IF).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %d", _pos), tokens[_pos]);
    auto exp = parse_expression(tokens);
    if (!exp)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    true_statement = parse_body(tokens);
    if (!true_statement)
        throw ParseError(format("exprected 'statement' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, Token::KW_ELSE).type != Token::NONE) {
        else_statement = parse_body(tokens);
        if (!else_statement) throw ParseError("expected a statement", tokens[_pos]);
    }
    return new IfSt(exp, true_statement, else_statement);
}

Statement *Parser::parse_forst(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_FOR).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %d", _pos), tokens[_pos]);
    auto init = parse_expression(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';' at %d", _pos), tokens[_pos]);
    auto cond = parse_expression(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';' at %d", _pos), tokens[_pos]);
    auto proceed = parse_expression(tokens);
    if (!init || !cond || !proceed)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    Statement *body = parse_body(tokens);
    if (!body) throw ParseError("expected a statement", tokens[_pos]);
    return new ForSt(init, cond, proceed, body);
}

Statement *Parser::parse_whilest(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_WHILE).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %d", _pos), tokens[_pos]);
    auto exp = parse_expression(tokens);
    if (!exp)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    Statement *body = parse_body(tokens);
    if (!body) throw ParseError("expected a statement", tokens[_pos]);
    return new WhileSt(exp, body);
}

Statement *Parser::parse_callst(vector<Token> &tokens) {
    Token id_token = tokens[_pos];
    Token lp = tokens[_pos + 1];
    if (id_token.type != Token::TK_ID || lp.type != (Token::Type)'(')
        return NULL;
    _pos++;
    vector<Expression *> args = parse_arg(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';'"), tokens[_pos]);
    return new CallFuncSt(id_token.id, args);
}

// An operator without one of its operands is an error at the operator.
static void require_operands(const Expression *left, const Expression *right, const string &name, const Token &op) {
    if (!left || !right) throw ParseError("expected an expression on both sides of '" + name + "'", op);
}

static Expression *require_operand(Expression *exp, const string &name, const Token &op) {
    if (!exp) throw ParseError("expected an expression after '" + name + "'", op);
    return exp;
}

// `a ==> b ==> c` is `a ==> (b ==> c)`.
Expression *Parser::parse_implies(vector<Token> &tokens) {
    Expression *exp = parse_or(tokens);
    if (tokens[_pos].type != Token::TK_IMPLIES) return exp;
    Token op = consume(tokens, Token::TK_IMPLIES);
    Expression *right = parse_implies(tokens);
    require_operands(exp, right, "==>", op);
    auto implication = new LogicalExp(LogicalExp::OR, new LogicalExp(LogicalExp::NOT, exp), right);
    implication->implication = true;
    return implication;
}

Expression *Parser::parse_or(vector<Token> &tokens) {
    Expression *exp = parse_and(tokens);
    while (tokens[_pos].type == Token::TK_OR) {
        Token op = consume(tokens, Token::TK_OR);
        Expression *right = parse_and(tokens);
        require_operands(exp, right, "||", op);
        exp = new LogicalExp(LogicalExp::OR, exp, right);
    }
    return exp;
}

Expression *Parser::parse_and(vector<Token> &tokens) {
    Expression *exp = parse_eq(tokens);
    while (tokens[_pos].type == Token::TK_AND) {
        Token op = consume(tokens, Token::TK_AND);
        Expression *right = parse_eq(tokens);
        require_operands(exp, right, "&&", op);
        exp = new LogicalExp(LogicalExp::AND, exp, right);
    }
    return exp;
}

Expression *Parser::parse_eq(vector<Token> &tokens) {
    Expression *exp = parse_add(tokens);
    const Token op = tokens[_pos];
    string name;
    switch ((int)op.type) {
        case Token::TK_EQ: name = "=="; break;
        case Token::TK_NE: name = "!="; break;
        case Token::TK_LE: name = "<="; break;
        case Token::TK_GE: name = ">="; break;
        case '<': name = "<"; break;
        case '>': name = ">"; break;
        default: return exp;
    }
    _pos++;
    Expression *right = parse_eq(tokens);
    require_operands(exp, right, name, op);
    switch ((int)op.type) {
        case Token::TK_EQ: resolve_states(exp, right); return new EQExp(exp, right);
        case Token::TK_NE: resolve_states(exp, right); return new NEExp(exp, right);
        case Token::TK_LE: return new LEExp(exp, right);
        case Token::TK_GE: return new GEExp(exp, right);
        case '<': return new LTExp(exp, right);
        default: return new GTExp(exp, right);
    }
}

// `+ -` and `* / %` are left-associative: a - b - c is (a - b) - c.
Expression *Parser::parse_add(vector<Token> &tokens) {
    const int start = _pos;
    Expression *exp = parse_mul(tokens);
    auto located = [&](auto sum, const Token &op) {
        sum->location = op.location();
        sum->text = tokens_text(tokens, start, _pos);
        return sum;
    };
    while (tokens[_pos].type == (Token::Type)'+' || tokens[_pos].type == (Token::Type)'-') {
        const Token op = tokens[_pos++];
        Expression *right = parse_mul(tokens);
        require_operands(exp, right, string(1, (char)op.type), op);
        if (op.type == (Token::Type)'+') exp = located(new AddExp(exp, right), op);
        else exp = located(new SubExp(exp, right), op);
    }
    return exp;
}

Expression *Parser::parse_mul(vector<Token> &tokens) {
    const int start = _pos;
    Expression *exp = parse_unary(tokens);
    auto located = [&](auto product, const Token &op) {
        product->location = op.location();
        product->text = tokens_text(tokens, start, _pos);
        return product;
    };
    auto divided = [&](auto division, const Token &op, int right) {
        located(division, op);
        division->right_text = tokens_text(tokens, right, _pos);
        return division;
    };
    while (tokens[_pos].type == (Token::Type)'*' || tokens[_pos].type == (Token::Type)'/' ||
           tokens[_pos].type == (Token::Type)'%') {
        const Token op = tokens[_pos++];
        const int right_start = _pos;
        Expression *right = parse_unary(tokens);
        require_operands(exp, right, string(1, (char)op.type), op);
        if (op.type == (Token::Type)'*') exp = located(new MulExp(exp, right), op);
        else if (op.type == (Token::Type)'/') exp = divided(new DivExp(exp, right), op, right_start);
        else exp = divided(new ModExp(exp, right), op, right_start);
    }
    return exp;
}

Expression *Parser::parse_unary(vector<Token> &tokens) {
    const Token op = tokens[_pos];
    const int start = _pos;
    if (consume(tokens, (Token::Type)'-').type != Token::NONE) {
        auto negated = new SubExp(new IntExp(0), require_operand(parse_unary(tokens), "-", op));
        negated->negates = true;
        negated->location = op.location();
        negated->text = tokens_text(tokens, start, _pos);
        return negated;
    } else if (_clause && (tokens[_pos].type == (Token::Type)'*' || tokens[_pos].type == (Token::Type)'&')) {
        throw ParseError("error[contract.impure]: a contract cannot use pointers", tokens[_pos]);
    } else if (consume(tokens, (Token::Type)'*').type != Token::NONE) {
        return new Access(require_operand(parse_unary(tokens), "*", op));
    } else if (consume(tokens, (Token::Type)'&').type != Token::NONE) {
        return new Address(require_operand(parse_unary(tokens), "&", op));
    } else if (consume(tokens, (Token::Type)'!').type != Token::NONE) {
        return new LogicalExp(LogicalExp::NOT, require_operand(parse_unary(tokens), "!", op));
    } else {
        return parse_array_index(tokens);
    }
}

Expression *Parser::parse_array_index(vector<Token> &tokens) {
    const int start = _pos;
    Expression *base = parse_term(tokens);
    while (true) {
        const Token op = tokens[_pos];
        if (consume(tokens, (Token::Type)'[').type != Token::NONE) {
            const int bracket = _pos - 1;
            Expression *index = parse_expression(tokens);
            if (!index) throw ParseError("expected an index in '[ ]'", op);
            if (consume(tokens, (Token::Type)']').type != Token::NONE) {
                auto element = new ArrayIndex(base, index);
                element->location = op.location();
                element->text = tokens_text(tokens, start, _pos);
                element->pointer_text = tokens_text(tokens, start, bracket);
                element->index_text = tokens_text(tokens, bracket + 1, _pos - 1);
                base = element;
            } else {
                throw ParseError(format("expected ']'"), tokens[_pos]);
            }
        } else if (consume(tokens, (Token::Type)'.').type != Token::NONE) {
            if (!base) throw ParseError("expected an expression before '.'", op);
            Token member = consume(tokens, Token::TK_ID);
            if (member.type == Token::NONE)
                throw ParseError("expected member name after '.'", tokens[_pos]);
            if (tokens[_pos].type == (Token::Type)'(') {
                vector<Expression *> args = parse_arg(tokens);
                auto call = new CallMethodExp(base, member.id, std::move(args));
                call->location = member.location();
                base = call;
            } else {
                base = new MemberAccess(base, member.id);
            }
        } else {
            break;
        }
    }
    // `as` is only special between an expression and a type name.
    if (base && tokens[_pos].type == Token::TK_ID && tokens[_pos].id == "as" &&
        tokens[_pos + 1].type == Token::TK_ID) {
        Token target = tokens[_pos + 1];
        _pos += 2;
        if (!_class_defs.count(target.id) || _class_defs[target.id].is_trait)
            throw ParseError("error[as.target]: '" + target.id + "' is not a class", target);
        return new AsExp(base, target.id);
    }
    return base;
}

Expression *Parser::parse_struct_init(vector<Token> &tokens) {
    if (tokens[_pos].type != Token::TK_ID) return NULL;
    if (!_struct_defs.count(tokens[_pos].id)) return NULL;
    if (tokens[_pos + 1].type != (Token::Type)'(') return NULL;
    string struct_name = tokens[_pos].id;
    string location = tokens[_pos].location();
    _pos += 2;  // consume StructName and (
    vector<Expression *> args;
    while (tokens[_pos].type != (Token::Type)')') {
        auto val = parse_expression(tokens);
        if (!val) throw ParseError("expected expression in struct initializer", tokens[_pos]);
        args.push_back(val);
        if (tokens[_pos].type != (Token::Type)')') {
            if (consume(tokens, (Token::Type)',').type == Token::NONE)
                throw ParseError("expected ',' or ')' in struct initializer", tokens[_pos]);
        }
    }
    consume(tokens, (Token::Type)')');
    auto init = new StructInit(struct_name, std::move(args));
    init->location = location;
    return init;
}

Expression *Parser::parse_class_init(vector<Token> &tokens) {
    if (tokens[_pos].type != Token::TK_ID) return NULL;
    if (!_class_defs.count(tokens[_pos].id)) return NULL;
    if (tokens[_pos + 1].type != (Token::Type)'(') return NULL;
    string class_name = tokens[_pos].id;
    if (_class_defs[class_name].is_trait)
        throw ParseError("cannot create an instance of trait '" + class_name + "'", tokens[_pos]);
    string location = tokens[_pos].location();
    _pos += 2;  // consume ClassName and (
    vector<Expression *> args;
    while (tokens[_pos].type != (Token::Type)')') {
        auto val = parse_expression(tokens);
        if (!val) throw ParseError("expected expression in class constructor call", tokens[_pos]);
        args.push_back(val);
        if (tokens[_pos].type != (Token::Type)')') {
            if (consume(tokens, (Token::Type)',').type == Token::NONE)
                throw ParseError("expected ',' or ')' in class constructor call", tokens[_pos]);
        }
    }
    consume(tokens, (Token::Type)')');
    auto init = new ClassInit(class_name, std::move(args));
    init->location = location;
    return init;
}

TypeInfo Parser::parse_return_type(vector<Token> &tokens, VarType &ret_type,
                                   string &ret_name, bool &is_nullable) {
    TypeInfo ret_ti = parse_type(tokens);
    ret_type = ret_ti.base_type;
    is_nullable = ret_ti.is_nullable;
    ret_name.clear();
    if (ret_ti.is_array()) {
        ret_type = VarType::ARRAY;
        const TypeInfo elem = ret_ti.get_element_type();
        string elem_name = elem.type_name.empty() ?
            (elem.base_type == VarType::POINTER ? "pointer" :
             elem.base_type == VarType::STRING ? "string" :
             elem.base_type == VarType::INT ? "int" :
             elem.base_type == VarType::DOUBLE ? "double" : "long")
            : elem.type_name;
        ret_name = "Array<" + elem_name + ">";
    } else if (ret_type == VarType::CLASS || ret_type == VarType::STRUCT) {
        ret_name = ret_ti.type_name;
    }
    return ret_ti;
}

TypeInfo Parser::parse_type(vector<Token> &tokens) {
    TypeInfo ti;
    if (is_type_keyword(tokens[_pos].type)) {
        ti.base_type = token_to_vartype(tokens[_pos].type);
        ti.type_name = "";
        _pos++;
    } else if (tokens[_pos].type == Token::TK_ID) {
        string id = tokens[_pos].id;
        _pos++;
        // `any` is only special before the name of a trait.
        if (id == "any" && tokens[_pos].type == Token::TK_ID) {
            Token trait = tokens[_pos++];
            if (!_class_defs.count(trait.id) || !_class_defs[trait.id].is_trait)
                throw ParseError("error[any.unknown_trait]: '" + trait.id + "' is not a trait", trait);
            ti.base_type = VarType::CLASS;
            ti.type_name = trait.id;
        } else if (_class_defs.count(id) && _class_defs[id].is_trait) {
            throw ParseError("error[any.missing]: '" + id + "' is a trait; write 'any " + id + "'", tokens[_pos - 1]);
        } else if (id == "Array") {
            ti.base_type = VarType::ARRAY;
            ti.type_name = "Array";
        } else if (_class_defs.count(id)) {
            ti.base_type = VarType::CLASS;
            ti.type_name = id;
        } else if (_struct_defs.count(id)) {
            ti.base_type = VarType::STRUCT;
            ti.type_name = id;
        } else if (find_flow(id)) {
            ti.base_type = VarType::INT;
            ti.flow = id;
            if (tokens[_pos].type == (Token::Type)'?')
                throw ParseError("error[flow.state]: a state of '" + id + "' cannot be null", tokens[_pos]);
        } else if (id.length() == 1 && isupper(id[0])) {
            ti.base_type = VarType::CLASS;
            ti.type_name = id;
        } else {
            throw ParseError("unknown type '" + id + "'", tokens[_pos - 1]);
        }
    } else {
        throw ParseError("expected type name", tokens[_pos]);
    }

    if (_pos < (int)tokens.size() && tokens[_pos].type == (Token::Type)'<') {
        _pos++; // consume '<'
        while (true) {
            TypeInfo arg = parse_type(tokens);
            ti.generic_args.push_back(arg);
            // In `let p: pointer<char>=q;`, `>=` is the end of the type and a `=`.
            if (tokens[_pos].type == Token::TK_GE) {
                Token assign = tokens[_pos];
                assign.type = (Token::Type)'=';
                assign.column++;
                tokens[_pos].type = (Token::Type)'>';
                tokens.insert(tokens.begin() + _pos + 1, assign);
            }
            if (_pos < (int)tokens.size() && tokens[_pos].type == (Token::Type)'>') {
                _pos++; // consume '>'
                break;
            }
            if (consume(tokens, (Token::Type)',').type == Token::NONE) {
                throw ParseError("expected ',' or '>' in generic type argument list", tokens[_pos]);
            }
        }
        if (ti.type_name == "Array") {
            ti.base_type = VarType::ARRAY;
        }
    }

    if (_pos < (int)tokens.size() && tokens[_pos].type == (Token::Type)'?') {
        ti.is_nullable = true;
        _pos++;
    }

    if (ti.base_type == VarType::POINTER) ti.is_nullable = true;

    while (_pos + 1 < (int)tokens.size() && tokens[_pos].type == (Token::Type)'[' && tokens[_pos + 1].type == (Token::Type)']') {
        _pos += 2; // consume '[]'
        TypeInfo arr_ti;
        arr_ti.base_type = VarType::ARRAY;
        arr_ti.type_name = "Array";
        arr_ti.generic_args.push_back(ti);
        ti = arr_ti;
    }

    return ti;
}

Expression *Parser::parse_array_literal(vector<Token> &tokens) {
    if (tokens[_pos].type != (Token::Type)'[') return NULL;
    _pos++; // consume '['
    vector<Expression *> elements;
    if (tokens[_pos].type != (Token::Type)']') {
        while (true) {
            auto elem = parse_expression(tokens);
            if (!elem) throw ParseError("expected expression in array literal", tokens[_pos]);
            elements.push_back(elem);
            if (tokens[_pos].type == (Token::Type)']') break;
            if (consume(tokens, (Token::Type)',').type == Token::NONE) {
                throw ParseError("expected ',' or ']' in array literal", tokens[_pos]);
            }
            if (tokens[_pos].type == (Token::Type)']') break; // trailing comma
        }
    }
    consume(tokens, (Token::Type)']');
    return new ArrayLiteralExp(std::move(elements));
}

Expression *Parser::parse_term(vector<Token> &tokens) {
    Token token;
    Expression *exp;
    if (_clause && (exp = parse_clause_name(tokens))) return exp;
    if (!_flows.empty() && (exp = parse_flow_state(tokens))) return exp;
    if (consume(tokens, Token::KW_POINTER).type != Token::NONE) {
        if (consume(tokens, (Token::Type)'.').type == Token::NONE ||
            consume(tokens, Token::KW_NULL).type == Token::NONE)
            throw ParseError("expected pointer.null", tokens[_pos]);
        return new NullExp(VarType::POINTER);
    }
    if (tokens[_pos].type == Token::KW_NULL) {
        _pos++;
        return new NullExp();
    }
    if (tokens[_pos].type == Token::TK_RAWSTRING) {
        string s = tokens[_pos].id;
        _pos++;
        return new StringExp(s);
    }
    if ((exp = parse_array_literal(tokens))) return exp;
    if ((exp = parse_class_init(tokens))) return exp;
    if ((exp = parse_struct_init(tokens))) return exp;
    if ((exp = parse_call(tokens))) return exp;
    if ((exp = parse_integer(tokens))) return exp;
    if ((token = consume(tokens, Token::KW_THIS)).type != Token::NONE) {
        auto self = new ThisExpr();
        self->location = token.location();
        return self;
    }
    if ((token = consume(tokens, Token::TK_ID)).type != Token::NONE) {
        auto variable = new Variable(token.id);
        variable->location = token.location();
        return variable;
    }
    if (tokens[_pos].type == (Token::Type)'(') {
        const Token open = tokens[_pos++];
        exp = parse_expression(tokens);
        if (!exp) throw ParseError("expected an expression in '( )'", open);
        if (consume(tokens, (Token::Type)')').type != Token::NONE) {
            return exp;
        } else {
            throw ParseError("expected ')'", tokens[_pos]);
        }
    }
    return NULL;
}

Expression *Parser::parse_expression(vector<Token> &tokens) {
    Expression *exp;
    if ((exp = parse_assign(tokens))) return exp;
    return NULL;
}

Expression *Parser::parse_assign(vector<Token> &tokens) {
    Expression *exp;
    if ((exp = parse_implies(tokens))) {
        if (_clause && tokens[_pos].type == (Token::Type)'=')
            throw ParseError("error[contract.impure]: a contract cannot assign; use '==' to compare", tokens[_pos]);
        const Token op = tokens[_pos];
        if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
            return new Assign(exp, require_operand(parse_expression(tokens), "=", op));
        } else {
            return exp;
        }
    }
    return NULL;
}

Expression *Parser::parse_integer(vector<Token> &tokens) {
    Token token = consume(tokens, Token::TK_FLOAT);
    if (token.type != Token::NONE) return new FloatExp(token.float_val);
    token = consume(tokens, Token::TK_INT);
    if (token.type == 0) return NULL;
    return new IntExp(token.int_val);
}

vector<Expression *> Parser::parse_arg(vector<Token> &tokens) {
    vector<Expression *> exprs;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %d", _pos), tokens[_pos]);
    auto exp = parse_expression(tokens);
    if (exp) {
        exprs.push_back(exp);
        while (consume(tokens, (Token::Type)',').type != Token::NONE) {
            exp = parse_expression(tokens);
            if (!exp)
                throw ParseError(format("expected 'expression' at %d", _pos),
                                 tokens[_pos]);
            exprs.push_back(exp);
        }
    }
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    return exprs;
}

Expression *Parser::parse_call(vector<Token> &tokens) {
    Token id_token = tokens[_pos];
    Token lp = tokens[_pos + 1];
    if (id_token.type != Token::TK_ID || lp.type != (Token::Type)'(')
        return NULL;
    _pos++;
    vector<Expression *> args = parse_arg(tokens);
    auto call = new CallFuncExp(id_token.id, args);
    call->location = id_token.location();
    return call;
}

Token Parser::consume(vector<Token> &tokens, Token::Type type) {
    if (tokens[_pos].type == type) {
        _pos++;
        return tokens[_pos - 1];
    } else {
        return Token::none();
    }
}

