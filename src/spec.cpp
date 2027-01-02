/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/spec.hpp"

// ===== Signatures =====

string type_text(const TypeInfo &t) {
    string name;
    if (t.is_array()) name = "Array<" + type_text(t.get_element_type()) + ">";
    else if (is_trait_name(t.type_name)) name = "any " + t.type_name;
    else if (!t.type_name.empty()) name = t.type_name;
    else if (!t.flow.empty()) name = t.flow;
    else switch (t.base_type) {
        case VarType::CHAR: name = "char"; break;
        case VarType::INT: name = "int"; break;
        case VarType::FLOAT: name = "float"; break;
        case VarType::DOUBLE: name = "double"; break;
        case VarType::STRING: name = "string"; break;
        case VarType::POINTER: return "pointer";
        default: name = "long";
    }
    return name + (t.is_nullable ? "?" : "");
}

static string params_text(const vector<DeclVar *> &params) {
    string text = "(";
    for (size_t i = 0; i < params.size(); ++i)
        text += (i ? ", " : "") + params[i]->getId() + ": " + type_text(params[i]->getTypeInfo());
    return text + ")";
}

string signature_text(const MethodInfo *m) {
    return "func " + m->name + params_text(m->params) + " -> " + type_text(m->ret_type_info);
}

static bool same_params(const vector<DeclVar *> &a, const vector<DeclVar *> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (type_text(a[i]->getTypeInfo()) != type_text(b[i]->getTypeInfo())) return false;
    return true;
}

bool same_signature(const MethodInfo *a, const MethodInfo *b) {
    return type_text(a->ret_type_info) == type_text(b->ret_type_info) && same_params(a->params, b->params);
}

// ===== The program =====

void write_code_facts(const std::set<CodeFact> &facts, std::ostream &out) {
    static const char *const kinds[] = {"use-type", "use-function", "call-method", "write-field", "impure", "change-field", "use-field"};
    std::set<string> lines;
    for (auto &fact : facts) {
        if (fact.unit.compare(0, 9, "example \"") == 0) continue;
        lines.insert(string(kinds[fact.kind]) + " " + (fact.unit_type.empty() ? "" : fact.unit_type + ".") + fact.unit + " " + fact.location + " " +
                     fact.type + (fact.type.empty() || fact.name.empty() ? "" : ".") + fact.name + (fact.on_this ? " this" : "") +
                     (fact.nested ? " nested" : "") + (fact.callee.empty() ? "" : " " + fact.callee));
    }
    for (auto &line : lines) out << line << "\n";
}

static string unit_text(const CodeFact &fact) {
    return fact.unit_type.empty() ? fact.unit : fact.unit_type + "." + fact.unit;
}

static bool is_struct(const string &name) { return g_struct_defs.count(name) > 0; }

static bool is_class(const string &name) {
    auto it = g_class_defs.find(name);
    return it != g_class_defs.end() && !it->second.is_trait;
}

const map<string, MethodInfo *> *methods_of(const string &type) {
    if (is_struct(type)) return &g_struct_defs.at(type).methods;
    auto it = g_class_defs.find(type);
    return it == g_class_defs.end() ? nullptr : &it->second.methods;
}

const map<string, string> *traits_of(const string &type) {
    if (is_struct(type)) return &g_struct_defs.at(type).traits;
    auto it = g_class_defs.find(type);
    return it == g_class_defs.end() ? nullptr : &it->second.traits;
}

static MethodInfo *find_method(const string &type, const string &name) {
    auto methods = methods_of(type);
    if (!methods) return nullptr;
    auto it = methods->find(name);
    return it == methods->end() ? nullptr : it->second;
}

static const FieldInfo *find_field(const string &type, const string &name) {
    const vector<FieldInfo> *fields = is_struct(type) ? &g_struct_defs.at(type).fields
                                      : is_class(type) ? &g_class_defs.at(type).fields : nullptr;
    if (fields) for (auto &field : *fields) if (field.name == name) return &field;
    return nullptr;
}

// Not just known from its spec.
static bool is_defined(const string &type) {
    if (is_struct(type)) return !g_struct_defs.at(type).location.empty();
    auto it = g_class_defs.find(type);
    return it != g_class_defs.end() && !it->second.location.empty();
}

static string exposed_text(const SpecName &name) { return (name.is_impl ? "impl " : "") + name.name; }

static bool contains(const SpecList &list, const string &owner, const string &name) {
    for (auto &item : list.names) if (item.owner == owner && item.name == name) return true;
    return false;
}

static bool exposes_trait(const SpecList &list, const string &trait) {
    for (auto &item : list.names) if (item.is_impl && item.name == trait) return true;
    return false;
}

static bool exposes_method(const SpecList &list, const MethodInfo *method) {
    if (!method->trait.empty()) return exposes_trait(list, method->trait);
    for (auto &item : list.names) if (!item.is_impl && item.name == method->name) return true;
    return false;
}

// The file of "file:line:column", or "".
static string file_of(const string &location) {
    size_t end = location.rfind(':');
    if (end != string::npos && end > 0) end = location.rfind(':', end - 1);
    return end == string::npos ? "" : location.substr(0, end);
}

// ===== Settings =====

StereotypeRule stereotype_rule(const Settings &settings) {
    StereotypeRule rule;
    const string path = "architecture.requireStereotype";
    auto architecture = settings.root.get("architecture", JsonValue::OBJECT, "architecture");
    if (!architecture) return rule;
    architecture->allow_only({"requireStereotype"}, "architecture");
    auto required = architecture->get("requireStereotype", JsonValue::OBJECT, path);
    if (!required) return rule;
    required->allow_only({"class", "struct"}, path);
    auto read = [&](const string &kind) {
        auto value = required->get(kind, JsonValue::BOOLEAN, path + "." + kind);
        return value && value->boolean ? value->location : "";
    };
    rule.for_class = read("class");
    rule.for_struct = read("struct");
    return rule;
}

// ===== SpecChecker =====

SpecChecker::SpecChecker(const vector<SpecDef> &specs, const vector<Function *> &program,
                         vector<Diagnostic> &warnings, SettingsFinder &settings)
    : _specs(specs), _warnings(warnings), _settings(settings) {
    for (auto function : program) {
        if (dynamic_cast<ImportCHeader *>(function)) _has_c_header = true;
        else if (function->getReceiverStruct().empty()) _functions[function->getName()] = function;
    }
}

void SpecChecker::error(const string &location, const string &code, const string &message) {
    for (auto &other : _errors) // a clause is checked once for each method it applies to
        if (other.location == location && other.message == message) return;
    Diagnostic found;
    found.code = code; found.severity = "error"; found.target = _target; found.message = message; found.location = location;
    _errors.push_back(found);
}

void SpecChecker::warning(const string &location, const string &code, const string &message) {
    Diagnostic found;
    found.code = code; found.severity = "warning"; found.target = _target; found.message = message; found.location = location;
    _warnings.push_back(found);
}

void SpecChecker::unimplemented(const string &location, const string &message) {
    error(location, "unimplemented", message);
    _errors.back().severity = "unimplemented";
}

void SpecChecker::finish() {
    if (!_errors.empty()) throw SpecError(_errors);
}

const SpecDef *SpecChecker::stereotype_of(const string &type) const {
    auto spec = _types.find(type);
    if (spec == _types.end()) return nullptr;
    auto it = _stereotypes.find(spec->second->stereotype.name);
    return it == _stereotypes.end() ? nullptr : it->second;
}

bool SpecChecker::has_spec(const string &name) const {
    return _types.count(name) || _traits.count(name) || _function_specs.count(name);
}

vector<const SpecDef *> SpecChecker::constraints(const string &type, const string &function) const {
    vector<const SpecDef *> result;
    if (type.empty()) {
        auto it = _function_specs.find(function);
        if (it != _function_specs.end()) result.push_back(it->second);
        return result;
    }
    auto it = _types.find(type);
    if (it != _types.end()) result.push_back(it->second);
    if (auto stereotype = stereotype_of(type)) result.push_back(stereotype);
    return result;
}

void SpecChecker::check_declarations(bool require_spec) {
    for (auto &spec : _specs) {
        _target = spec.name;
        string key = spec.kind == SpecDef::IMPL ? spec.trait + " for " + spec.name : spec.name;
        auto &table = spec.kind == SpecDef::TYPE ? _types : spec.kind == SpecDef::TRAIT ? _traits :
                      spec.kind == SpecDef::IMPL ? _impls : spec.kind == SpecDef::FUNCTION ? _function_specs :
                      _stereotypes;
        auto previous = table.insert({key, &spec});
        if (!previous.second)
            error(spec.location, "spec.duplicate", "'" + key + "' already has a " +
                  (spec.kind == SpecDef::STEREOTYPE ? "stereotype" : "spec") + " at " + previous.first->second->location);
    }
    for (auto &spec : _specs) {
        _target = spec.name;
        if (spec.kind == SpecDef::TYPE) check_type(spec);
        else if (spec.kind == SpecDef::FUNCTION) check_function(spec);
        else if (spec.kind != SpecDef::STEREOTYPE) check_trait_methods(spec);
    }
    if (require_spec) {
        auto require = [&](const string &what, const string &name, const string &location) {
            if (has_spec(name)) return;
            _target = name;
            string keyword = what == "function" ? "func" : what;
            error(location, "spec.required", what + " " + name + " has no spec; write 'spec " + keyword + " " + name + "' in a .spec.dorothy file");
        };
        for (auto &entry : g_class_defs) if (!entry.second.is_trait) require("class", entry.first, entry.second.location);
        for (auto &entry : g_struct_defs) require("struct", entry.first, entry.second.location);
        for (auto &entry : _functions)
            if (!entry.second->isImport() && entry.first != "main") require("function", entry.first, entry.second->location);
    }
    finish();
}

// The type has a stereotype if it needs one, and its spec is one that the
// stereotype allows. This does not depend on the implementation.
void SpecChecker::check_role(const SpecDef &spec) {
    const string kind = spec.is_struct ? "struct" : "class", &name = spec.stereotype.name;
    if (name.empty()) {
        auto settings = _settings.find(file_of(spec.location));
        if (!settings) return;
        auto rule = stereotype_rule(*settings);
        const string &required = spec.is_struct ? rule.for_struct : rule.for_class;
        if (required.empty()) return;
        error(spec.location, "stereotype.required", kind + " " + spec.name + " requires a stereotype\n  required by " +
              settings->file + " (architecture.requireStereotype." + kind + ")");
        _errors.back().related.push_back(required);
        return;
    }
    auto stereotype = stereotype_of(spec.name);
    if (!stereotype) return error(spec.stereotype.location, "stereotype.unknown", "'" + name + "' is not a stereotype");
    if (!stereotype->only_kind.empty() && stereotype->only_kind != kind)
        error(spec.stereotype.location, "stereotype.kind", kind + " " + spec.name + " cannot have stereotype " + name +
              ", which is for a " + stereotype->only_kind + " at " + stereotype->location);
    if (stereotype->no_fields)
        for (auto &field : spec.fields)
            error(field.location, "stereotype.property", spec.name + " cannot have the property '" + field.name +
                  "'; stereotype " + name + " has 'var none' at " + stereotype->location);
}

void SpecChecker::check_type(const SpecDef &spec) {
    const string &type = spec.name;
    check_role(spec);
    const char *keyword = spec.is_struct ? "struct" : "class";
    if (!is_defined(type)) return unimplemented(spec.location, string(keyword) + " " + type);
    const char *actual = is_struct(type) ? "struct" : is_class(type) ? "class" : "trait";
    if (string(actual) != keyword)
        return error(spec.location, "spec.kind", "'" + type + "' is a " + actual + "; write 'spec " + actual + " " + type + "'");
    check_fields(spec, type);
    if (spec.constructor.signature) {
        auto declared = spec.constructor.signature;
        auto constructor = is_struct(type) ? g_struct_defs.at(type).constructor : g_class_defs.at(type).constructor;
        vector<DeclVar *> params;
        if (constructor) params = constructor->param_decls;
        if (!same_params(declared->params, params))
            error(declared->location, "spec.signature", "constructor" + params_text(declared->params) +
                  " differs from constructor" + params_text(params) + " of " + type);
    }
    for (auto &method : spec.methods) {
        auto signature = method.signature;
        auto actual = find_method(type, signature->name);
        if (!actual)
            unimplemented(signature->location, type + ": " + signature_text(signature));
        else if (!actual->trait.empty())
            error(signature->location, "spec.trait_method", "'" + signature->name + "' belongs to trait " + actual->trait +
                  "; write it in 'spec trait " + actual->trait + "' or 'spec impl " + actual->trait + " for " + type + "'");
        else if (!same_signature(signature, actual))
            error(signature->location, "spec.signature", "'" + signature_text(signature) + "' differs from '" +
                  signature_text(actual) + "' at " + actual->location);
    }
    check_exposed(spec, type);
    if (auto stereotype = stereotype_of(type)) {
        check_fields(*stereotype, type);
        check_stereotype_methods(*stereotype, type);
        check_exposed(*stereotype, type);
    }
}

static string field_text(const string &name, const TypeInfo &type, bool is_weak) {
    return (is_weak ? "weak var " : "var ") + name + ": " + type_text(type);
}

// The type has every property of its spec or stereotype. It can have more.
void SpecChecker::check_fields(const SpecDef &constraint, const string &type) {
    bool by_role = constraint.kind == SpecDef::STEREOTYPE;
    for (auto &field : constraint.fields) {
        string text = field_text(field.name, field.type, field.is_weak);
        auto actual = find_field(type, field.name);
        const string &location = by_role ? _types.at(type)->location : field.location;
        if (!actual) {
            unimplemented(location, type + ": " + text + (by_role ? " (stereotype " + constraint.name + ")" : ""));
            continue;
        }
        string actual_text = field_text(actual->name, actual->type_info, actual->is_weak);
        if (text != actual_text)
            error(location, "spec.signature", "'" + text + "'" +
                  (by_role ? " of stereotype " + constraint.name + " at " + field.location : "") +
                  " differs from '" + actual_text + "' of " + type);
    }
}

// The type has every method of its stereotype. The method of a trait counts.
void SpecChecker::check_stereotype_methods(const SpecDef &stereotype, const string &type) {
    const string &location = _types.at(type)->location;
    for (auto &method : stereotype.methods) {
        string text = signature_text(method.signature);
        auto actual = find_method(type, method.signature->name);
        if (!actual)
            unimplemented(location, type + ": " + text + " (stereotype " + stereotype.name + ")");
        else if (!same_signature(method.signature, actual))
            error(location, "spec.signature", "'" + text + "' of stereotype " + stereotype.name + " at " +
                  method.signature->location + " differs from '" + signature_text(actual) + "' at " + actual->location);
    }
}

// Everything exposed exists, and every implemented trait is exposed.
void SpecChecker::check_exposed(const SpecDef &constraint, const string &type) {
    if (!constraint.exposes.present) return;
    auto traits = traits_of(type);
    string by = constraint.kind == SpecDef::STEREOTYPE ? " (stereotype " + constraint.name + ")" : "";
    string where = by.empty() ? "" : _types.at(type)->location;
    for (auto &item : constraint.exposes.names) {
        const string &location = where.empty() ? item.location : where;
        if (item.is_impl) {
            if (!traits->count(item.name)) unimplemented(location, "impl " + item.name + " for " + type + by);
            continue;
        }
        auto method = find_method(type, item.name);
        if (!method) unimplemented(location, "method '" + item.name + "' of " + type + by);
        else if (!method->trait.empty())
            error(location, "constraint.unknown", "'" + item.name + "' belongs to trait " + method->trait +
                  "; write 'impl " + method->trait + "'" + by);
    }
    for (auto &entry : *traits)
        if (!exposes_trait(constraint.exposes, entry.first))
            error(entry.second, "exposes.trait", type + " cannot implement " + entry.first +
                  ", which is not in 'exposes only' at " + constraint.location);
}

void SpecChecker::check_trait_methods(const SpecDef &spec) {
    const string &trait = spec.kind == SpecDef::TRAIT ? spec.name : spec.trait;
    if (!is_trait_name(trait)) {
        unimplemented(spec.location, "trait " + trait);
        return;
    }
    if (spec.kind == SpecDef::IMPL) {
        if (_types.count(spec.name) && !is_defined(spec.name)) return; // reported for the type
        auto traits = is_struct(spec.name) || is_class(spec.name) ? traits_of(spec.name) : nullptr;
        if (!traits || !traits->count(trait)) unimplemented(spec.location, "impl " + trait + " for " + spec.name);
    }
    for (auto &method : spec.methods) {
        auto declared = find_method(trait, method.signature->name);
        if (!declared)
            unimplemented(method.signature->location, "trait " + trait + ": " + signature_text(method.signature));
        else if (!same_signature(method.signature, declared))
            error(method.signature->location, "spec.signature", "'" + signature_text(method.signature) + "' differs from '" +
                  signature_text(declared) + "' at " + declared->location);
    }
}

void SpecChecker::check_function(const SpecDef &spec) {
    auto signature = spec.methods[0].signature;
    auto it = _functions.find(spec.name);
    if (it == _functions.end() || it->second->isImport()) {
        unimplemented(spec.location, signature_text(signature));
        return;
    }
    MethodInfo actual;
    actual.name = spec.name;
    actual.params = it->second->getArgs();
    actual.ret_type_info = it->second->getReturnTypeInfo();
    if (!same_signature(signature, &actual))
        error(spec.location, "spec.signature", "'" + signature_text(signature) + "' differs from '" +
              signature_text(&actual) + "' at " + it->second->location);
}

// Why a method, or a function when `type` is empty, cannot be called in a
// contract. The code of every class that may be behind `type` counts.
string SpecChecker::impurity(const string &type, const string &name, std::set<string> &visited) const {
    vector<string> units;
    if (type.empty()) {
        auto function = _functions.find(name);
        if (function == _functions.end() || function->second->isImport()) return "'" + name + "' is a C function";
        units.push_back(name);
    } else if (is_struct(type)) {
        units.push_back(type + "." + name);
    } else {
        for (auto &entry : g_class_defs) {
            auto &c = entry.second;
            if (c.is_trait || !(c.name == type || c.traits.count(type))) continue;
            auto method = c.getMethod(name);
            if (method) units.push_back(method->class_name + "." + name);
        }
    }
    for (auto &unit : units) {
        if (!visited.insert(unit).second) continue;
        auto facts = _units.find(unit);
        if (facts == _units.end()) continue;
        for (auto fact : facts->second) {
            string reason = impurity(*fact, visited);
            if (reason.empty()) continue;
            if (fact->kind == CodeFact::IMPURE) reason = "'" + unit + "' " + reason;
            return reason.back() == ')' || fact->location.empty() ? reason : reason + " (" + fact->location + ")";
        }
    }
    return "";
}

string SpecChecker::impurity(const CodeFact &fact, std::set<string> &visited) const {
    if (fact.kind == CodeFact::IMPURE) return fact.name;
    if (fact.kind == CodeFact::USE_FUNCTION) return impurity("", fact.name, visited);
    if (fact.kind == CodeFact::CALL_METHOD) return impurity(fact.type, fact.name, visited);
    return "";
}

// A field of an invariant only changes in the type's own code, through `this`.
void SpecChecker::check_invariant_write(const CodeFact &fact, const map<string, std::set<string>> &invariants) {
    auto fields = invariants.find(fact.type);
    if (fields == invariants.end() || !fields->second.count(fact.name)) return;
    if (fact.unit_type == fact.type && fact.on_this) return;
    if (fact.kind == CodeFact::FIELD_CALL) {
        std::set<string> visited;
        size_t dot = fact.callee.find('.');
        if (impurity(fact.callee.substr(0, dot), fact.callee.substr(dot + 1), visited).empty()) return;
    }
    error(fact.location, "invariant.write", _target + " changes " + fact.type + "." + fact.name +
          ", which an invariant uses; only " + fact.type + " can change it, through 'this'");
}

void SpecChecker::check_code(const CodeRecord &record, const map<string, std::set<string>> &invariants) {
    auto &facts = record.code;
    for (auto &fact : facts) _units[unit_text(fact)].push_back(&fact);
    for (auto &fact : record.contracts) {
        std::set<string> visited;
        _target = fact.unit_type;
        if (fact.kind == CodeFact::ACCESS_FIELD) check_access(fact);
        string reason = impurity(fact, visited);
        if (reason.empty()) continue;
        error(fact.location, "contract.impure", string("a contract cannot have effects: ") +
              (fact.kind == CodeFact::IMPURE ? "it " : "") + reason);
    }
    for (auto &spec : _specs) {
        _target = spec.name;
        check_names(spec, facts);
        if (spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL)
            for (auto &method : spec.methods)
                if (method.writes.present) check_method_writes(spec, method, facts);
    }
    for (auto &fact : facts) {
        _target = unit_text(fact);
        if (fact.kind == CodeFact::WRITE_FIELD || fact.kind == CodeFact::FIELD_CALL) check_invariant_write(fact, invariants);
        if (fact.kind == CodeFact::WRITE_FIELD) check_write(fact);
        else if (fact.kind < CodeFact::WRITE_FIELD) check_uses(fact);
        check_used(fact);
        if (fact.kind == CodeFact::CALL_METHOD) check_call(fact);
        if (fact.kind == CodeFact::ACCESS_FIELD) check_access(fact);
    }
    finish();
}

void SpecChecker::check_names(const SpecDef &spec, const std::set<CodeFact> &facts) {
    for (auto &item : spec.uses.names) {
        const string &name = item.name;
        if (_stereotypes.count(name)) continue;
        auto function = _functions.find(name);
        if (is_struct(name) || g_class_defs.count(name) ||
            (function != _functions.end() && !function->second->isImport())) {
            if (!has_spec(name) && name != spec.name)
                warning(item.location, "uses.unspecified", "'" + name + "' has no spec, so what it does is not checked");
            continue;
        }
        bool known = function != _functions.end();
        for (auto &fact : facts) known = known || (fact.kind == CodeFact::USE_FUNCTION && fact.name == name);
        if (known) continue;
        // The functions of a C header are only known when code is generated.
        if (_has_c_header)
            warning(item.location, "constraint.unknown", "'" + name + "' is not in this program; it is taken to be a C function");
        else
            error(item.location, "constraint.unknown", "'" + name + "' is not a type, function or stereotype");
    }
    if (spec.kind == SpecDef::STEREOTYPE)
        for (auto &item : spec.exposes.names)
            if (item.is_impl && !is_trait_name(item.name))
                error(item.location, "constraint.unknown", "'" + item.name + "' is not a trait");
    for (auto &item : spec.used_by.names) {
        const string &name = item.name; // `main` is not in every program that has the stereotype
        auto function = _functions.find(name);
        if (_stereotypes.count(name) || is_struct(name) || is_class(name) || name == "main" ||
            (function != _functions.end() && !function->second->isImport())) continue;
        error(item.location, "constraint.unknown", "'" + name + "' is not a class, struct, function or stereotype");
    }
    check_written_fields(spec, spec.writes);
    for (auto &method : spec.methods) check_written_fields(spec, method.writes);
}

void SpecChecker::check_written_fields(const SpecDef &spec, const SpecList &writes) {
    bool has_this = spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL;
    for (auto &item : writes.names) {
        if (item.owner == "this" && !has_this)
            error(item.location, "constraint.unknown", "'this' cannot be used here");
        else if (!find_field(item.owner == "this" ? spec.name : item.owner, item.name))
            error(item.location, "constraint.unknown", "there is no field '" + item.owner + "." + item.name + "'");
    }
}

void SpecChecker::check_uses(const CodeFact &fact) {
    const string &name = fact.kind == CodeFact::USE_FUNCTION ? fact.name : fact.type;
    if (name == fact.unit_type || (fact.kind == CodeFact::USE_FUNCTION && fact.unit_type.empty() && name == fact.unit)) return;
    auto active = constraints(fact.unit_type, fact.unit);
    for (auto constraint : active) // the traits a type exposes are part of its own interface
        if (constraint->exposes.present && exposes_trait(constraint->exposes, name)) return;
    auto stereotype = fact.kind == CodeFact::USE_FUNCTION ? nullptr : stereotype_of(name);
    for (auto constraint : active) {
        if (!constraint->uses.present || contains(constraint->uses, "", name) ||
            (stereotype && contains(constraint->uses, "", stereotype->name))) continue;
        error(fact.location, "uses.violation", unit_text(fact) + " uses '" + name +
              "', which is not in 'uses only' at " + constraint->location);
    }
}

// Only what `used only by` lists uses a type with that stereotype.
void SpecChecker::check_used(const CodeFact &fact) {
    if (fact.type.empty() || fact.type == fact.unit_type) return;
    auto stereotype = stereotype_of(fact.type);
    if (!stereotype || !stereotype->used_by.present) return;
    const string &user = fact.unit_type.empty() ? fact.unit : fact.unit_type;
    if (user.compare(0, 9, "example \"") == 0) return; // a test
    auto role = fact.unit_type.empty() ? nullptr : stereotype_of(user);
    if (contains(stereotype->used_by, "", user) || (role && contains(stereotype->used_by, "", role->name))) return;
    error(fact.location, "used.violation", unit_text(fact) + " uses '" + fact.type + "', but is not in 'used only by' of stereotype " +
          stereotype->name + " at " + stereotype->location);
}

void SpecChecker::check_write(const CodeFact &fact) {
    if (fact.type == fact.unit_type) return;
    auto active = constraints(fact.unit_type, fact.unit);
    if (!_types.count(fact.type) && (active.empty() || fact.nested)) return;
    string field = fact.type + "." + fact.name;
    auto &specs = fact.unit_type.empty() ? _function_specs : _types;
    auto own = specs.find(fact.unit_type.empty() ? fact.unit : fact.unit_type);
    if (own == specs.end() || !contains(own->second->writes, fact.type, fact.name)) {
        error(fact.location, "writes.violation", unit_text(fact) + " writes " + field + " without 'writes " + field + "'" +
              (own == specs.end() ? "" : " in its spec at " + own->second->location));
        return;
    }
    // A stereotype is an upper bound; it does not allow the write by itself.
    auto stereotype = fact.unit_type.empty() ? nullptr : stereotype_of(fact.unit_type);
    if (stereotype && stereotype->writes.present && !contains(stereotype->writes, fact.type, fact.name))
        error(fact.location, "writes.violation", unit_text(fact) + " writes " + field +
              ", which stereotype " + stereotype->name + " does not allow");
}

// The method, and those it calls on `this`, only write what is listed.
void SpecChecker::check_method_writes(const SpecDef &spec, const SpecMethod &method, const std::set<CodeFact> &facts) {
    std::set<string> reached{method.signature->name};
    vector<string> pending{method.signature->name};
    while (!pending.empty()) {
        string unit = pending.back();
        pending.pop_back();
        for (auto &fact : facts) {
            if (fact.unit_type != spec.name || fact.unit != unit) continue;
            if (fact.kind == CodeFact::CALL_METHOD && fact.on_this && reached.insert(fact.name).second)
                pending.push_back(fact.name);
            if (fact.kind != CodeFact::WRITE_FIELD || fact.nested) continue;
            bool own = fact.type == spec.name;
            if (contains(method.writes, fact.type, fact.name) || (own && contains(method.writes, "this", fact.name))) continue;
            string through = unit == method.signature->name ? "" : " (called by " + method.signature->name + ")";
            error(fact.location, "writes.violation", unit_text(fact) + through + " writes " + (own ? "this" : fact.type) + "." +
                  fact.name + ", which is not in 'writes' of " + method.signature->name + " at " + method.signature->location);
        }
    }
}

// Code outside a type only refers to the properties in its spec.
void SpecChecker::check_access(const CodeFact &fact) {
    if (fact.type == fact.unit_type) return;
    auto spec = _types.find(fact.type);
    if (spec == _types.end()) return;
    for (auto constraint : constraints(fact.type, "")) // what a stereotype requires is a part of the spec
        for (auto &field : constraint->fields) if (field.name == fact.name) return;
    error(fact.location, "property.access", unit_text(fact) + " refers to " + fact.type + "." + fact.name +
          ", which is not in the spec of " + fact.type + " at " + spec->second->location);
}

void SpecChecker::check_call(const CodeFact &fact) {
    if (fact.type == fact.unit_type) return;
    auto method = find_method(fact.type, fact.name);
    if (!method) return;
    for (auto constraint : constraints(fact.type, ""))
        if (constraint->exposes.present && !exposes_method(constraint->exposes, method)) {
            error(fact.location, "exposes.call", unit_text(fact) + " calls " + fact.type + "." + fact.name +
                  ", which is not in 'exposes only' at " + constraint->location);
            return;
        }
}
