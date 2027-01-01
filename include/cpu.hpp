/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#ifndef CPU_HPP_
#define CPU_HPP_

#include <cstdint>
#include <iostream>
#include <unordered_set>
#include <vector>

#include "./code.hpp"
using std::vector;
using std::unordered_set;
using std::ostream;
using std::endl;

#define REG_SIZE 4
#ifndef STACK_SIZE
#define STACK_SIZE 262144
#endif
#define BP_INDEX 0
#define SP_INDEX 1

// A register or a memory cell holds a number of any type: an integer, or the bits
// of a double.
typedef int64_t Cell;

class CPU {
    bool _exit;
    int pc;
    Cell reg[REG_SIZE];
    vector<Cell> _memory;
    vector<int (*)(int, Cell *)> funcs;

    vector<Code> _codes;
    unordered_set<int> _allocated;
    bool _in_contract = false;
    int _call_site = 0;

 public:
    CPU() : pc(0), _exit(false), _memory(STACK_SIZE, 0) {
        reg[0] = STACK_SIZE - 1;
        reg[1] = STACK_SIZE - 1;
        reg[2] = 0;
        reg[3] = 0;
    }

    void set(vector<Code> &);
    void run();
    int exe();
    void print(ostream &);
    void add(int (*func)(int, Cell *));

 private:
    void run(Code);
    void contract(Code);
    void stop(const std::string &message);
    int allocate(int size);
};

class CantAccessToBadFieldException : public std::runtime_error {
    CPU _cpu;

 public:
    CantAccessToBadFieldException(const char *_Message, CPU cpu)
        : runtime_error(_Message), _cpu(cpu) {}
};

#endif  // CPU_HPP_
