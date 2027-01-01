/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#ifndef CODE_HPP_
#define CODE_HPP_

#include <cstdint>
#include <iostream>
#include <string>

struct Code {
    int index;
    enum Mnemonic {
        PUSHI = 0,
        PUSHR,
        POP,
        ADD,
        SUB,
        MUL,
        DIV,
        MOD,
        EQ,
        NE,
        LT,
        LE,
        GT,
        GE,
        AND,
        OR,
        JMP,
        JE,
        JNE,
        MOVE,
        MOVEI,
        STORE,
        LOAD,
        CALL,
        INT,
        RET,
        EXIT,
        FADD,
        FSUB,
        FMUL,
        FDIV,
        FMOD,
        FNEG,
        FEQ,
        FNE,
        FLT,
        FLE,
        FGT,
        FGE,
        ITOF, // convert the integer in register op1 to a real number of VarType op2
        FTOI, // and back, without the fraction
        NARROW, // reduce the number in register op1 to the size of VarType op2
        CONTRACT, // see Code::Contract
        CHECK, // stop unless register 3 is an index of an array of op1 elements
        CLEAR, // set op2 words to 0, from the address in register op1
    } mnemonic;
    // The operations of CONTRACT, in op1. The index is in op2.
    enum Contract {
        LEAVE = 0,  // contracts are checked again
        ENTER,      // a contract is being evaluated
        ENTERED,    // push whether one is being evaluated
        CALL_SITE,  // remember where the next call is
        FAIL,       // report a violation and exit; pops the values to show
    };
    int64_t op1; // as wide as a register, for the value of PUSHI
    int op2;
    void print(std::ostream&);
    static Mnemonic getCodeFromName(std::string);
    static Code makeCode(std::string);
    static Code makeCode(Code::Mnemonic, int64_t, int);
};

#endif  // CODE_HPP_
