/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "./code.hpp"
#include "./llvm_gen.hpp"
#include "./vartype.hpp"
using std::cerr;
using std::endl;
using std::exception;
using std::ifstream;
using std::map;
using std::ostream;
using std::pair;
using std::runtime_error;
using std::string;
using std::to_string;
using std::vector;

class Expression;
class Statement;
class DeclVar;
struct MethodInfo;

// ===== Struct type info =====

struct FieldInfo {
  string name;
  VarType type;
  string struct_name; // non-empty when type == STRUCT
  bool is_nullable = false;
  TypeInfo type_info;
  // `weak var`: a class field that does not keep its object alive and reads
  // null once the object has been destroyed.
  bool is_weak = false;
};

struct ConstructorInfo {
  vector<pair<string, VarType>> params;
  Statement *body;
  vector<DeclVar *> param_decls;
  bool implicit = false; // made for the checks of a type without a constructor
};

struct StructDefInfo {
  string name;
  map<string, string> traits; // see ClassDefInfo::traits
  string location;
  map<string, MethodInfo *> methods;
  vector<FieldInfo> fields;
  ConstructorInfo *constructor = nullptr;

  int fieldIndex(const string &fname) const {
    for (int i = 0; i < (int)fields.size(); i++)
      if (fields[i].name == fname)
        return i;
    return -1;
  }
};

extern map<string, StructDefInfo> g_struct_defs;
extern string g_this_struct;
extern map<string, string> g_var_struct_types;

// ===== Class type info =====

struct MethodInfo {
  string name;
  vector<DeclVar *> params;
  VarType ret_type;
  string ret_type_name; // struct or class name, or "Array<elem>"
  TypeInfo ret_type_info; // full return type (element type for arrays)
  bool is_ret_nullable = false;
  Statement *body = nullptr;
  int vtable_index = -1;
  string class_name;
  string location; // "file:line:column" of the declaration, or ""
  string trait;    // the trait whose impl it comes from, or ""
  bool has_ret_type = false; // set by Parser::parse_signature
  bool generated = false;    // made by the compiler, so not checked as user code
};

struct ClassDefInfo {
  string name;
  // A trait is stored as a class without fields: a value of type
  // `any Trait` is a class reference whose static type is the trait.
  bool is_trait = false;
  string location;
  // Traits implemented by this class, with the location of each `impl`.
  map<string, string> traits;
  // Bodies of a trait's default methods, only kept to be checked. Each type
  // that uses a default gets its own copy.
  vector<MethodInfo *> trait_defaults;
  vector<FieldInfo> fields;
  vector<MethodInfo *> vtable_methods;
  map<string, MethodInfo *> methods;
  ConstructorInfo *constructor = nullptr;

  int fieldIndex(const string &fname) const {
    for (int i = 0; i < (int)fields.size(); i++)
      if (fields[i].name == fname)
        return i;
    return -1;
  }

  int getMethodVtableIndex(const string &mname) const {
    for (int i = 0; i < (int)vtable_methods.size(); i++) {
      if (vtable_methods[i]->name == mname)
        return i;
    }
    return -1;
  }

  MethodInfo *getMethod(const string &mname) const {
    auto it = methods.find(mname);
    return (it != methods.end()) ? it->second : nullptr;
  }
};

extern map<string, ClassDefInfo> g_class_defs;

inline bool is_trait_name(const string &name) {
  auto it = g_class_defs.find(name);
  return it != g_class_defs.end() && it->second.is_trait;
}
extern string g_this_class;
extern map<string, string> g_var_class_types;

class CompileError : public std::runtime_error {
public:
  explicit CompileError(const char *_Message) : runtime_error(_Message) {}
};

class Node {
public:
  virtual void print(ostream &, int tab) = 0;
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int) = 0;
  virtual void llvm_emit(LLVMGenCtx &) {}
  virtual void collect_strings(LLVMGenCtx &) {}

  static void addTab(ostream &, int tab);
};

class DeclVar : public Node {
protected:
  string _id;
  VarType _type;
  bool _is_const;
  string _struct_name; // non-empty when _type == VarType::STRUCT or CLASS or ARRAY
  bool _is_nullable;
  TypeInfo _type_info;

public:
  DeclVar(string id, VarType type = VarType::LONG, bool is_const = false,
          string struct_name = "", bool is_nullable = false,
          TypeInfo type_info = {})
      : _id(id), _type(type), _is_const(is_const), _struct_name(struct_name),
        _is_nullable(is_nullable), _type_info(type_info) {}

  VarType getType() const { return _type; }
  const string &getId() const { return _id; }
  bool isConst() const { return _is_const; }
  bool isNullable() const { return _is_nullable; }
  const string &getStructName() const { return _struct_name; }
  const string &getClassName() const { return _struct_name; }
  const TypeInfo &getTypeInfo() const { return _type_info; }
  void setTypeInfo(const TypeInfo &ti) { _type_info = ti; }
  void resolveReferenceType(const TypeInfo &ti, const string &name) {
    _type = ti.base_type; _type_info = ti; _struct_name = name;
    _is_nullable = ti.is_nullable;
  }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  virtual void llvm_param(LLVMGenCtx &, const string &);
};

class InitializedDeclVar : public DeclVar {
  Expression *_init;
  void initialize(LLVMGenCtx &, const string &id);
  void initialize(vector<Code> &, map<string, int> &, map<string, int> &, int, const string &id);

public:
  InitializedDeclVar(string id, VarType type, bool is_const, Expression *init,
                     string struct_name = "", bool is_nullable = false,
                     TypeInfo type_info = {})
      : DeclVar(id, type, is_const, struct_name, is_nullable, type_info), _init(init) {}

  Expression *getInit() const { return _init; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class DeclArrayVar : public DeclVar {
protected:
  int _num;
  void allocate(LLVMGenCtx &);
  void clear(LLVMGenCtx &) const;

public:
  DeclArrayVar(string id, long long num, VarType type = VarType::LONG,
               bool is_const = false)
      : DeclVar(id, type, is_const), _num((int)num) {
    if (_num != num) throw CompileError(("array is too large: " + id).c_str());
  }
  int getNum() const { return _num; }

  int getLength() const { return _num; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
};

class InitializedDeclArrayVar : public DeclArrayVar {
  vector<Expression *> _values;
  void initialize(LLVMGenCtx &, const string &id);
  void initialize(vector<Code> &, map<string, int> &, map<string, int> &, int, const string &id);

public:
  const vector<Expression *> &getValues() const { return _values; }
  InitializedDeclArrayVar(string id, long long num, vector<Expression *> values,
                          VarType type = VarType::LONG, bool is_const = false)
      : DeclArrayVar(id, num, type, is_const), _values(values) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class Function : public Node {
protected:
  string _id;
  vector<DeclVar *> _args;
  Statement *_body;
  VarType _ret_type;
  string _ret_struct_name;
  bool _has_explicit_ret_type;
  bool _is_ret_nullable;
  TypeInfo _return_type_info;
  string _receiver_struct;

public:
  string location; // "file:line:column" of the name, or ""
  string label;    // what messages call it, when that is not the name
  bool generated = false; // see MethodInfo::generated

  Function(string id, vector<DeclVar *> args, Statement *body,
           VarType ret_type = VarType::LONG, string ret_struct_name = "",
           bool has_explicit_ret_type = false, bool is_ret_nullable = false)
      : _id(id), _args(args), _body(body), _ret_type(ret_type),
        _ret_struct_name(ret_struct_name),
        _has_explicit_ret_type(has_explicit_ret_type),
        _is_ret_nullable(is_ret_nullable) {}
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  // The same as llvm_pre_register, for the VM.
  void declare(map<string, int> &functions) const;
  virtual void llvm_emit(LLVMGenCtx &);
  // Makes the function known before the code of any function is generated.
  virtual void llvm_pre_register(LLVMGenCtx &);
  const string &getName() const { return _id; }
  const string &getReceiverStruct() const { return _receiver_struct; }
  void setReceiverStruct(const string &name) { _receiver_struct = name; }
  VarType getRetType() const { return _ret_type; }
  const string &getRetStructName() const { return _ret_struct_name; }
  const string &getRetClassName() const { return _ret_struct_name; }
  bool hasExplicitRetType() const { return _has_explicit_ret_type; }
  bool isRetNullable() const { return _is_ret_nullable; }
  const TypeInfo &getReturnTypeInfo() const { return _return_type_info; }
  void setReturnTypeInfo(const TypeInfo &ti) { _return_type_info = ti; }
  Statement *getBody() const { return _body; }
  void setBody(Statement *body) { _body = body; }
  const vector<DeclVar *> &getArgs() const { return _args; }
  virtual bool isImport() const { return false; }
};

// Compiles a program for the VM. `offset` instructions come before the code.
// `functions` receives the address of each function.
void compile_program(const vector<Function *> &program, vector<Code> &,
                     map<string, int> &functions, int offset);

// The constructor of a struct as a function, whose receiver is the new struct.
Function struct_constructor(const string &name);

class ImportFunction : public Function {
public:
  ImportFunction(string id, vector<DeclVar *> args)
      : Function(id, args, NULL) {}
  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void llvm_emit(LLVMGenCtx &) override;
  bool isImport() const override { return true; }
};

// Represents `import "header.h";` — imports a C header and emits correct LLVM
// declarations.
class ImportCHeader : public Function {
  string _header_path;

public:
  explicit ImportCHeader(string header_path)
      : Function("", {}, nullptr), _header_path(header_path) {}
  const string &getHeaderPath() const { return _header_path; }
  void print(ostream &, int) override {}
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override {}
  void llvm_pre_register(LLVMGenCtx &) override;
  void llvm_emit(LLVMGenCtx &) override;
  bool isImport() const override { return true; }
};

class Statement : public Node {
public:
  string location; // "file:line:column" where it starts, or ""
  virtual void print(ostream &, int tab) {}
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int) {}
};

class DeclVarSt : public Statement {
  DeclVar *_decl;

public:
  explicit DeclVarSt(DeclVar *decl) : _decl(decl) {}

  DeclVar *getDecl() const { return _decl; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class IfSt : public Statement {
  Expression *_cond;
  Statement *_truest;
  Statement *_falsest;

public:
  IfSt(Expression *cond, Statement *truest, Statement *falsest)
      : _cond(cond), _truest(truest), _falsest(falsest) {}
  Expression *getCond() const { return _cond; }
  Statement *getTrueSt() const { return _truest; }
  Statement *getFalseSt() const { return _falsest; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class WhileSt : public Statement {
  Expression *_cond;
  Statement *_body;

public:
  WhileSt(Expression *cond, Statement *body) : _cond(cond), _body(body) {}
  Expression *getCond() const { return _cond; }
  Statement *getBody() const { return _body; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ForSt : public Statement {
  Expression *_init;
  Expression *_cond;
  Expression *_proceed;
  Statement *_body;

public:
  ForSt(Expression *init, Expression *cond, Expression *proceed,
        Statement *body)
      : _init(init), _cond(cond), _proceed(proceed), _body(body) {}
  Expression *getInit() const { return _init; }
  Expression *getCond() const { return _cond; }
  Expression *getProceed() const { return _proceed; }
  Statement *getBody() const { return _body; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class CallFuncSt : public Statement {
  string _id;
  vector<Expression *> _args;

public:
  CallFuncSt(string id, vector<Expression *> args) : _id(id), _args(args) {}
  const string &getId() const { return _id; }
  const vector<Expression *> &getArgs() const { return _args; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ReturnSt : public Statement {
  Expression *_exp;

public:
  explicit ReturnSt(Expression *exp) : _exp(exp) {}
  Expression *getExpr() const { return _exp; }
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class Block : public Statement {
  vector<Statement *> _statements;
  void emit_statements(LLVMGenCtx &ctx);

public:
  explicit Block(vector<Statement *> statements) : _statements(statements) {}

  const vector<Statement *> &getStatements() const { return _statements; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class Expression : public Node {
public:
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int) = 0;
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int) = 0;
  virtual string llvm_rval(LLVMGenCtx &) = 0;
  virtual vector<Expression *> children() const { return {}; }
  virtual string llvm_lval(LLVMGenCtx &);
  // Returns the canonical computation type (LONG for ints, DOUBLE for floats)
  virtual VarType llvm_etype(LLVMGenCtx &) const { return VarType::LONG; }
  // Returns the declared type of this expression's target (for lvalues)
  virtual VarType llvm_declared_type(LLVMGenCtx &) const {
    return VarType::LONG;
  }
  // Returns the computation type for the bytecode compiler
  virtual VarType compile_type(map<string, int> &) const {
    return VarType::LONG;
  }
  // Returns the declared type of what this reads or writes, which tells its size
  virtual VarType compile_declared_type(map<string, int> &vars) const {
    return compile_type(vars);
  }
  // Returns the variable name if this is a simple variable reference, else ""
  virtual const string &getVarName() const {
    static string empty;
    return empty;
  }
  // Returns the static (compile-time) type of this expression for type
  // checking. var_types: variable name -> declared type func_ret_types:
  // function name -> declared return type
  virtual VarType
  static_type(const map<string, VarType> & /*var_types*/,
              const map<string, VarType> & /*func_ret_types*/) const {
    return VarType::LONG;
  }
};

class ExpressionSt : public Statement {
  Expression *_exp;

public:
  explicit ExpressionSt(Expression *exp) : _exp(exp) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
  Expression *getExpr() const { return _exp; }
};

class Assign : public Expression {
  Expression *_leftside;
  Expression *_expr;

public:
  Assign(Expression *leftside, Expression *expr)
      : _leftside(leftside), _expr(expr) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  VarType llvm_declared_type(LLVMGenCtx &ctx) const override {
    return _leftside->llvm_declared_type(ctx);
  }
  virtual VarType llvm_etype(LLVMGenCtx &ctx) const {
    return canonical_type(_leftside->llvm_declared_type(ctx));
  }
  virtual VarType compile_type(map<string, int> &vars) const {
    return _leftside->compile_type(vars);
  }
  VarType compile_declared_type(map<string, int> &vars) const override {
    return _leftside->compile_declared_type(vars);
  }
  void collect_strings(LLVMGenCtx &ctx) override;
  Expression *getLeftSide() const { return _leftside; }
  Expression *getExpr() const { return _expr; }
};

// How `+` or `-` uses an address. Set by check_null_safety.
struct PointerArithmetic {
  enum Kind {
    NONE,       // both operands are numbers or strings
    LEFT,       // address + number, address - number
    RIGHT,      // number + address
    DIFFERENCE, // address - address
  } kind = NONE;
  // What the address points to. A plain `pointer` does not say so, and is
  // counted in bytes, which the memory of the VM does not have.
  TypeInfo element;
  bool bytes = false;
  string position; // "file:line:column: ", or ""
};

class AddExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  PointerArithmetic pointers;
  string location, text; // see DivExp
  AddExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override {
    return promote_canonical(_left->llvm_etype(ctx), _right->llvm_etype(ctx));
  }
  VarType compile_type(map<string, int> &vars) const override {
    return promote_canonical(_left->compile_type(vars),
                             _right->compile_type(vars));
  }
  VarType static_type(const map<string, VarType> &vt,
                      const map<string, VarType> &frt) const override {
    return promote_canonical(_left->static_type(vt, frt),
                             _right->static_type(vt, frt));
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class SubExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  PointerArithmetic pointers;
  string location, text; // see DivExp
  // `-x`, where the left side is 0. For a real number this changes the sign, also that of 0.0.
  bool negates = false;
  SubExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override {
    return promote_canonical(_left->llvm_etype(ctx), _right->llvm_etype(ctx));
  }
  VarType compile_type(map<string, int> &vars) const override {
    return promote_canonical(_left->compile_type(vars),
                             _right->compile_type(vars));
  }
  VarType static_type(const map<string, VarType> &vt,
                      const map<string, VarType> &frt) const override {
    return promote_canonical(_left->static_type(vt, frt),
                             _right->static_type(vt, frt));
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class MulExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  string location, text; // see DivExp
  MulExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override {
    return promote_canonical(_left->llvm_etype(ctx), _right->llvm_etype(ctx));
  }
  VarType compile_type(map<string, int> &vars) const override {
    return promote_canonical(_left->compile_type(vars),
                             _right->compile_type(vars));
  }
  VarType static_type(const map<string, VarType> &vt,
                      const map<string, VarType> &frt) const override {
    return promote_canonical(_left->static_type(vt, frt),
                             _right->static_type(vt, frt));
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class DivExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  string location; // "file:line:column" of the operator, or ""
  string text, right_text; // the source text, for messages
  DivExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override {
    return promote_canonical(_left->llvm_etype(ctx), _right->llvm_etype(ctx));
  }
  VarType compile_type(map<string, int> &vars) const override {
    return promote_canonical(_left->compile_type(vars),
                             _right->compile_type(vars));
  }
  VarType static_type(const map<string, VarType> &vt,
                      const map<string, VarType> &frt) const override {
    return promote_canonical(_left->static_type(vt, frt),
                             _right->static_type(vt, frt));
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ModExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  string location, text, right_text; // see DivExp
  ModExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override {
    return promote_canonical(_left->llvm_etype(ctx), _right->llvm_etype(ctx));
  }
  VarType compile_type(map<string, int> &vars) const override {
    return promote_canonical(_left->compile_type(vars),
                             _right->compile_type(vars));
  }
  VarType static_type(const map<string, VarType> &vt,
                      const map<string, VarType> &frt) const override {
    return promote_canonical(_left->static_type(vt, frt),
                             _right->static_type(vt, frt));
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class EQExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  EQExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class NEExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  NEExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

// `a && b`, `a || b` and `!a`. The value is 0 or 1, and the right side is only
// evaluated when the left one does not decide the result. `a ==> b` is `!a || b`.
class LogicalExp : public Expression {
public:
  enum Op { AND, OR, NOT };

private:
  Op _op;
  Expression *_left;
  Expression *_right; // null for NOT

public:
  bool implication = false; // written as `==>`

  LogicalExp(Op op, Expression *left, Expression *right = nullptr)
      : _op(op), _left(left), _right(right) {}
  Op getOp() const { return _op; }
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override {
    return _right ? vector<Expression *>{_left, _right} : vector<Expression *>{_left};
  }

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override {
    throw CompileError("logical expression is not assignable");
  }
  string llvm_rval(LLVMGenCtx &) override;
  void collect_strings(LLVMGenCtx &ctx) override {
    for (auto child : children()) child->collect_strings(ctx);
  }
};

// `forall i in low..high : body` and `exists ...`, only in contracts. `i` is every
// number from `low` up to but not including `high`. The value is 0 or 1, and the
// loop ends at the first number that decides it.
class QuantifierExp : public Expression {
  Expression *_low, *_high, *_body;

public:
  const bool all;    // `forall`
  const string name; // of the variable, as in the source
  const string id;   // what the code calls it; no other variable has this name

  QuantifierExp(bool all, string name, string id, Expression *low, Expression *high, Expression *body)
      : _low(low), _high(high), _body(body), all(all), name(name), id(id) {}
  Expression *getLow() const { return _low; }
  Expression *getHigh() const { return _high; }
  Expression *getBody() const { return _body; }
  // Whether a variable with this name belongs to a quantifier.
  static bool binds(const string &variable) { return variable.find("$q") != string::npos; }
  vector<Expression *> children() const override { return {_low, _high, _body}; }

  void print(ostream &, int tab) override;
  // Makes the variables of all quantifiers in an expression. The VM has no place
  // for them in the middle of one.
  static void declare(Expression *, vector<Code> &, map<string, int> &, map<string, int> &, int);
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override {
    throw CompileError("a quantifier is not assignable");
  }
  string llvm_rval(LLVMGenCtx &) override;
  void collect_strings(LLVMGenCtx &ctx) override {
    for (auto child : children()) child->collect_strings(ctx);
  }
};

class LTExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  LTExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class LEExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  LEExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class GTExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  GTExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class GEExp : public Expression {
  Expression *_left;
  Expression *_right;

public:
  Expression *getLeft() const { return _left; }
  Expression *getRight() const { return _right; }
  vector<Expression *> children() const override { return {_left, _right}; }
  GEExp(Expression *left, Expression *right) : _left(left), _right(right) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class NullExp : public Expression {
  VarType _null_type;
public:
  explicit NullExp(VarType null_type = VarType::CLASS) : _null_type(null_type) {}
  VarType getNullType() const { return _null_type; }

  void print(ostream &os, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &) const override { return _null_type; }
  VarType llvm_declared_type(LLVMGenCtx &) const override { return _null_type; }
  VarType compile_type(map<string, int> &) const override { return _null_type; }
  VarType static_type(const map<string, VarType> &,
                      const map<string, VarType> &) const override {
    return _null_type;
  }
};

class IntExp : public Expression {
  long long _int_val;

public:
  explicit IntExp(long long int_val) : _int_val(int_val) {}
  long long getValue() const { return _int_val; }

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  // As in C, an integer literal is an `int` if it fits.
  VarType llvm_declared_type(LLVMGenCtx &) const override {
    return _int_val == (int)_int_val ? VarType::INT : VarType::LONG;
  }
};

class FloatExp : public Expression {
  double _float_val;

public:
  double getValue() const { return _float_val; }
  explicit FloatExp(double float_val) : _float_val(float_val) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &) const override { return VarType::DOUBLE; }
  VarType compile_type(map<string, int> &) const override {
    return VarType::DOUBLE;
  }
  VarType static_type(const map<string, VarType> &,
                      const map<string, VarType> &) const override {
    return VarType::DOUBLE;
  }
};

class StringExp : public Expression {
  string _str_val;

public:
  explicit StringExp(string str_val) : _str_val(str_val) {}
  const string &getString() const { return _str_val; }

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &) const override { return VarType::STRING; }
  VarType llvm_declared_type(LLVMGenCtx &) const override { return VarType::STRING; }
  VarType compile_type(map<string, int> &) const override { return VarType::STRING; }
  VarType static_type(const map<string, VarType> &,
                      const map<string, VarType> &) const override {
    return VarType::STRING;
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ArrayLiteralExp : public Expression {
  vector<Expression *> _elements;
  TypeInfo _element_type{VarType::INFERRED, "", false, {}, ""};

public:
  explicit ArrayLiteralExp(vector<Expression *> elements)
      : _elements(std::move(elements)) {}

  const vector<Expression *> &getElements() const { return _elements; }
  // The type of the elements. Set by check_null_safety.
  void setElementType(const TypeInfo &type) { _element_type = type; }
  const TypeInfo &getElementType() const { return _element_type; }

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &) const override { return VarType::LONG; }
  VarType llvm_declared_type(LLVMGenCtx &) const override { return VarType::ARRAY; }
  VarType compile_type(map<string, int> &) const override { return VarType::ARRAY; }
  VarType static_type(const map<string, VarType> &,
                      const map<string, VarType> &) const override {
    return VarType::ARRAY;
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ArrayIndex : public Expression {
  Expression *_pointer;
  Expression *_index;
  TypeInfo _pointee;
  bool _has_pointee = false;

public:
  string location, text, pointer_text, index_text; // for messages; see DivExp
  ArrayIndex(Expression *pointer, Expression *index)
      : _pointer(pointer), _index(index) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  string llvm_lval(LLVMGenCtx &) override;
  VarType llvm_declared_type(LLVMGenCtx &ctx) const override;
  VarType llvm_etype(LLVMGenCtx &ctx) const override;
  VarType compile_type(map<string, int> &) const override;
  VarType compile_declared_type(map<string, int> &) const override;
  void collect_strings(LLVMGenCtx &ctx) override;
  Expression *getPointer() const { return _pointer; }
  Expression *getIndex() const { return _index; }
  // For an indexed `pointer`, the type of what it points to. Set by
  // check_null_safety.
  void setPointee(const TypeInfo &type) { _pointee = type; _has_pointee = true; }
  const TypeInfo *getPointee() const { return _has_pointee ? &_pointee : nullptr; }
  const string &getVarName() const override {
    return _pointer ? _pointer->getVarName() : Expression::getVarName();
  }
};

class Address : public Expression {
  Expression *_exp;

public:
  vector<Expression *> children() const override { return {_exp}; }
  VarType llvm_declared_type(LLVMGenCtx &) const override { return VarType::POINTER; }
  VarType static_type(const map<string, VarType> &, const map<string, VarType> &) const override {
    return VarType::POINTER;
  }
  explicit Address(Expression *exp) : _exp(exp) {}

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  // Returns the raw LLVM ptr register (alloca ptr) without converting to i64.
  // Used for provenance-safe pointer passing to C functions.
  string llvm_ptr(LLVMGenCtx &ctx) { return _exp->llvm_lval(ctx); }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class RightSide : public Expression {
public:
  virtual void print(ostream &, int tab) {}
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int) {}
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
};

class Access : public Expression {
  Expression *_rightside;
  TypeInfo _pointee; // `long` unless the pointer says what it points to

public:
  vector<Expression *> children() const override { return {_rightside}; }
  explicit Access(Expression *rightside) : _rightside(rightside) {}
  // The type of the value the address points to. Set by check_null_safety.
  void setPointee(const TypeInfo &type) { _pointee = type; }
  const TypeInfo &getPointee() const { return _pointee; }
  VarType llvm_declared_type(LLVMGenCtx &) const override { return _pointee.base_type; }
  VarType llvm_etype(LLVMGenCtx &) const override { return canonical_type(_pointee.base_type); }
  VarType compile_type(map<string, int> &) const override { return canonical_type(_pointee.base_type); }
  VarType compile_declared_type(map<string, int> &) const override { return _pointee.base_type; }
  VarType static_type(const map<string, VarType> &, const map<string, VarType> &) const override {
    return _pointee.base_type;
  }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  virtual string llvm_lval(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class Variable : public Expression {
  string _id;

public:
  string location; // "file:line:column", or ""
  explicit Variable(string id) : _id(id) {}

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  string llvm_lval(LLVMGenCtx &) override;
  VarType llvm_etype(LLVMGenCtx &) const override;
  VarType llvm_declared_type(LLVMGenCtx &) const override;
  VarType compile_type(map<string, int> &) const override;
  VarType compile_declared_type(map<string, int> &) const override;
  const string &getVarName() const override { return _id; }
  VarType static_type(const map<string, VarType> &var_types,
                      const map<string, VarType> &) const override {
    auto it = var_types.find(_id);
    return (it != var_types.end()) ? it->second : VarType::LONG;
  }
};

class CallFuncExp : public Expression {
  string _id;
  vector<Expression *> _args;

public:
  string location; // "file:line:column", or ""
  CallFuncExp(string id, vector<Expression *> args) : _id(id), _args(args) {}
  const string &getId() const { return _id; }
  const vector<Expression *> &getArgs() const { return _args; }
  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &,
               int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                int) override;
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_declared_type(LLVMGenCtx &) const override;
  VarType llvm_etype(LLVMGenCtx &) const override;
  VarType compile_type(map<string, int> &) const override;
  VarType compile_declared_type(map<string, int> &) const override;
  VarType
  static_type(const map<string, VarType> &,
              const map<string, VarType> &func_ret_types) const override {
    auto it = func_ret_types.find(_id);
    return (it != func_ret_types.end()) ? it->second : VarType::LONG;
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

// ===== Struct expression nodes =====

class StructInit : public Expression {
  string _struct_name;
  // positional args matching constructor params, or `field=value` without a
  // constructor
  vector<Expression *> _args;

public:
  string location; // "file:line:column", or ""
  StructInit(string struct_name, vector<Expression *> args)
      : _struct_name(struct_name), _args(std::move(args)) {}

  const string &getStructName() const { return _struct_name; }
  const vector<Expression *> &getArgs() const { return _args; }
  // The field and the value of each argument when the struct has no
  // constructor. The name is "" for an argument without one.
  vector<pair<string, Expression *>> getFieldArgs() const;
  // The expressions that are evaluated: the arguments without field names.
  vector<Expression *> getValues() const;

  virtual void print(ostream &, int tab);
  // StructInit cannot be used as a standalone expression; only via
  // InitializedDeclVar
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int) {}
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int) {}
  virtual string llvm_rval(LLVMGenCtx &) { return "0"; }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class MemberAccess : public Expression {
  Expression *_object;
  string _member;

public:
  MemberAccess(Expression *object, string member)
      : _object(object), _member(member) {}

  Expression *getObject() const { return _object; }
  const string &getMember() const { return _member; }

  // Returns the full dotted path from the root variable, e.g. "a.x" for
  // outer.a.x
  string getFieldPath() const {
    auto ma = dynamic_cast<const MemberAccess *>(_object);
    if (ma)
      return ma->getFieldPath() + "." + _member;
    return _member;
  }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  virtual string llvm_lval(LLVMGenCtx &);
  virtual VarType llvm_etype(LLVMGenCtx &) const;
  virtual VarType llvm_declared_type(LLVMGenCtx &) const;
  virtual VarType compile_type(map<string, int> &) const;
  VarType compile_declared_type(map<string, int> &) const override;
  virtual const string &getVarName() const { return _object->getVarName(); }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ThisExpr : public Expression {
public:
  string location; // "file:line:column", or ""
  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  virtual string llvm_lval(LLVMGenCtx &);
  virtual const string &getVarName() const {
    static string this_key = "$this";
    return this_key;
  }
};

// ===== Class expression and statement nodes =====

class ClassInit : public Expression {
  string _class_name;
  vector<Expression *> _args;

public:
  string location; // "file:line:column", or ""
  ClassInit(string class_name, vector<Expression *> args)
      : _class_name(class_name), _args(std::move(args)) {}

  const string &getClassName() const { return _class_name; }
  const vector<Expression *> &getArgs() const { return _args; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  virtual VarType llvm_etype(LLVMGenCtx &) const { return VarType::LONG; }
  virtual VarType llvm_declared_type(LLVMGenCtx &) const {
    return VarType::CLASS;
  }
  virtual VarType static_type(const map<string, VarType> &,
                              const map<string, VarType> &) const {
    return VarType::CLASS;
  }
  void collect_strings(LLVMGenCtx &ctx) override;
};

class CallMethodExp : public Expression {
  Expression *_object;
  string _method_name;
  vector<Expression *> _args;

public:
  string location; // "file:line:column", or ""
  // The method to run instead of the named one, chosen at compile time.
  string target;
  const string &callee() const { return target.empty() ? _method_name : target; }

  CallMethodExp(Expression *object, string method_name,
                vector<Expression *> args)
      : _object(object), _method_name(method_name), _args(std::move(args)) {}

  Expression *getObject() const { return _object; }
  const string &getMethodName() const { return _method_name; }
  const vector<Expression *> &getArgs() const { return _args; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void lcompile(vector<Code> &, map<string, int> &, map<string, int> &,
                        int);
  virtual string llvm_rval(LLVMGenCtx &);
  virtual VarType llvm_etype(LLVMGenCtx &ctx) const;
  virtual VarType llvm_declared_type(LLVMGenCtx &ctx) const;
  VarType compile_type(map<string, int> &) const override;
  VarType compile_declared_type(map<string, int> &) const override;
  void collect_strings(LLVMGenCtx &ctx) override;
};

// `value as Type`: the class instance behind an `any Trait` value, or null
// when it is of another class.
class AsExp : public Expression {
  Expression *_value;
  string _class_name;

public:
  AsExp(Expression *value, string class_name)
      : _value(value), _class_name(std::move(class_name)) {}
  Expression *getValue() const { return _value; }
  const string &getClassName() const { return _class_name; }
  vector<Expression *> children() const override { return {_value}; }

  void print(ostream &, int tab) override;
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override {
    throw CompileError("classes are only supported in LLVM target");
  }
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override {
    throw CompileError("'as' expression is not assignable");
  }
  string llvm_rval(LLVMGenCtx &) override;
  VarType llvm_declared_type(LLVMGenCtx &) const override { return VarType::CLASS; }
  VarType static_type(const map<string, VarType> &,
                      const map<string, VarType> &) const override {
    return VarType::CLASS;
  }
  void collect_strings(LLVMGenCtx &ctx) override { _value->collect_strings(ctx); }
};

class CallMethodSt : public Statement {
  CallMethodExp *_call;

public:
  explicit CallMethodSt(CallMethodExp *call) : _call(call) {}
  CallMethodExp *getCall() const { return _call; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
  void collect_strings(LLVMGenCtx &ctx) override;
};

class ClassDef : public Node {
  ClassDefInfo _info;

public:
  explicit ClassDef(ClassDefInfo info) : _info(std::move(info)) {}
  const ClassDefInfo &getInfo() const { return _info; }

  virtual void print(ostream &, int tab);
  virtual void compile(vector<Code> &, map<string, int> &, map<string, int> &,
                       int);
  virtual void llvm_emit(LLVMGenCtx &);
};
