/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include "./condition.hpp"

namespace proof {

// Proves conditions with the solver of linear.hpp.
class LinearProver : public Prover {
public:
    Verdict prove(const Condition &) const override;
};

} // namespace proof
