/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// Reports the names that the code uses but nothing declares. This runs on what
// the user wrote, before the code for the contracts is added to it.
#include <set>

#include "../include/contract.hpp"
#include "../include/typechecker.hpp"

namespace {

class NameChecker {
    std::set<string> _functions;
    bool _has_c_header = false;
    // The variables of the function so far. Both backends can use one anywhere
    // after its declaration, also after the block that declares it.
    std::set<string> _variables;
    string _target; // what is being checked
    vector<Diagnostic> _errors;
    // The methods that come from one default method share its positions.
    std::set<pair<string, string>> _reported;

    void error(const string &location, const string &code, const string &message) {
        if (!location.empty() && !_reported.insert({location, message}).second) return;
        Diagnostic d;
        d.code = code;
        d.severity = "error";
        d.target = _target;
        d.message = message;
        d.location = location;
        _errors.push_back(d);
    }

    void variable(const Variable *v) {
        if (_variables.count(v->getVarName())) return;
        error(v->location, "undefined.variable", "undefined variable '" + v->getVarName() + "'");
    }

    void function(const string &name, const string &location) {
        // The functions of a C header are only known when code is generated.
        if (_has_c_header || _functions.count(name) || is_runtime_c_function(name)) return;
        error(location, "undefined.function", "undefined function '" + name + "'");
    }

    void expr(const Expression *e) {
        if (!e) return;
        if (auto v = dynamic_cast<const Variable *>(e)) return variable(v);
        if (auto assign = dynamic_cast<const Assign *>(e)) {
            expr(assign->getLeftSide());
            expr(assign->getExpr());
            return;
        }
        if (auto init = dynamic_cast<const StructInit *>(e)) return struct_init(init);
        if (auto call = dynamic_cast<const CallFuncExp *>(e)) function(call->getId(), call->location);
        for (auto part : parts_of(e)) expr(part);
    }

    // Without a constructor, `x=1` in `Point(x=1)` names a field.
    void struct_init(const StructInit *init) {
        auto def = g_struct_defs.find(init->getStructName());
        bool fields = def != g_struct_defs.end() && !def->second.constructor;
        for (auto arg : init->getArgs()) {
            auto assign = dynamic_cast<const Assign *>(arg);
            auto name = assign ? dynamic_cast<const Variable *>(assign->getLeftSide()) : nullptr;
            expr(fields && name && def->second.fieldIndex(name->getVarName()) >= 0 ? assign->getExpr() : arg);
        }
    }

    // `break;` is parsed as the use of a variable. It is rejected even when
    // there is such a variable, as it would do nothing.
    bool unsupported(const ExpressionSt *s) {
        auto v = dynamic_cast<const Variable *>(s->getExpr());
        if (!v || (v->getVarName() != "break" && v->getVarName() != "continue")) return false;
        error(v->location, "unsupported.statement", "'" + v->getVarName() + "' is not supported");
        return true;
    }

    void stmt(const Statement *s) {
        if (!s) return;
        if (auto block = dynamic_cast<const Block *>(s)) {
            for (auto child : block->getStatements()) stmt(child);
        } else if (auto d = dynamic_cast<const DeclVarSt *>(s)) {
            auto decl = d->getDecl();
            if (auto init = dynamic_cast<const InitializedDeclVar *>(decl)) expr(init->getInit());
            if (auto array = dynamic_cast<const InitializedDeclArrayVar *>(decl))
                for (auto value : array->getValues()) expr(value);
            _variables.insert(decl->getId());
        } else if (auto i = dynamic_cast<const IfSt *>(s)) {
            expr(i->getCond());
            stmt(i->getTrueSt());
            stmt(i->getFalseSt());
        } else if (auto w = dynamic_cast<const WhileSt *>(s)) {
            expr(w->getCond());
            stmt(w->getBody());
        } else if (auto f = dynamic_cast<const ForSt *>(s)) {
            expr(f->getInit());
            expr(f->getCond());
            expr(f->getProceed());
            stmt(f->getBody());
        } else if (auto r = dynamic_cast<const ReturnSt *>(s)) {
            expr(r->getExpr());
        } else if (auto e = dynamic_cast<const ExpressionSt *>(s)) {
            if (!unsupported(e)) expr(e->getExpr());
        } else if (auto call = dynamic_cast<const CallMethodSt *>(s)) {
            expr(call->getCall());
        } else if (auto call = dynamic_cast<const CallFuncSt *>(s)) {
            function(call->getId(), call->location);
            for (auto arg : call->getArgs()) expr(arg);
        } else if (auto expect = dynamic_cast<const ContractSt *>(s)) {
            expr(expect->getCond());
        }
    }

    void unit(const string &target, const Statement *code, const vector<DeclVar *> &params) {
        _target = target;
        _variables.clear();
        for (auto param : params) _variables.insert(param->getId());
        stmt(code);
    }

public:
    void check(const vector<Function *> &program) {
        for (auto f : program) {
            if (dynamic_cast<ImportCHeader *>(f)) _has_c_header = true;
            else _functions.insert(f->getName());
        }
        for (auto &entry : g_class_defs) {
            auto &c = entry.second;
            if (c.constructor) unit(c.name + ".constructor", c.constructor->body, c.constructor->param_decls);
            // First, so that an error in a default method names the trait.
            for (auto method : c.trait_defaults) unit(c.name + "." + method->name, method->body, method->params);
        }
        for (auto &entry : g_class_defs)
            for (auto &method : entry.second.methods)
                unit(entry.first + "." + method.first, method.second->body, method.second->params);
        for (auto &entry : g_struct_defs) {
            auto &s = entry.second;
            if (s.constructor) unit(s.name + ".constructor", s.constructor->body, s.constructor->param_decls);
        }
        // This includes the methods of the structs.
        for (auto f : program)
            if (!f->isImport()) unit(f->label.empty() ? f->getName() : f->label, f->getBody(), f->getArgs());
        if (!_errors.empty()) throw SpecError(_errors);
    }
};

} // namespace

void check_names(const vector<Function *> &program) { NameChecker().check(program); }
