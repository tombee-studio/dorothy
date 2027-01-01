/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// Reports the names that the code uses but nothing declares, and assignments to
// constants. This runs on what the user wrote, before the code for the contracts
// is added to it.
#include <map>
#include <set>

#include "../include/contract.hpp"
#include "../include/typechecker.hpp"

namespace {

class NameChecker {
    std::set<string> _functions;
    vector<string> _c_headers;
    // The variables of the function so far. Both backends can use one anywhere
    // after its declaration, also after the block that declares it.
    std::map<string, const DeclVar *> _variables;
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

    // The variable that an assignment to `target` changes, or null when that is not known.
    const Variable *changed(const Expression *target) const {
        if (auto variable = dynamic_cast<const Variable *>(target)) return variable;
        if (auto member = dynamic_cast<const MemberAccess *>(target)) return changed(member->getObject());
        if (auto access = dynamic_cast<const Access *>(target)) return pointed(access->children().front());
        auto index = dynamic_cast<const ArrayIndex *>(target);
        if (!index) return nullptr;
        auto variable = changed(index->getPointer());
        return variable ? variable : pointed(index->getPointer());
    }

    // The variable that `address` points into: the array in `a` and `a + 1`, and the variable in `&n`.
    const Variable *pointed(const Expression *address) const {
        if (auto variable = dynamic_cast<const Variable *>(address))
            return dynamic_cast<const DeclArrayVar *>(declaration(variable)) ? variable : nullptr;
        if (dynamic_cast<const Address *>(address)) return changed(address->children().front());
        if (auto sum = dynamic_cast<const AddExp *>(address)) {
            auto variable = pointed(sum->getLeft());
            return variable ? variable : pointed(sum->getRight());
        }
        // The difference of two addresses is a number.
        auto difference = dynamic_cast<const SubExp *>(address);
        return difference && is_count(difference->getRight()) ? pointed(difference->getLeft()) : nullptr;
    }

    bool is_count(const Expression *e) const {
        auto declared = declaration(dynamic_cast<const Variable *>(e));
        return dynamic_cast<const IntExp *>(e) || (declared && !dynamic_cast<const DeclArrayVar *>(declared) &&
               (declared->getType() == VarType::INT || declared->getType() == VarType::LONG || declared->getType() == VarType::CHAR));
    }

    const DeclVar *declaration(const Variable *variable) const {
        auto it = variable ? _variables.find(variable->getVarName()) : _variables.end();
        return it != _variables.end() ? it->second : nullptr;
    }

    // A constant, its fields and its elements cannot be assigned.
    void assigned(const Expression *target) {
        auto root = changed(target);
        auto declared = declaration(root);
        if (!declared || !declared->isConst()) return;
        error(root->location, "constant.assign",
              "cannot assign to " + string(root == target ? "" : "a part of ") + "constant '" + root->getVarName() +
              "'; declare it with 'var' to change it");
    }

    void function(const string &name, const string &location) {
        // A header that clang cannot read may declare any function.
        if (_functions.count(name) || c_function(_c_headers, name) || !c_headers_are_known(_c_headers)) return;
        error(location, "undefined.function", "undefined function '" + name + "'" +
              (_c_headers.empty() ? "" : "; no C header that the program imports declares it, and a C macro cannot be called"));
    }

    void expr(const Expression *e) {
        if (!e) return;
        if (auto v = dynamic_cast<const Variable *>(e)) return variable(v);
        if (auto assign = dynamic_cast<const Assign *>(e)) {
            expr(assign->getLeftSide());
            assigned(assign->getLeftSide());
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

    // The variables that the declarations of a block hide are visible again after it.
    void scope(const vector<Statement *> &statements) {
        std::map<string, const DeclVar *> hidden;
        for (auto s : statements) {
            auto d = dynamic_cast<const DeclVarSt *>(s);
            auto outer = d ? _variables.find(d->getDecl()->getId()) : _variables.end();
            if (outer != _variables.end()) hidden.insert(*outer);
        }
        for (auto s : statements) stmt(s);
        for (auto &variable : hidden) _variables[variable.first] = variable.second;
    }

    // The code of a branch or a loop is a block, also without braces.
    void body(Statement *s) {
        if (dynamic_cast<Block *>(s)) stmt(s);
        else scope({s});
    }

    void stmt(const Statement *s) {
        if (!s) return;
        if (auto block = dynamic_cast<const Block *>(s)) {
            scope(block->getStatements());
        } else if (auto d = dynamic_cast<const DeclVarSt *>(s)) {
            auto decl = d->getDecl();
            if (auto init = dynamic_cast<const InitializedDeclVar *>(decl)) expr(init->getInit());
            if (auto array = dynamic_cast<const InitializedDeclArrayVar *>(decl))
                for (auto value : array->getValues()) expr(value);
            _variables[decl->getId()] = decl;
        } else if (auto i = dynamic_cast<const IfSt *>(s)) {
            expr(i->getCond());
            body(i->getTrueSt());
            body(i->getFalseSt());
        } else if (auto w = dynamic_cast<const WhileSt *>(s)) {
            expr(w->getCond());
            body(w->getBody());
        } else if (auto f = dynamic_cast<const ForSt *>(s)) {
            expr(f->getInit());
            expr(f->getCond());
            expr(f->getProceed());
            body(f->getBody());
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
        for (auto param : params) _variables[param->getId()] = param;
        stmt(code);
    }

public:
    void check(const vector<Function *> &program) {
        for (auto f : program) {
            if (auto header = dynamic_cast<ImportCHeader *>(f)) _c_headers.push_back(header->getHeaderPath());
            else _functions.insert(f->getName());
        }
        // `import name;` declares a C function, so the program cannot define it too.
        std::set<string> defined;
        for (auto f : program)
            if (!f->isImport()) defined.insert(f->getName());
        for (auto f : program) {
            if (!f->isImport() || !defined.count(f->getName())) continue;
            _target = f->getName();
            error(f->location, "function.duplicate",
                  "'import " + _target + ";' declares a C function, but the program defines a function '" + _target + "'");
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
