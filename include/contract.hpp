/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Contracts. verify.hpp proves them at compile time, and the clauses that it
// cannot decide are checked at run time: a method with a contract keeps its name, and its body
// becomes the checks around a call to `name$body`, which has the original
// code. See Parser::weave_contracts and docs/spec/spec-block.md.
#pragma once

#include <set>
#include <string>
#include <vector>

#include "./ast.hpp"

// A value shown when a clause does not hold.
struct ContractValue {
  string text;
  Expression *exp;
  VarType type; // LONG, DOUBLE or STRING
};

// Checks one clause, or an `expect`, and ends the program when it is 0.
// `location` is that of the clause.
class ContractSt : public Statement {
public:
  enum Kind { REQUIRES, ENSURES, INVARIANT, EXPECT };

private:
  Kind _kind;
  Expression *_cond;

public:
  string target;  // the type, method, function or example
  string clause;  // the source text
  string related; // the implementation
  map<string, string> shown; // names of variables made by the compiler -> source text
  bool needed = true; // false once it is proved, so that no code is made for it
  mutable vector<ContractValue> values; // filled in by the type checker

  ContractSt(Kind kind, Expression *cond) : _kind(kind), _cond(cond) {}
  Kind getKind() const { return _kind; }
  Expression *getCond() const { return _cond; }
  const char *code() const;

  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void llvm_emit(LLVMGenCtx &) override;
  void collect_strings(LLVMGenCtx &ctx) override;
};

// What a clause proves about null is only used by the clauses in the same
// block, as the code after it also has to be valid without contracts.
class ContractBlock : public Block {
public:
  bool at_end; // of a constructor, so that a `return` in the constructor goes on here
  explicit ContractBlock(vector<Statement *> checks, bool at_end = false) : Block(checks), at_end(at_end) {}
};
inline bool runs_after_return(const Statement *s) {
  auto checks = dynamic_cast<const ContractBlock *>(s);
  return checks && checks->at_end;
}

// Contracts are not checked while a contract is being evaluated.
class ContractModeSt : public Statement {
  bool _on;

public:
  explicit ContractModeSt(bool on) : _on(on) {}
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void llvm_emit(LLVMGenCtx &) override;
};

class InContractExp : public Expression {
public:
  void compile(vector<Code> &, map<string, int> &, map<string, int> &, int) override;
  void lcompile(vector<Code> &, map<string, int> &, map<string, int> &, int) override {
    throw CompileError("not assignable");
  }
  string llvm_rval(LLVMGenCtx &) override;
};

// The report of a violation, in the order it is written.
struct ContractPiece {
  enum Kind { TEXT, VALUE, CALL_SITE } kind;
  string text;
  const ContractValue *value;
};
// `record` selects the form read by `dorothy check` instead of a message.
vector<ContractPiece> contract_report(const ContractSt &, bool record);
const char kRecordMark = '\x1e', kFieldMark = '\x1f';

struct ContractState {
  bool active = false;       // the program has checks to run
  bool records = false;      // see contract_report
  std::set<string> required; // methods, functions and types with a `requires`
  // Referred to by index in bytecode.
  vector<const ContractSt *> checks;
  vector<string> call_sites{""};
};
extern ContractState g_contracts;

// The contract of a method, constructor or function, by "Type.method",
// "Type.constructor", "Trait.method" or the function name.
struct ContractInfo {
  string self; // the type of `this`, or ""
  vector<DeclVar *> params;
  vector<ContractSt *> requires_, ensures;
  vector<ContractSt *> entry, exit; // the invariants, before and after the body
  vector<Statement *> olds;         // declare the values `ensures` needs from before the call
};

// What is known about a clause at compile time. The worst one counts when several
// types or calls have to satisfy it.
enum class Proof { PROVED, OVERFLOW_, UNPROVED, VIOLATED };

struct ContractCounts {
  int proved = 0, overflow = 0, unproved = 0, violated = 0; // clauses
  int functions = 0, without = 0; // functions, methods and constructors; those with no contract
  int clauses() const { return proved + overflow + unproved + violated; }
  int percent() const { return clauses() ? (int)(100LL * proved / clauses()) : 0; } // 100 only if all are proved
  void add(const ContractCounts &);
  string text() const;
  string json() const; // the members of an object
};
// The result of the verification, for `dorothy check`.
struct ContractSummary {
  bool verified = false; // false when an earlier error ended the compilation
  ContractCounts total;
  map<string, ContractCounts> units; // types and functions
  string json() const; // one line
};

// Remember where a call is, for the report of a `requires`.
void compile_call_site(vector<Code> &, const string &callee, const string &location);
