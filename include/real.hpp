/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Floating-point numbers in verification conditions. See chapter 2.7 of
// docs/spec/verification-conditions.md.
//
// Both backends calculate with `double`, and round to `float` only what is stored
// in, passed as or returned as one. So every number here is a `double`, maybe
// NaN or infinite, and nothing is ever treated as a number without rounding.
#pragma once

#include <tuple>
#include <vector>

#include "./linear.hpp"

namespace proof {

// How a floating-point number is made. The operands are atoms that were there before.
struct Real {
    enum Kind {
        NONE,     // the atom is an integer
        ANY,      // not known: any number, NaN or an infinity
        CONSTANT, // `value`
        INTEGER,  // the integer `integer`, rounded
        ROUNDED,  // `a`, rounded to `float`
        ADD, SUB, MUL, DIV // `a` and `b`, calculated and rounded as `double`
    } kind = NONE;
    bool single = false; // ANY: a `float` can hold it. INTEGER: rounded to `float`
    double value = 0;
    int a = -1, b = -1;
    linear::Lin integer = {};
    int size = 0; // the number of calculations in it
};

// A comparison, or the opposite of one. With NaN, `!(a < b)` is not `b <= a`.
struct RealFact {
    enum Op { EQ, LT, LE } op;
    int a, b; // atoms
    bool holds;
    bool operator==(const RealFact &o) const { return std::tie(op, a, b, holds) == std::tie(o.op, o.a, o.b, o.holds); }
};

} // namespace proof
