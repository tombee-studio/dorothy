/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "./ast.hpp"
#include "./contract.hpp"
#include "./flow.hpp"
#include "./relation.hpp"
#include "./settings.hpp"
#include "./spec.hpp"
#include "./token.hpp"
#include "./z3_prover.hpp"

using std::vector;

class ParseError : public runtime_error {
  Token _token;

public:
  // The message starts with the position of the token when it is known.
  ParseError(string _Message, Token token)
      : runtime_error(token.line ? token.location() + ": " + _Message : _Message),
        _token(token) {}
};

// The source text of the tokens from `from` up to, but not including, `to`.
string tokens_text(const vector<Token> &tokens, int from, int to);

class Parser {
  int _pos;
  string _current_class;
  vector<Function *> _functions;
  map<string, StructDefInfo> _struct_defs;
  map<string, ClassDefInfo> _class_defs;
  std::string _base_dir;
  std::set<std::string> _loaded_files;
  std::set<std::string> _defined_functions;
  std::set<std::string> _defined_types;
  std::set<std::string> _spec_types; // known only from `spec class` or `spec struct` so far

  // `impl` blocks and default methods are parsed once every type is known, so
  // declarations can be written in any order. Until then their tokens are kept.
  struct PendingImpl {
    Token keyword;
    Token trait; // NONE for `impl Type`
    Token type;
    vector<vector<Token>> methods; // each starts at `func` and ends with TK_EOF
  };
  struct TraitMethod {
    MethodInfo *signature;
    vector<Token> default_body; // the whole method, or empty when required
  };
  vector<PendingImpl> _impls;
  map<string, vector<TraitMethod>> _traits;
  vector<vector<Token>> _spec_tokens; // `spec` and `stereotype` declarations
  vector<SpecDef> _specs;
  vector<FlowDef> _flows;
  vector<RelationDef> _relations;
  SpecFieldTypes _spec_fields; // only filled in when there is a flow
  vector<Diagnostic> _warnings;
  SettingsFinder _settings;

  // What the names in a clause mean.
  struct ClauseScope {
    ContractSt::Kind kind = ContractSt::REQUIRES;
    bool has_this = false, is_trait = false, has_result = false, has_old = false;
    map<string, string> names; // parameters -> variables
    string self;                 // the type of `this`, or ""
    map<string, TypeInfo> types; // of the parameters and `result`
    // Filled in while parsing.
    bool in_old = false;
    map<string, string> bound; // variables of the quantifiers around this
    vector<Statement *> olds;  // declarations that save the values of `old`
    map<string, string> shown; // see ContractSt::shown
    vector<FlowStateExp *> ambiguous; // states of several flows, in the order of the source
  };
  // Something that gets checks around it.
  struct Checked {
    string target, location;
    vector<DeclVar *> params;
    MethodInfo result; // the return type
    string self;       // the type of `this`, or ""
    string name;       // the method or function to call
  };
  ClauseScope *_clause = nullptr;
  int _old_count = 0, _quantifier_count = 0;
  bool _emit_runtime_checks = true, _require_spec = true, _strict_contracts = false, _verify = true;
  std::ostream *_code_facts = nullptr;
  string _main_file;
  map<string, std::set<string>> _units; // type or function -> the functions in it
  map<string, Proof> _proofs;
  ContractSummary _summary;
  proof::Z3Usage _z3;
  string _example; // the name of the example being parsed, or ""
  bool _in_example = false;
  int _expect_count = 0;
  vector<vector<Token>> _example_tokens;
  vector<Function *> _examples;
  map<string, std::set<string>> _invariant_fields; // type -> fields
  vector<std::function<void()>> _unweave;

public:
  vector<Function *> parse(vector<Token> &tokens, const string &base_dir = "");
  vector<Function *> parse_file(const string &filepath);
  // The program without any check, and without its specs and examples.
  const vector<Function *> &parse_syntax(const string &filepath) {
    load_file(filepath);
    resolve_impls();
    return _functions;
  }
  // The specs of a program, without checking that the program follows them.
  const vector<SpecDef> &parse_specs(const string &filepath);
  const vector<FlowDef> &getFlows() const { return _flows; }
  const vector<RelationDef> &getRelations() const { return _relations; }
  const map<string, StructDefInfo> &getStructDefs() const {
    return _struct_defs;
  }
  const map<string, ClassDefInfo> &getClassDefs() const { return _class_defs; }
  // Findings that do not stop the compilation.
  vector<string> getWarnings() const {
    vector<string> texts;
    for (auto &warning : _warnings) texts.push_back(warning.text());
    return texts;
  }
  const vector<Diagnostic> &getWarningDiagnostics() const { return _warnings; }
  // The `example` blocks. They are not part of the program.
  const vector<Function *> &getExamples() const { return _examples; }
  void setEmitRuntimeChecks(bool on) { _emit_runtime_checks = on; }
  // `--no-verify`: proves nothing, so that every clause is checked at run time.
  void setVerify(bool on) { _verify = on; }
  const ContractSummary &getContractSummary() const { return _summary; }
  proof::Z3Usage &getZ3Usage() { return _z3; }
  // `dorothy check --strict`, see StrictContracts.
  void setStrictContracts(bool on) { _strict_contracts = on; }
  // Every class, struct and function except `main` needs a spec. Only the tests
  // of the compiler turn this off, to parse short pieces of code.
  void setRequireSpec(bool on) { _require_spec = on; }
  // Writes what the code does here, for `--emit-code-facts`.
  void setCodeFactOutput(std::ostream *out) { _code_facts = out; }
  // The file that an import in a file of the folder `base_dir` means.
  static string resolve_path(const string &path, const string &base_dir);

private:
  Token consume(vector<Token> &, Token::Type);

  void parse_top_level(vector<Token> &tokens, const string &base_dir);
  void import_dorothy_file(const string &file_path, const string &base_dir,
                           Token import_tok);

  Function *parse_function(vector<Token> &);
  void declare_type(const string &name, Token::Type keyword, bool in_spec);
  // var name: type;
  Token parse_field(vector<Token> &, TypeInfo &);
  void parse_struct_def(vector<Token> &);
  [[noreturn]] void reject_method(const vector<Token> &, const string &type_name);
  void parse_class_def(vector<Token> &);
  void parse_trait_def(vector<Token> &);
  void parse_impl(vector<Token> &);
  vector<Token> take_method(vector<Token> &, bool &has_body);
  MethodInfo *parse_method(vector<Token> &, const string &type_name);
  void add_method(MethodInfo *, const Token &at);
  void resolve_impls();
  void assign_trait_slots();
  void load_file(const string &filepath);
  void resolve_specs();
  void check_program();
  void reset();
  bool at_word(const vector<Token> &, const char *word) const;
  void take_spec(vector<Token> &);
  SpecDef parse_spec(vector<Token> &);
  void parse_spec_items(vector<Token> &, SpecDef &, SpecMethod *method, const std::set<string> &allowed);
  SpecList parse_spec_list(vector<Token> &, const string &keyword);
  void require_spec_file(const Token &) const;
  // flow.cpp
  void parse_flow(const vector<Token> &);
  const FlowDef *find_flow(const string &name) const;
  Expression *parse_flow_state(const vector<Token> &);
  Expression *parse_clause_state(const vector<Token> &);
  [[noreturn]] void reject_state(const Token &state, const FlowDef &) const;
  void resolve_states(Expression *&left, Expression *&right);
  void reject_ambiguous_states() const;
  TypeInfo clause_variable_type(const string &name) const;
  void collect_spec_fields();
  vector<Diagnostic> check_flow_specs();
  vector<FlowOperation> spec_operations();
  // relation.cpp
  void parse_relation(const vector<Token> &);
  // cases.cpp
  vector<Diagnostic> check_case_specs();
  // contract.cpp
  SpecClause take_clause(vector<Token> &, const ClauseScope &);
  Expression *parse_clause(const SpecClause &, ClauseScope &);
  Expression *parse_clause_name(vector<Token> &);
  Expression *parse_quantifier(vector<Token> &);
  ClauseScope clause_scope(ContractSt::Kind, const SpecDef &, const SpecMethod &);
  void add_checks(vector<Statement *> &, const vector<SpecClause> &, ClauseScope &, const Checked &);
  Statement *checked_body(const Checked &, const vector<pair<const SpecDef *, const SpecMethod *>> &specs,
                          const vector<SpecClause> &invariants, const string &inner);
  void weave_type(const string &type, const vector<const SpecDef *> &specs);
  void weave_constructor(const string &type, const SpecDef &);
  void weave_function(const SpecDef &);
  void weave_contracts();
  void find_units();          // before weave_contracts
  void summarize_contracts(); // after verify_contracts, also when that fails
  map<string, ContractInfo> _contracts; // for the verifier
  void collect_invariant_fields(const Expression *, const string &type, const string &location);
  void parse_example(vector<Token> &);
  Statement *parse_expect(vector<Token> &);
  MethodInfo *parse_signature(vector<Token> &, const string &type_name);
  vector<DeclVar *> parse_declargs(vector<Token> &);
  DeclVar *parse_declparam(vector<Token> &);
  DeclVar *parse_declvar(vector<Token> &);
  vector<Expression *> parse_array_initializer(vector<Token> &, VarType element);
  Block *parse_block(vector<Token> &);

  Statement *parse_statement(vector<Token> &);
  Statement *parse_statement_body(vector<Token> &);
  Statement *parse_declvarst(vector<Token> &);
  Statement *parse_body(vector<Token> &);
  Statement *parse_ifst(vector<Token> &);
  Statement *parse_whilest(vector<Token> &);
  Statement *parse_forst(vector<Token> &tokens);
  Statement *parse_returnst(vector<Token> &);
  Statement *parse_callst(vector<Token> &tokens);

  Expression *parse_expression(vector<Token> &);
  Expression *parse_assign(vector<Token> &);
  Expression *parse_implies(vector<Token> &);
  Expression *parse_or(vector<Token> &);
  Expression *parse_and(vector<Token> &);
  Expression *parse_eq(vector<Token> &);
  Expression *parse_add(vector<Token> &);
  Expression *parse_mul(vector<Token> &);
  Expression *parse_unary(vector<Token> &);
  Expression *parse_array_index(vector<Token> &);
  Expression *parse_term(vector<Token> &);
  Expression *parse_integer(vector<Token> &);
  Expression *parse_call(vector<Token> &);
  TypeInfo parse_type(vector<Token> &);
  // Parses the type after ':' / '->' of a function or method. ret_name is the
  // class/struct name, or "Array<elem>" for arrays.
  TypeInfo parse_return_type(vector<Token> &, VarType &ret_type, string &ret_name,
                             bool &is_nullable);
  Expression *parse_array_literal(vector<Token> &);
  Expression *parse_struct_init(vector<Token> &);
  Expression *parse_class_init(vector<Token> &);
  vector<Expression *> parse_arg(vector<Token> &);
};
