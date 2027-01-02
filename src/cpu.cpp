/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <algorithm>
#include <cmath>
#include <cstring>
#include "../include/contract.hpp"
#include "../include/cpu.hpp"
#include "../include/vartype.hpp"

void CPU::set(vector<Code>& codes) { _codes = codes; }

void CPU::run() {
    if (pc < _codes.size()) {
        run(_codes[pc]);
    } else {
        throw CantAccessToBadFieldException(
            "プログラムカウンタがプログラム領域を逸脱しています", *this);
    }
}

void CPU::add(int (*func)(int, Cell*)) { funcs.push_back(func); }

// The value of a cell that holds a real number.
static double real(Cell bits) {
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static Cell cell(double value) {
    Cell bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// Integers wrap around when they overflow, like those of the LLVM backend.
static uint64_t wrap(Cell value) { return (uint64_t)value; }

// Ends the program like the checks of the LLVM backend do.
void CPU::stop(const std::string& message) {
    std::cout << message << std::endl;
    reg[2] = 1;
    _exit = true;
}

void CPU::contract(Code code) {
    Cell *sp = &reg[SP_INDEX];
    switch (code.op1) {
        case Code::LEAVE:
        case Code::ENTER:
            _in_contract = code.op1 == Code::ENTER;
            break;
        case Code::ENTERED:
            _memory[--*sp] = _in_contract;
            break;
        case Code::CALL_SITE:
            if (!_in_contract) _call_site = code.op2;
            break;
        case Code::FAIL: {
            const ContractSt &check = *g_contracts.checks.at(code.op2);
            int value = *sp + (int)check.values.size();  // pushed in order
            for (auto &piece : contract_report(check, false)) {
                if (piece.kind == ContractPiece::TEXT) {
                    std::cerr << piece.text;
                } else if (piece.kind == ContractPiece::CALL_SITE) {
                    std::cerr << g_contracts.call_sites.at(_call_site);
                } else if (piece.value->type == VarType::DOUBLE) {
                    std::cerr << real(_memory[--value]);
                } else {
                    std::cerr << _memory[--value];
                }
            }
            reg[2] = 1;
            _exit = true;
            break;
        }
    }
}

void CPU::run(Code code) {
    switch (code.mnemonic) {
        case Code::PUSHI:
            reg[SP_INDEX]--;
            _memory[reg[SP_INDEX]] = code.op1;
            break;
        case Code::PUSHR:
            if (code.op1 < REG_SIZE) {
                Cell value = reg[code.op1];
                reg[SP_INDEX]--;
                _memory[reg[SP_INDEX]] = value;
            } else {
                throw CantAccessToBadFieldException(
                    "POP命令で指定されたレジスタの値が不正です", *this);
            }
            break;
        case Code::POP:
            if (code.op1 < REG_SIZE) {
                reg[code.op1] = _memory[reg[SP_INDEX]];
                reg[SP_INDEX]++;
            } else {
                throw CantAccessToBadFieldException(
                    "POP命令で指定されたレジスタの値が不正です", *this);
            }
            break;
        case Code::ADD:
            reg[2] = wrap(reg[2]) + wrap(reg[3]);
            break;
        case Code::SUB:
            reg[2] = wrap(reg[2]) - wrap(reg[3]);
            break;
        case Code::MUL:
            reg[2] = wrap(reg[2]) * wrap(reg[3]);
            break;
        case Code::DIV:
            // The smallest integer divided by -1 is not an integer; it wraps around.
            if (reg[3] == 0) stop("ArithmeticException: division by zero");
            else reg[2] = reg[3] == -1 ? (Cell)(0 - wrap(reg[2])) : reg[2] / reg[3];
            break;
        case Code::MOD:
            if (reg[3] == 0) stop("ArithmeticException: division by zero");
            else reg[2] = reg[3] == -1 ? 0 : reg[2] % reg[3];
            break;
        case Code::JE:
            if (reg[2]) pc = code.op1;
            break;
        case Code::JNE:
            if (!reg[2]) pc = code.op1;
            break;
        case Code::JMP:
            pc = code.op1;
            break;
        case Code::LE:
            reg[2] = reg[2] <= reg[3];
            break;
        case Code::LT:
            reg[2] = reg[2] < reg[3];
            break;
        case Code::GE:
            reg[2] = reg[2] >= reg[3];
            break;
        case Code::GT:
            reg[2] = reg[2] > reg[3];
            break;
        case Code::EQ:
            reg[2] = reg[2] == reg[3];
            break;
        case Code::NE:
            reg[2] = reg[2] != reg[3];
            break;
        case Code::AND:
            reg[2] = reg[2] && reg[3];
            break;
        case Code::OR:
            reg[2] = reg[2] || reg[3];
            break;
        case Code::STORE:
            _memory[reg[code.op1]] = reg[code.op2];
            break;
        case Code::LOAD:
            reg[code.op1] = _memory[reg[code.op2]];
            break;
        case Code::CALL:
            reg[SP_INDEX]--;
            _memory[reg[SP_INDEX]] = pc;
            pc = code.op1;
            break;
        case Code::RET:
            pc = _memory[reg[SP_INDEX]];
            reg[SP_INDEX]++;
            break;
        case Code::MOVE:
            reg[code.op1] = reg[code.op2];
            break;
        case Code::MOVEI:
            reg[code.op1] = code.op2;
            break;
        case Code::INT:
            _memory[reg[2]] = funcs[code.op1](reg[SP_INDEX], _memory.data());
            break;
        case Code::CONTRACT:
            contract(code);
            break;
        case Code::EXIT:
            _exit = true;
            break;
        case Code::FADD:
            reg[2] = cell(real(reg[2]) + real(reg[3]));
            break;
        case Code::FSUB:
            reg[2] = cell(real(reg[2]) - real(reg[3]));
            break;
        case Code::FMUL:
            reg[2] = cell(real(reg[2]) * real(reg[3]));
            break;
        case Code::FDIV:
            reg[2] = cell(real(reg[2]) / real(reg[3]));
            break;
        case Code::FMOD:
            reg[2] = cell(std::fmod(real(reg[2]), real(reg[3])));
            break;
        case Code::FNEG:
            reg[2] = cell(-real(reg[2]));
            break;
        case Code::FEQ:
            reg[2] = real(reg[2]) == real(reg[3]);
            break;
        case Code::FNE:
            reg[2] = real(reg[2]) != real(reg[3]);
            break;
        case Code::FLT:
            reg[2] = real(reg[2]) < real(reg[3]);
            break;
        case Code::FLE:
            reg[2] = real(reg[2]) <= real(reg[3]);
            break;
        case Code::FGT:
            reg[2] = real(reg[2]) > real(reg[3]);
            break;
        case Code::FGE:
            reg[2] = real(reg[2]) >= real(reg[3]);
            break;
        case Code::ITOF:
            reg[code.op1] = cell((VarType)code.op2 == VarType::FLOAT ? (float)reg[code.op1] : (double)reg[code.op1]);
            break;
        case Code::FTOI:
            reg[code.op1] = (Cell)real(reg[code.op1]);
            break;
        case Code::NARROW: {
            Cell &value = reg[code.op1];
            switch ((VarType)code.op2) {
                case VarType::CHAR:  value = (int8_t)value; break;
                case VarType::INT:   value = (int32_t)value; break;
                case VarType::FLOAT: value = cell((float)real(value)); break;
                default: break;
            }
            break;
        }
        case Code::CHECK:
            if (reg[3] < 0 || reg[3] >= code.op1)
                stop("IndexOutOfBoundsException: index " + std::to_string(reg[3]));
            break;
        case Code::CLEAR:
            // A fixed-size array can be larger than what is left of the stack.
            if (reg[code.op1] < 0)
                throw CantAccessToBadFieldException("スタック領域が不足しています", *this);
            std::fill_n(_memory.begin() + reg[code.op1], code.op2, 0);
            break;
    }
    pc++;
}

int CPU::exe() {
    while (!_exit) {
        run();
    }
    return reg[2];
}

void CPU::print(ostream& os) {
    os << "===============" << endl;
    for (int i = (pc > 5 ? pc - 5 : 0);
         i < (pc > _codes.size() - 5 ? _codes.size() - 1 : pc + 5); i++) {
        _codes[i].print(os);
        if (i == pc) {
            os << " < pc";
        }
        os << endl;
    }
    os << "---------------" << endl;
    for (int i = 0; i < REG_SIZE; i++) {
        os << i << ": " << reg[i] << " ";
    }
    os << endl;
    os << "---------------" << endl;
    for (int i = STACK_SIZE - 1; i >= reg[SP_INDEX]; i--) {
        os << _memory[i];
        if (i == reg[SP_INDEX]) {
            os << " < sp";
        }
        if (i == reg[BP_INDEX]) {
            os << " < bp";
        }
        os << endl;
    }
    os << endl << "===============";
    os << endl;
}
