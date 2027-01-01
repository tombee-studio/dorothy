/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// `spec relation`: how many objects of one type belong to an object of another,
// and which properties are unique. The relations are checked by themselves, and
// then against the properties and contracts in the specs of the types. See
// docs/spec/spec-relation.md.
#pragma once

#include <iostream>
#include <string>
#include <vector>

#include "./diagnostic.hpp"
#include "./flow.hpp"
#include "./spec.hpp"

// Type.property
struct PropertyRef {
  string type, name;
  string location;

  string text() const { return type + "." + name; }
  bool operator==(const PropertyRef &o) const { return type == o.type && name == o.name; }
};

// `1`, `0..1` or `1..*`.
struct Multiplicity {
  long low = 0, high = 0;
  bool unbounded = false; // `*`; `high` is not used

  bool allows(long n) const { return n >= low && (unbounded || n <= high); }
  string text() const;
  bool operator==(const Multiplicity &o) const {
    return low == o.low && unbounded == o.unbounded && (unbounded || high == o.high);
  }
};

// One end: every object at the other end has `count` objects of `type`.
struct RelationEnd {
  string type;
  Multiplicity count;
  string location;
};

struct Relation {
  RelationEnd left, right;
  vector<PropertyRef> by; // the properties that hold the references, when they are written
  string location;

  string text() const;
};

// `invariant unique Type.property [in Type.array];`
struct UniqueDef {
  PropertyRef key;
  PropertyRef set; // empty when it is not written
  string location;
};

struct RelationDef {
  string name;
  string location;
  vector<Relation> relations;
  vector<UniqueDef> uniques;
};

// Returns the errors. What cannot be decided becomes a warning.
vector<Diagnostic> check_relations(const vector<RelationDef> &, const vector<SpecDef> &, const vector<FlowOperation> &,
                                   vector<Diagnostic> &warnings);

// A Mermaid entity relationship diagram.
void print_relation(const RelationDef &, const vector<SpecDef> &, std::ostream &);
