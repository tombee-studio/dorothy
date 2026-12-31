/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/spec.hpp"

// ===== Signatures =====

string type_text(const TypeInfo &t) {
    string name;
    if (t.is_array()) name = "Array<" + type_text(t.get_element_type()) + ">";
    else if (is_trait_name(t.type_name)) name = "any " + t.type_name;
    else if (!t.type_name.empty()) name = t.type_name;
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

static bool has_field(const string &type, const string &name) {
    const vector<FieldInfo> *fields = is_struct(type) ? &g_struct_defs.at(type).fields
                                      : is_class(type) ? &g_class_defs.at(type).fields : nullptr;
    if (fields) for (auto &field : *fields) if (field.name == name) return true;
    return false;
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

// ===== SpecChecker =====

SpecChecker::SpecChecker(const vector<SpecDef> &specs, const vector<Function *> &program,
                         vector<string> &warnings)
    : _specs(specs), _warnings(warnings) {
    for (auto function : program) {
        if (dynamic_cast<ImportCHeader *>(function)) _has_c_header = true;
        else if (function->getReceiverStruct().empty()) _functions[function->getName()] = function;
    }
}

static string at(const string &location) { return location.empty() ? "" : location + ": "; }

void SpecChecker::error(const string &location, const string &code, const string &message) {
    _errors.push_back(at(location) + "error[" + code + "]: " + message);
}

void SpecChecker::warning(const string &location, const string &code, const string &message) {
    _warnings.push_back(at(location) + "warning[" + code + "]: " + message);
}

void SpecChecker::unimplemented(const string &location, const string &message) {
    _errors.push_back(at(location) + "unimplemented: " + message);
}

void SpecChecker::finish() {
    if (_errors.empty()) return;
    string text;
    for (auto &message : _errors) text += (text.empty() ? "" : "\n") + message;
    throw CompileError(text.c_str());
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

void SpecChecker::check_declarations() {
    for (auto &spec : _specs) {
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
        if (spec.kind == SpecDef::TYPE) check_type(spec);
        else if (spec.kind == SpecDef::FUNCTION) check_function(spec);
        else if (spec.kind != SpecDef::STEREOTYPE) check_trait_methods(spec);
    }
    finish();
}

void SpecChecker::check_type(const SpecDef &spec) {
    const string &type = spec.name;
    if (!spec.stereotype.name.empty() && !_stereotypes.count(spec.stereotype.name))
        error(spec.stereotype.location, "stereotype.unknown", "'" + spec.stereotype.name + "' is not a stereotype");
    if (!is_struct(type) && !is_class(type)) {
        if (is_trait_name(type)) error(spec.location, "spec.signature", "'" + type + "' is a trait; write 'spec trait " + type + "'");
        else unimplemented(spec.location, "type " + type);
        return;
    }
    if (is_class(type)) {
        bool inherits = !g_class_defs.at(type).base_class.empty() || g_class_defs.at(type).is_abstract;
        for (auto &entry : g_class_defs) inherits = inherits || entry.second.base_class == type;
        if (inherits) {
            error(spec.location, "spec.inheritance", "'" + type + "' uses inheritance, which cannot be combined with spec");
            return;
        }
    }
    if (spec.constructor) {
        auto constructor = is_struct(type) ? g_struct_defs.at(type).constructor : g_class_defs.at(type).constructor;
        vector<DeclVar *> params;
        if (constructor) params = constructor->param_decls;
        if (!same_params(spec.constructor->params, params))
            error(spec.constructor->location, "spec.signature", "constructor" + params_text(spec.constructor->params) +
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
    if (auto stereotype = stereotype_of(type)) check_exposed(*stereotype, type);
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

void SpecChecker::check_code(const std::set<CodeFact> &facts) {
    for (auto &spec : _specs) {
        check_names(spec, facts);
        if (spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL)
            for (auto &method : spec.methods)
                if (method.writes.present) check_method_writes(spec, method, facts);
    }
    for (auto &fact : facts) {
        if (fact.kind == CodeFact::WRITE_FIELD) check_write(fact);
        else check_uses(fact);
        if (fact.kind == CodeFact::CALL_METHOD) check_call(fact);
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
    check_written_fields(spec, spec.writes);
    for (auto &method : spec.methods) check_written_fields(spec, method.writes);
}

void SpecChecker::check_written_fields(const SpecDef &spec, const SpecList &writes) {
    bool has_this = spec.kind == SpecDef::TYPE || spec.kind == SpecDef::IMPL;
    for (auto &item : writes.names) {
        if (item.owner == "this" && !has_this)
            error(item.location, "constraint.unknown", "'this' cannot be used here");
        else if (!has_field(item.owner == "this" ? spec.name : item.owner, item.name))
            error(item.location, "constraint.unknown", "there is no field '" + item.owner + "." + item.name + "'");
    }
}

static string unit_text(const CodeFact &fact) {
    return fact.unit_type.empty() ? fact.unit : fact.unit_type + "." + fact.unit;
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
