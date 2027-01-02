/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// `spec` and `stereotype` declarations and their static checks. See
// docs/spec/spec-block.md.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "./ast.hpp"
#include "./diagnostic.hpp"
#include "./settings.hpp"
#include "./token.hpp"

// A name in `uses only`, `writes` or `exposes only`.
struct SpecName {
  string owner;         // writes: the type or "this"
  string name;          // the type, function, field, method or trait
  bool is_impl = false; // exposes: `impl Trait`
  string location;
};

// The names after `uses only`, `writes` or `exposes only`.
struct SpecList {
  bool present = false; // false: not restricted
  vector<SpecName> names;
};

// One `requires`, `ensures` or `invariant`. It is parsed for each method it
// applies to, so the tokens are kept.
struct SpecClause {
  vector<Token> tokens; // the expression, ending with TK_EOF
  string text;
  string location;
};

struct SpecMethod {
  MethodInfo *signature = nullptr; // no body
  SpecList writes;
  vector<SpecClause> requires_, ensures;
};

// A property that the class or struct must have.
struct SpecField {
  string name;
  TypeInfo type;
  bool is_weak = false;
  string location;
};

struct SpecDef {
  enum Kind { TYPE, TRAIT, IMPL, FUNCTION, STEREOTYPE } kind = TYPE;
  bool is_struct = false; // TYPE: `spec struct`, not `spec class`
  string name;  // the type (TYPE, IMPL), trait, function or stereotype
  string trait; // IMPL only
  string location;
  SpecName stereotype; // after `as`, or an empty name
  SpecList uses, writes, exposes;
  SpecMethod constructor; // the signature is null when it is not specified
  vector<SpecField> fields; // TYPE, and STEREOTYPE for every type that has it
  vector<SpecClause> invariants;
  vector<SpecMethod> methods; // FUNCTION has exactly one
  // STEREOTYPE only
  string only_kind;       // after `for`: "class", "struct" or "" for both
  bool no_fields = false; // `var none;`
  SpecList used_by;       // `used only by`
};

// Something the code of a type or function does, found while type checking.
struct CodeFact {
  enum Kind {
    USE_TYPE, USE_FUNCTION, CALL_METHOD, WRITE_FIELD,
    IMPURE,      // `name` describes something that a contract must not do
    FIELD_CALL,  // a method was called on a struct value inside a field
    ACCESS_FIELD, // a field was read or written
  } kind;
  // Where: a method or constructor of a class or struct, or a function.
  string unit_type; // empty for a function
  string unit;
  string type; // the type used, called or written to
  string name; // the function, method or field
  bool on_this = false;
  // The field belongs to a struct value inside another field, so the write is
  // also recorded for that field.
  bool nested = false;
  string location;
  string callee; // FIELD_CALL: "Struct.method"

  bool operator<(const CodeFact &o) const {
    return std::tie(kind, unit_type, unit, type, name, on_this, nested, location, callee) <
           std::tie(o.kind, o.unit_type, o.unit, o.type, o.name, o.on_this, o.nested, o.location, o.callee);
  }
};

// What check_null_safety finds out for the checks of the specs.
struct CodeRecord {
  std::set<CodeFact> code;      // what the program does
  std::set<CodeFact> contracts; // what the clauses do
  vector<pair<string, CallMethodExp *>> self_calls; // calls on `this`, with its type
};

// One line for each fact outside of an `example`, sorted, to compare this compiler with the one written
// in Dorothy. The form is described in docs/spec/selfhost-compare.md.
void write_code_facts(const std::set<CodeFact> &facts, std::ostream &out);

// The kinds of types that need a stereotype, from
// `architecture.requireStereotype`: the location of the setting, or "".
struct StereotypeRule {
  string for_class, for_struct;
};
StereotypeRule stereotype_rule(const Settings &); // throws SpecError

// Checks the program in g_class_defs, g_struct_defs and `program`. Both
// functions report everything they find in one CompileError.
class SpecChecker {
  const vector<SpecDef> &_specs;
  map<string, const Function *> _functions;
  bool _has_c_header = false;
  vector<Diagnostic> &_warnings;
  SettingsFinder &_settings;
  vector<Diagnostic> _errors;
  string _target; // what is being checked, for the diagnostics
  map<string, const SpecDef *> _types, _traits, _function_specs, _stereotypes;
  map<string, const SpecDef *> _impls; // "Trait for Type"

  void error(const string &location, const string &code, const string &message);
  void warning(const string &location, const string &code, const string &message);
  void unimplemented(const string &location, const string &message);
  void finish();

  void check_type(const SpecDef &);
  void check_role(const SpecDef &);
  void check_fields(const SpecDef &constraint, const string &type);
  void check_stereotype_methods(const SpecDef &stereotype, const string &type);
  void check_trait_methods(const SpecDef &);
  void check_function(const SpecDef &);
  void check_exposed(const SpecDef &constraint, const string &type);
  void check_names(const SpecDef &, const std::set<CodeFact> &);
  void check_written_fields(const SpecDef &, const SpecList &);
  void check_uses(const CodeFact &);
  void check_used(const CodeFact &);
  void check_write(const CodeFact &);
  void check_method_writes(const SpecDef &, const SpecMethod &, const std::set<CodeFact> &);
  void check_call(const CodeFact &);
  void check_access(const CodeFact &);
  void check_invariant_write(const CodeFact &, const map<string, std::set<string>> &invariants);
  // Why calling it is not allowed in a contract, or "".
  string impurity(const string &type, const string &name, std::set<string> &visited) const;
  string impurity(const CodeFact &call, std::set<string> &visited) const;
  map<string, vector<const CodeFact *>> _units; // by "Type.method" or function

  // The spec and stereotype that restrict the code of a type or function.
  vector<const SpecDef *> constraints(const string &type, const string &function) const;
  const SpecDef *stereotype_of(const string &type) const;
  bool has_spec(const string &name) const;

public:
  SpecChecker(const vector<SpecDef> &specs, const vector<Function *> &program,
              vector<Diagnostic> &warnings, SettingsFinder &settings);
  // Why a method, or function for an empty type, has effects, or "". Valid after check_code.
  string effects_of(const string &type, const string &name) const {
    std::set<string> visited;
    return impurity(type, name, visited);
  }
  // The declarations match the program and nothing is missing from it. With
  // `require_spec`, every class, struct and function except `main` has a spec.
  void check_declarations(bool require_spec);
  // The code follows `uses only`, `writes` and `exposes only`, only refers to
  // the properties in the spec of another type, contracts have no effects, and
  // the fields of invariants are not written from outside.
  void check_code(const CodeRecord &, const map<string, std::set<string>> &invariants);
};

// ===== Shared with the parser =====

const map<string, MethodInfo *> *methods_of(const string &type);
const map<string, string> *traits_of(const string &type);
string type_text(const TypeInfo &);
string signature_text(const MethodInfo *);
bool same_signature(const MethodInfo *, const MethodInfo *);
