/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// `spec flow`: the states of a business process and the transitions between
// them. The flow is checked by itself, and then against the contracts of every
// operation that changes a state. See docs/spec/spec-flow.md.
#pragma once

#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "./ast.hpp"
#include "./spec.hpp"

struct FlowState {
  string name;
  string location;
};

struct FlowTransition {
  string from, to;
  string location;
};

struct FlowDef {
  string name;
  string location;
  // The value of a state is its index. The initial state comes first, and the
  // rest follow in the order they are first written.
  vector<FlowState> states;
  vector<FlowState> initials, terminals; // one initial state, unless there is an error
  vector<FlowTransition> transitions;

  int index_of(const string &state) const; // -1 when there is no such state
};

// A state in an expression: `Flow.State`, or only `State` in a contract.
class FlowStateExp : public IntExp {
public:
  string flow; // empty while several flows have a state with this name
  string name;
  bool qualified;
  Token at;
  FlowStateExp(const FlowDef *flow, const Token &at, bool qualified)
      : IntExp(flow ? flow->index_of(at.id) : -1), flow(flow ? flow->name : ""), name(at.id),
        qualified(qualified), at(at) {}
};

// The properties in the specs of types, by type and name.
typedef map<string, map<string, TypeInfo>> SpecFieldTypes;

// The type of `this`, a variable, or a property of one; otherwise empty.
TypeInfo clause_type_of(const Expression *, const string &self, const SpecFieldTypes &,
                        const std::function<TypeInfo(const string &)> &variable);

// The contract of a method, constructor or function, as written in its spec.
struct FlowOperation {
  const SpecDef *spec;     // the type, impl or function
  const SpecDef *type;     // the spec of the type of `this`, or null
  const SpecMethod *method; // null for a constructor that is not specified
  bool is_constructor = false;
  vector<Expression *> requires_, ensures, invariants;
  map<string, Expression *> olds; // variables that stand for `old(...)`

  string target() const;
  string location() const;
  TypeInfo type_of(const string &parameter) const;
  // Visits an expression of the contract and everything in it. The second
  // argument tells whether it has the value from before the call.
  void walk(const Expression *, bool old, const std::function<void(const Expression *, bool)> &visit) const;
};

// this.a.b or parameter.a.b, or "" for anything else.
string path_of(const Expression *);

// Returns the errors. What cannot be decided becomes a warning.
vector<Diagnostic> check_flows(const vector<FlowDef> &, const vector<SpecDef> &, const vector<FlowOperation> &,
                               const SpecFieldTypes &, vector<Diagnostic> &warnings);

// A Mermaid state diagram.
void print_flow(const FlowDef &, std::ostream &);
