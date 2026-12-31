/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <string>
#include <vector>

#include "./ast.hpp"
#include "./spec.hpp"
#include "./token.hpp"

using std::vector;

class ParseError : public runtime_error {
  Token _token;

public:
  // The message starts with the position of the token when it is known.
  ParseError(string _Message, Token token)
      : runtime_error(token.line ? token.location() + ": " + _Message : _Message),
        _token(token) {}
};

class Parser {
  int _pos;
  string _current_class;
  bool _in_constructor = false;
  vector<Function *> _functions;
  map<string, StructDefInfo> _struct_defs;
  map<string, ClassDefInfo> _class_defs;
  std::string _base_dir;
  std::set<std::string> _loaded_files;
  std::set<std::string> _defined_functions;
  std::set<std::string> _defined_types;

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
  vector<string> _warnings;

public:
  vector<Function *> parse(vector<Token> &tokens, const string &base_dir = "");
  vector<Function *> parse_file(const string &filepath);
  const map<string, StructDefInfo> &getStructDefs() const {
    return _struct_defs;
  }
  const map<string, ClassDefInfo> &getClassDefs() const { return _class_defs; }
  // Findings that do not stop the compilation.
  const vector<string> &getWarnings() const { return _warnings; }

private:
  Token consume(vector<Token> &, Token::Type);

  void parse_top_level(vector<Token> &tokens, const string &base_dir);
  void import_dorothy_file(const string &file_path, const string &base_dir,
                           Token import_tok);
  string resolve_path(const string &path, const string &base_dir);

  Function *parse_function(vector<Token> &);
  void parse_struct_def(vector<Token> &);
  void parse_class_def(vector<Token> &);
  void parse_trait_def(vector<Token> &);
  void parse_impl(vector<Token> &);
  vector<Token> take_method(vector<Token> &, bool &has_body);
  MethodInfo *parse_method(vector<Token> &, const string &type_name);
  void add_method(MethodInfo *, const Token &at);
  void resolve_impls();
  void assign_trait_slots();
  void check_program();
  void reset();
  bool at_word(const vector<Token> &, const char *word) const;
  void take_spec(vector<Token> &);
  SpecDef parse_spec(vector<Token> &);
  void parse_spec_items(vector<Token> &, SpecDef &, SpecMethod *method, const std::set<string> &allowed);
  SpecList parse_spec_list(vector<Token> &, const string &keyword);
  MethodInfo *parse_signature(vector<Token> &, const string &type_name);
  vector<DeclVar *> parse_declargs(vector<Token> &);
  DeclVar *parse_declparam(vector<Token> &);
  DeclVar *parse_declvar(vector<Token> &);
  vector<Expression *> parse_array_initializer(vector<Token> &);
  Block *parse_block(vector<Token> &);

  Statement *parse_statement(vector<Token> &);
  Statement *parse_statement_body(vector<Token> &);
  Statement *parse_declvarst(vector<Token> &);
  Statement *parse_ifst(vector<Token> &);
  Statement *parse_whilest(vector<Token> &);
  Statement *parse_forst(vector<Token> &tokens);
  Statement *parse_returnst(vector<Token> &);
  Statement *parse_callst(vector<Token> &tokens);

  Expression *parse_expression(vector<Token> &);
  Expression *parse_assign(vector<Token> &);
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
