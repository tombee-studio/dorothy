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

// Positions are shown relative to the current directory when possible.
static string display_path(const string &path) {
    std::error_code ignored;
    string relative = fs::path(path).lexically_relative(fs::current_path(ignored)).generic_string();
    return relative.empty() || relative.compare(0, 2, "..") == 0 ? path : relative;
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

    // Pre-scan for forward references of struct and class names
    for (int i = 0; i < (int)tokens.size(); i++) {
        if (tokens[i].type == Token::KW_CLASS) {
            if (i + 1 < (int)tokens.size() && tokens[i + 1].type == Token::TK_ID) {
                string cname = tokens[i + 1].id;
                if (!_class_defs.count(cname)) {
                    ClassDefInfo cdef;
                    cdef.name = cname;
                    _class_defs[cname] = cdef;
                    g_class_defs[cname] = cdef;
                }
            }
        } else if (tokens[i].type == Token::KW_TRAIT && !(i > 0 && tokens[i - 1].id == "spec")) {
            if (i + 1 < (int)tokens.size() && tokens[i + 1].type == Token::TK_ID) {
                string tname = tokens[i + 1].id;
                if (!_class_defs.count(tname)) {
                    ClassDefInfo tdef;
                    tdef.name = tname;
                    tdef.is_abstract = tdef.is_trait = true;
                    _class_defs[tname] = tdef;
                    g_class_defs[tname] = tdef;
                }
            }
        } else if (tokens[i].type == Token::KW_ABSTRACT) {
            if (i + 2 < (int)tokens.size() && tokens[i + 1].type == Token::KW_CLASS && tokens[i + 2].type == Token::TK_ID) {
                string cname = tokens[i + 2].id;
                if (!_class_defs.count(cname)) {
                    ClassDefInfo cdef;
                    cdef.name = cname;
                    cdef.is_abstract = true;
                    _class_defs[cname] = cdef;
                    g_class_defs[cname] = cdef;
                }
            }
        } else if (tokens[i].type == Token::KW_STRUCT) {
            if (i + 1 < (int)tokens.size() && tokens[i + 1].type == Token::TK_ID) {
                string sname = tokens[i + 1].id;
                if (!_struct_defs.count(sname)) {
                    StructDefInfo sdef;
                    sdef.name = sname;
                    _struct_defs[sname] = sdef;
                    g_struct_defs[sname] = sdef;
                }
            }
        }
    }

    while (consume(tokens, Token::TK_EOF).type == Token::NONE) {
        if (tokens[_pos].type == Token::KW_STRUCT) {
            parse_struct_def(tokens);
        } else if (tokens[_pos].type == Token::KW_TRAIT) {
            parse_trait_def(tokens);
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
        } else if (tokens[_pos].type == Token::KW_CLASS ||
                   (tokens[_pos].type == Token::KW_ABSTRACT &&
                    _pos + 1 < (int)tokens.size() &&
                    tokens[_pos + 1].type == Token::KW_CLASS)) {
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
            if (is_spec_file(path_tok.id)) _designed_files.insert(import_tok.file);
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

void Parser::reset() {
    _pos = 0;
    _current_class.clear();
    _in_constructor = false;
    _struct_defs.clear();
    g_struct_defs.clear();
    _class_defs.clear();
    g_class_defs.clear();
    _functions.clear();
    _defined_functions.clear();
    _defined_types.clear();
    _loaded_files.clear();
    _designed_files.clear();
    _impls.clear();
    _traits.clear();
    _spec_tokens.clear();
    _specs.clear();
    _warnings.clear();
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

void Parser::check_program() {
    resolve_impls();
    for (auto &tokens : _spec_tokens) {
        _pos = 0;
        _specs.push_back(parse_spec(tokens));
    }
    std::set<string> names;
    for (auto &tokens : _example_tokens) {
        if (!names.insert(tokens[0].file + "\n" + tokens[1].id).second)
            throw ParseError("error[example.duplicate]: this file already has an example \"" + tokens[1].id + "\"", tokens[1]);
        parse_example(tokens);
    }
    SpecChecker checker(_specs, _functions, _warnings);
    checker.check_declarations(_require_spec, _designed_files);
    weave_contracts();
    auto checked = _functions;
    checked.insert(checked.end(), _examples.begin(), _examples.end());
    CodeRecord record;
    check_null_safety(checked, _specs.empty() ? nullptr : &record);
    checker.check_code(record, _invariant_fields);
    verify_contracts({checked, _contracts, record,
                      [&](const string &type, const string &name) { return checker.effects_of(type, name); }, _warnings});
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
    fs::path p(filepath);
    if (!fs::exists(p)) {
        throw runtime_error("file not found: " + filepath);
    }
    string canonical_path = fs::weakly_canonical(p).string();
    reset();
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
    check_program();
    return _functions;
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
            _pos++;
            Token fname = consume(tokens, Token::TK_ID);
            if (fname.type == Token::NONE)
                throw ParseError("expected field name", tokens[_pos]);
            if (consume(tokens, (Token::Type)':').type == Token::NONE)
                throw ParseError("expected ':' in field declaration", tokens[_pos]);
            TypeInfo ti = parse_type(tokens);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';' after field declaration", tokens[_pos]);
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
            auto ci = new ConstructorInfo{params, body, params_decl};
            sdef.constructor = ci;
        } else if (consume(tokens, Token::KW_FUNC).type != Token::NONE) {
            Token name = consume(tokens, Token::TK_ID);
            if (name.type == Token::NONE || sdef.methods.count(name.id))
                throw ParseError("expected unique struct method name", tokens[_pos]);
            auto params = parse_declargs(tokens);
            for (auto param : params)
                if (param->getType() == VarType::STRUCT)
                    throw ParseError("struct method parameters must be primitive or reference types", tokens[_pos]);
            TypeInfo result;
            if (consume(tokens, Token::TK_ARROW).type != Token::NONE ||
                consume(tokens, (Token::Type)':').type != Token::NONE) result = parse_type(tokens);
            if (result.base_type == VarType::STRUCT)
                throw ParseError("struct-valued method returns are not supported", tokens[_pos]);
            auto body = parse_block(tokens);
            if (!body) throw ParseError("expected struct method body", tokens[_pos]);
            auto method = new MethodInfo();
            method->location = name.location();
            method->name = name.id; method->params = params; method->body = body;
            method->ret_type = result.base_type; method->ret_type_name = result.type_name;
            method->is_ret_nullable = result.is_nullable; method->class_name = struct_name;
            method->ret_type_info = result;
            sdef.methods[name.id] = method;
            auto function = new Function(struct_name + "." + name.id, params, body,
                                         result.base_type, result.type_name, true, result.is_nullable);
            function->setReceiverStruct(struct_name);
            function->setReturnTypeInfo(result);
            function->location = method->location;
            _functions.push_back(function);
        } else {
            throw ParseError("expected field, constructor, or method in struct body", tokens[_pos]);
        }
    }

    if (consume(tokens, (Token::Type)'}').type == Token::NONE)
        throw ParseError("expected '}' to close struct", tokens[_pos]);

    _struct_defs[struct_name] = sdef;
    g_struct_defs[struct_name] = sdef;
    _defined_types.insert(struct_name);
}

void Parser::parse_class_def(vector<Token> &tokens) {
    bool is_abstract = false;
    if (tokens[_pos].type == Token::KW_ABSTRACT) {
        is_abstract = true;
        _pos++;
    }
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
    cdef.is_abstract = is_abstract;
    cdef.location = name_tok.location();

    // Inheritance: class A: B
    if (consume(tokens, (Token::Type)':').type != Token::NONE) {
        Token base_tok = consume(tokens, Token::TK_ID);
        if (base_tok.type == Token::NONE)
            throw ParseError("expected base class name after ':'", tokens[_pos]);
        string base_name = base_tok.id;
        if (!_class_defs.count(base_name))
            throw ParseError("unknown base class: " + base_name, base_tok);
        if (_class_defs[base_name].is_trait)
            throw ParseError("'" + base_name + "' is a trait; write 'impl " + base_name + " for " + class_name + "' instead", base_tok);
        cdef.base_class = base_name;
        const auto &base_def = _class_defs[base_name];

        // Inherit fields
        cdef.fields = base_def.fields;

        // Inherit vtable methods
        cdef.vtable_methods = base_def.vtable_methods;
        for (auto *m : cdef.vtable_methods) {
            cdef.methods[m->name] = m;
        }
    }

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
            _pos++;
            Token fname = consume(tokens, Token::TK_ID);
            if (fname.type == Token::NONE)
                throw ParseError("expected field name", tokens[_pos]);
            if (consume(tokens, (Token::Type)':').type == Token::NONE)
                throw ParseError("expected ':' in field declaration", tokens[_pos]);

            TypeInfo ti = parse_type(tokens);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';' after field declaration", tokens[_pos]);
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
            _in_constructor = true;
            auto body = parse_block(tokens);
            _in_constructor = false;
            if (!body) throw ParseError("expected constructor body", tokens[_pos]);
            cdef.constructor = new ConstructorInfo{params, body, params_decl};
        } else if (tokens[_pos].type == Token::KW_ABSTRACT) {
            // abstract func mname(params): ret; OR abstract func mname(params) -> ret;
            if (!is_abstract) {
                throw ParseError("cannot declare abstract method in non-abstract class '" + class_name + "'", tokens[_pos]);
            }
            _pos++;
            if (consume(tokens, Token::KW_FUNC).type == Token::NONE)
                throw ParseError("expected 'func' after 'abstract'", tokens[_pos]);
            Token mname = consume(tokens, Token::TK_ID);
            if (mname.type == Token::NONE)
                throw ParseError("expected method name", tokens[_pos]);
            auto params_decl = parse_declargs(tokens);
            VarType ret_type = VarType::LONG;
            string ret_type_name = "";
            bool is_ret_nullable = false;
            TypeInfo ret_type_info;
            if (consume(tokens, (Token::Type)':').type != Token::NONE ||
                consume(tokens, Token::TK_ARROW).type != Token::NONE) {
                ret_type_info = parse_return_type(tokens, ret_type, ret_type_name, is_ret_nullable);
            }
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';' after abstract method declaration", tokens[_pos]);

            auto *minfo = new MethodInfo();
            minfo->name = mname.id;
            minfo->location = mname.location();
            minfo->params = params_decl;
            minfo->ret_type = ret_type;
            minfo->ret_type_name = ret_type_name;
            minfo->ret_type_info = ret_type_info;
            minfo->is_ret_nullable = is_ret_nullable || ret_type == VarType::POINTER;
            minfo->body = nullptr;
            minfo->is_abstract = true;
            minfo->is_override = false;
            minfo->class_name = class_name;

            int existing_vtable_idx = cdef.getMethodVtableIndex(mname.id);
            if (existing_vtable_idx >= 0) {
                minfo->vtable_index = existing_vtable_idx;
                cdef.vtable_methods[existing_vtable_idx] = minfo;
            } else {
                minfo->vtable_index = (int)cdef.vtable_methods.size();
                cdef.vtable_methods.push_back(minfo);
            }
            cdef.methods[mname.id] = minfo;
        } else if (tokens[_pos].type == Token::KW_OVERRIDE || tokens[_pos].type == Token::KW_FUNC) {
            bool is_override = (tokens[_pos].type == Token::KW_OVERRIDE);
            if (is_override) {
                _pos++;
            }
            if (consume(tokens, Token::KW_FUNC).type == Token::NONE)
                throw ParseError("expected 'func' in method declaration", tokens[_pos]);
            if (tokens[_pos].type == Token::KW_CONSTRUCTOR) {
                throw ParseError("constructors must not use the 'func' keyword; use 'constructor(...)' instead", tokens[_pos]);
            }
            Token mname = consume(tokens, Token::TK_ID);
            if (mname.type == Token::NONE)
                throw ParseError("expected method name", tokens[_pos]);
            if (mname.id == class_name) {
                throw ParseError("constructors must be declared with 'constructor(...)', not 'func " + class_name + "(...)'", mname);
            }
            auto params_decl = parse_declargs(tokens);
            VarType ret_type = VarType::LONG;
            string ret_type_name = "";
            bool is_ret_nullable = false;
            TypeInfo ret_type_info;
            if (consume(tokens, (Token::Type)':').type != Token::NONE ||
                consume(tokens, Token::TK_ARROW).type != Token::NONE) {
                ret_type_info = parse_return_type(tokens, ret_type, ret_type_name, is_ret_nullable);
            }
            auto body = parse_block(tokens);

            int existing_vtable_idx = cdef.getMethodVtableIndex(mname.id);
            if (is_override && existing_vtable_idx < 0) {
                throw ParseError("method '" + mname.id + "' marked override does not override any base class method", mname);
            }
            if (existing_vtable_idx >= 0) {
                auto inherited = cdef.vtable_methods[existing_vtable_idx];
                if ((inherited->ret_type == VarType::POINTER) != (ret_type == VarType::POINTER))
                    throw ParseError("override must preserve the pointer return ABI", mname);
                if (is_float_type(inherited->ret_type) != is_float_type(ret_type))
                    throw ParseError("override must preserve the floating-point return ABI", mname);
                if (inherited->params.size() == params_decl.size()) {
                    for (size_t i = 0; i < params_decl.size(); ++i)
                        if (llvm_type_str(inherited->params[i]->getType()) != llvm_type_str(params_decl[i]->getType()))
                            throw ParseError("override must preserve parameter ABI types", mname);
                }
            }

            auto *minfo = new MethodInfo();
            minfo->name = mname.id;
            minfo->location = mname.location();
            minfo->params = params_decl;
            minfo->ret_type = ret_type;
            minfo->ret_type_name = ret_type_name;
            minfo->ret_type_info = ret_type_info;
            minfo->is_ret_nullable = is_ret_nullable || ret_type == VarType::POINTER;
            minfo->body = body;
            minfo->is_abstract = false;
            minfo->is_override = is_override || (existing_vtable_idx >= 0);
            minfo->class_name = class_name;

            if (existing_vtable_idx >= 0) {
                minfo->vtable_index = existing_vtable_idx;
                cdef.vtable_methods[existing_vtable_idx] = minfo;
            } else {
                minfo->vtable_index = (int)cdef.vtable_methods.size();
                cdef.vtable_methods.push_back(minfo);
            }
            cdef.methods[mname.id] = minfo;
        } else {
            throw ParseError("unexpected token in class body", tokens[_pos]);
        }
    }

    if (consume(tokens, (Token::Type)'}').type == Token::NONE)
        throw ParseError("expected '}' to close class", tokens[_pos]);

    // Validation: Concrete class must implement all abstract methods
    if (!cdef.is_abstract) {
        for (auto *m : cdef.vtable_methods) {
            if (m->is_abstract) {
                throw ParseError("class '" + class_name + "' must implement abstract method '" + m->name + "'", name_tok);
            }
        }
    }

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
    tdef.is_abstract = tdef.is_trait = true;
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
        method->is_abstract = true;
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
        bool is_struct = _struct_defs.count(type_name) > 0;
        if (!_defined_types.count(type_name) || (!is_struct && _class_defs[type_name].is_trait))
            throw ParseError("error[impl.unknown_type]: '" + type_name + "' is not a class or struct", impl.type);
        if (!is_struct) {
            bool inherits = !_class_defs[type_name].base_class.empty() || _class_defs[type_name].is_abstract;
            for (auto &entry : _class_defs) inherits = inherits || entry.second.base_class == type_name;
            if (inherits)
                throw ParseError("error[impl.inheritance]: '" + type_name +
                                 "' uses inheritance, which cannot be combined with impl", impl.type);
        }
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

// Keep the declaration at _pos until every type and function is known.
void Parser::take_spec(vector<Token> &tokens) {
    if (!is_spec_file(tokens[_pos].file))
        throw ParseError("error[spec.location]: '" + tokens[_pos].id + "' can only be written in a .spec.dorothy file", tokens[_pos]);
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
        open();
        parse_spec_items(tokens, spec, nullptr, {"uses", "writes", "exposes"});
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
            throw ParseError("expected 'for'; the methods of the type itself are written in 'spec " + spec.trait + "'", tokens[_pos]);
        spec.name = name("type name");
        open();
        parse_spec_items(tokens, spec, nullptr, {"func", "ensures", "writes"});
    } else {
        spec.name = name("type name, 'trait', 'impl' or 'func' after 'spec'");
        if (at_word(tokens, "as")) {
            _pos++;
            spec.stereotype.location = tokens[_pos].location();
            spec.stereotype.name = name("stereotype name");
        }
        open();
        parse_spec_items(tokens, spec, nullptr,
                         {"uses", "writes", "exposes", "invariant", "constructor", "func", "requires", "ensures", "example"});
    }
    if (tokens[_pos].type != Token::TK_EOF) throw ParseError("unexpected text after the declaration", tokens[_pos]);
    return spec;
}

// The items of a spec, or those of one of its methods, up to '}'.
void Parser::parse_spec_items(vector<Token> &tokens, SpecDef &spec, SpecMethod *method, const std::set<string> &allowed) {
    while (consume(tokens, (Token::Type)'}').type == Token::NONE) {
        Token at = tokens[_pos];
        string word = at.type == Token::KW_FUNC ? "func" : at.type == Token::KW_CONSTRUCTOR ? "constructor" :
                      at.type == Token::TK_ID ? at.id : "";
        bool contract = word == "requires" || word == "ensures";
        bool misplaced = contract && !method; // in a type, trait or impl these only appear inside a method
        if (word.empty() || !allowed.count(word) || misplaced)
            throw ParseError(word.empty() ? "unexpected text in a spec" : "'" + word + "' cannot be used here", at);
        if (word == "invariant") {
            ClauseScope scope;
            scope.kind = ContractSt::INVARIANT;
            scope.has_this = true;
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
            bool only_signature = spec.kind == SpecDef::TYPE && consume(tokens, (Token::Type)';').type != Token::NONE;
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
            SpecList &list = in_method ? method->writes : word == "uses" ? spec.uses : word == "writes" ? spec.writes : spec.exposes;
            if (list.present) throw ParseError("'" + word + "' can only be written once", at);
            list = parse_spec_list(tokens, word);
        }
    }
}

// uses only ... ;  |  writes ... ;  |  exposes only ... ;
SpecList Parser::parse_spec_list(vector<Token> &tokens, const string &keyword) {
    SpecList list;
    list.present = true;
    _pos++;
    if (keyword != "writes") {
        if (!at_word(tokens, "only")) throw ParseError("expected 'only' after '" + keyword + "'", tokens[_pos]);
        _pos++;
    }
    if (at_word(tokens, "none") && tokens[_pos + 1].type == (Token::Type)';') {
        _pos += 2;
        return list;
    }
    do {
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
    } while (consume(tokens, (Token::Type)',').type != Token::NONE);
    if (consume(tokens, (Token::Type)';').type == Token::NONE) throw ParseError("expected ';'", tokens[_pos]);
    return list;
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
                return new ImportFunction(id_token.id, args);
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
    if (id_token.id == "main" && ret_type == VarType::POINTER)
        throw ParseError("main must return an integer, not pointer", id_token);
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
                        parse_array_initializer(tokens), vtype);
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

vector<Expression *> Parser::parse_array_initializer(vector<Token> &tokens) {
    // String literal shorthand: "hello" expands to {'h','e','l','l','o',0}
    if (tokens[_pos].type == Token::TK_RAWSTRING) {
        string s = tokens[_pos].id;
        _pos++;
        vector<Expression *> exprs;
        for (unsigned char c : s) exprs.push_back(new IntExp(c));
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

        // String literal → String type (VarType::STRING)
        if (tokens[_pos].type == Token::TK_RAWSTRING) {
            string s = tokens[_pos].id;
            _pos++;
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';'", tokens[_pos]);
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
            ti.generic_args.push_back({VarType::LONG, "", false, {}});
            return new DeclVarSt(new InitializedDeclVar(
                id_token.id, VarType::ARRAY, is_const, init, "Array<long>", false, ti));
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
            auto vals = parse_array_initializer(tokens);
            if (consume(tokens, (Token::Type)';').type == Token::NONE)
                throw ParseError("expected ';'", tokens[_pos]);
            return new DeclVarSt(
                new InitializedDeclArrayVar(id_token.id, num_token.int_val, vals, vtype));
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

Statement *Parser::parse_ifst(vector<Token> &tokens) {
    Statement *true_statement = NULL;
    Statement *else_statement = NULL;
    if (consume(tokens, Token::KW_IF).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %c", _pos), tokens[_pos]);
    auto exp = parse_expression(tokens);
    if (!exp)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    true_statement = parse_statement(tokens);
    if (!true_statement)
        throw ParseError(format("exprected 'statement' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, Token::KW_ELSE).type != Token::NONE) {
        else_statement = parse_statement(tokens);
    }
    return new IfSt(exp, true_statement, else_statement);
}

Statement *Parser::parse_forst(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_FOR).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %c", _pos), tokens[_pos]);
    auto init = parse_expression(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';' at %d", _pos), tokens[_pos]);
    auto cond = parse_expression(tokens);
    if (consume(tokens, (Token::Type)';').type == Token::NONE)
        throw ParseError(format("expected ';' at %d", _pos), tokens[_pos]);
    auto proceed = parse_expression(tokens);
    if (!init || !proceed)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    Statement *body = parse_statement(tokens);
    return new ForSt(init, cond, proceed, body);
}

Statement *Parser::parse_whilest(vector<Token> &tokens) {
    if (consume(tokens, Token::KW_WHILE).type == Token::NONE) return NULL;
    if (consume(tokens, (Token::Type)'(').type == Token::NONE)
        throw ParseError(format("expected '(' at %c", _pos), tokens[_pos]);
    auto exp = parse_expression(tokens);
    if (!exp)
        throw ParseError(format("exprected 'expression' at %d", _pos),
                         tokens[_pos]);
    if (consume(tokens, (Token::Type)')').type == Token::NONE)
        throw ParseError(format("expected ')' at %d", _pos), tokens[_pos]);
    Statement *body = parse_statement(tokens);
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

Expression *Parser::parse_or(vector<Token> &tokens) {
    Expression *exp = parse_and(tokens);
    while (tokens[_pos].type == Token::TK_OR) {
        Token op = consume(tokens, Token::TK_OR);
        Expression *right = parse_and(tokens);
        if (!exp || !right) throw ParseError("expected an expression on both sides of '||'", op);
        exp = new LogicalExp(LogicalExp::OR, exp, right);
    }
    return exp;
}

Expression *Parser::parse_and(vector<Token> &tokens) {
    Expression *exp = parse_eq(tokens);
    while (tokens[_pos].type == Token::TK_AND) {
        Token op = consume(tokens, Token::TK_AND);
        Expression *right = parse_eq(tokens);
        if (!exp || !right) throw ParseError("expected an expression on both sides of '&&'", op);
        exp = new LogicalExp(LogicalExp::AND, exp, right);
    }
    return exp;
}

Expression *Parser::parse_eq(vector<Token> &tokens) {
    Expression *exp = parse_add(tokens);
    if (consume(tokens, Token::TK_EQ).type != Token::NONE) {
        return new EQExp(exp, parse_eq(tokens));
    } else if (consume(tokens, Token::TK_NE).type != Token::NONE) {
        return new NEExp(exp, parse_eq(tokens));
    } else if (consume(tokens, Token::TK_LE).type != Token::NONE) {
        return new LEExp(exp, parse_eq(tokens));
    } else if (consume(tokens, Token::TK_GE).type != Token::NONE) {
        return new GEExp(exp, parse_eq(tokens));
    } else if (consume(tokens, (Token::Type)'<').type != Token::NONE) {
        return new LTExp(exp, parse_eq(tokens));
    } else if (consume(tokens, (Token::Type)'>').type != Token::NONE) {
        return new GTExp(exp, parse_eq(tokens));
    } else {
        return exp;
    }
}

// `+ -` and `* / %` are left-associative: a - b - c is (a - b) - c.
Expression *Parser::parse_add(vector<Token> &tokens) {
    Expression *exp = parse_mul(tokens);
    while (true) {
        if (consume(tokens, (Token::Type)'+').type != Token::NONE) {
            exp = new AddExp(exp, parse_mul(tokens));
        } else if (consume(tokens, (Token::Type)'-').type != Token::NONE) {
            exp = new SubExp(exp, parse_mul(tokens));
        } else {
            return exp;
        }
    }
}
Expression *Parser::parse_mul(vector<Token> &tokens) {
    Expression *exp = parse_unary(tokens);
    while (true) {
        if (consume(tokens, (Token::Type)'*').type != Token::NONE) {
            exp = new MulExp(exp, parse_unary(tokens));
        } else if (consume(tokens, (Token::Type)'/').type != Token::NONE) {
            exp = new DivExp(exp, parse_unary(tokens));
        } else if (consume(tokens, (Token::Type)'%').type != Token::NONE) {
            exp = new ModExp(exp, parse_unary(tokens));
        } else {
            return exp;
        }
    }
}

Expression *Parser::parse_unary(vector<Token> &tokens) {
    if (consume(tokens, (Token::Type)'-').type != Token::NONE) {
        return new SubExp(new IntExp(0), parse_array_index(tokens));
    } else if (_clause && (tokens[_pos].type == (Token::Type)'*' || tokens[_pos].type == (Token::Type)'&')) {
        throw ParseError("error[contract.impure]: a contract cannot use pointers", tokens[_pos]);
    } else if (consume(tokens, (Token::Type)'*').type != Token::NONE) {
        return new Access(parse_unary(tokens));
    } else if (consume(tokens, (Token::Type)'&').type != Token::NONE) {
        return new Address(parse_unary(tokens));
    } else if (tokens[_pos].type == (Token::Type)'!') {
        Token op = tokens[_pos++];
        Expression *exp = parse_unary(tokens);
        if (!exp) throw ParseError("expected an expression after '!'", op);
        return new LogicalExp(LogicalExp::NOT, exp);
    } else {
        return parse_array_index(tokens);
    }
}

Expression *Parser::parse_array_index(vector<Token> &tokens) {
    Expression *base = parse_term(tokens);
    while (true) {
        if (consume(tokens, (Token::Type)'[').type != Token::NONE) {
            Expression *index = parse_expression(tokens);
            if (consume(tokens, (Token::Type)']').type != Token::NONE) {
                base = new ArrayIndex(base, index);
            } else {
                throw ParseError(format("expected ']'"), tokens[_pos]);
            }
        } else if (consume(tokens, (Token::Type)'.').type != Token::NONE) {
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
    if (_class_defs[class_name].is_abstract) {
        throw ParseError("cannot instantiate abstract class '" + class_name + "'", tokens[_pos]);
    }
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
    if (consume(tokens, Token::KW_SUPER).type != Token::NONE) {
        if (_current_class.empty() || _class_defs.at(_current_class).base_class.empty())
            throw ParseError("super requires a derived class body", tokens[_pos]);
        string base = _class_defs.at(_current_class).base_class;
        if (tokens[_pos].type == (Token::Type)'(') {
            if (!_in_constructor)
                throw ParseError("super(...) is only valid in a constructor", tokens[_pos]);
            return new SuperConstructorExp(base, parse_arg(tokens));
        }
        if (consume(tokens, (Token::Type)'.').type == Token::NONE)
            throw ParseError("expected '(' or '.' after super", tokens[_pos]);
        Token name = consume(tokens, Token::TK_ID);
        if (name.type == Token::NONE)
            throw ParseError("expected method name after super.", tokens[_pos]);
        return new CallMethodExp(new SuperExpr(base), name.id, parse_arg(tokens));
    }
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
    if (consume(tokens, Token::KW_THIS).type != Token::NONE) return new ThisExpr();
    if ((token = consume(tokens, Token::TK_ID)).type != Token::NONE) {
        return new Variable(token.id);
    }
    if (consume(tokens, (Token::Type)'(').type != Token::NONE) {
        exp = parse_expression(tokens);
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
    if ((exp = parse_or(tokens))) {
        if (_clause && tokens[_pos].type == (Token::Type)'=')
            throw ParseError("error[contract.impure]: a contract cannot assign; use '==' to compare", tokens[_pos]);
        if (consume(tokens, (Token::Type)'=').type != Token::NONE) {
            return new Assign(exp, parse_expression(tokens));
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

