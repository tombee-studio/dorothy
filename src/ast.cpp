/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <cstring>
#include "../include/ast.hpp"
#include "../include/contract.hpp"
#include "../include/typechecker.hpp"
#include "../include/utils.hpp"

// ===== Global struct & class registry =====
map<string, StructDefInfo> g_struct_defs;
string g_this_struct;
map<string, string> g_var_struct_types;

map<string, ClassDefInfo> g_class_defs;
string g_this_class;
map<string, string> g_var_class_types;

void Node::addTab(ostream& os, int tab) {
    for (int i = 0; i < tab; i++) {
        os << "  ";
    }
}

void Expression::print(ostream& os, int tab) { os << "<EXP>"; }

static const char* vartype_name(VarType t) {
    switch (t) {
        case VarType::CHAR:     return "char";
        case VarType::INT:      return "int";
        case VarType::LONG:     return "long";
        case VarType::POINTER:  return "pointer";
        case VarType::FLOAT:    return "float";
        case VarType::DOUBLE:   return "double";
        case VarType::STRING:   return "string";
        case VarType::STRUCT:   return "struct";
        case VarType::CLASS:    return "class";
        case VarType::ARRAY:    return "array";
        case VarType::INFERRED: return "auto";
    }
    return "int";
}

void DeclVar::print(ostream& os, int tab) { os << vartype_name(_type) << " " << _id; }

// Count total leaf (primitive) fields for bytecode slot allocation.
static int count_leaves(const string& struct_name) {
    int n = 0;
    for (auto& f : g_struct_defs[struct_name].fields)
        n += (f.type == VarType::STRUCT) ? count_leaves(f.struct_name) : 1;
    return n;
}

// Return flat index of a dotted-path field within a struct.
static int get_flat_index(const string& struct_name, const string& path) {
    size_t dot = path.find('.');
    const auto& sdef = g_struct_defs[struct_name];
    string head = (dot == string::npos) ? path : path.substr(0, dot);
    string tail = (dot == string::npos) ? "" : path.substr(dot + 1);
    int cumulative = 0;
    for (auto& f : sdef.fields) {
        int leaf_count = (f.type == VarType::STRUCT) ? count_leaves(f.struct_name) : 1;
        if (f.name == head) {
            if (tail.empty()) {
                if (f.type == VarType::STRUCT)
                    throw CompileError(("field '" + head + "' is a struct type").c_str());
                return cumulative;
            }
            if (f.type != VarType::STRUCT)
                throw CompileError(("field '" + head + "' is not a struct").c_str());
            int sub = get_flat_index(f.struct_name, tail);
            return cumulative + sub;
        }
        cumulative += leaf_count;
    }
    throw CompileError(("no field '" + head + "' in struct " + struct_name).c_str());
}

struct VMStructReceiver {
    string root;
    string type;
    int offset;
};

static VMStructReceiver vm_struct_receiver(Expression *expression) {
    if (dynamic_cast<Variable *>(expression) || dynamic_cast<ThisExpr *>(expression)) {
        string root = expression->getVarName();
        auto type = g_var_struct_types.find(root);
        if (type == g_var_struct_types.end()) throw CompileError("VM method receiver is not a struct value");
        return {root, type->second, 0};
    }
    if (auto member = dynamic_cast<MemberAccess *>(expression)) {
        auto parent = vm_struct_receiver(member->getObject());
        int offset = parent.offset;
        for (const auto &field : g_struct_defs.at(parent.type).fields) {
            if (field.name == member->getMember()) {
                if (field.type != VarType::STRUCT)
                    throw CompileError(("field '" + field.name + "' is not a struct method receiver").c_str());
                return {parent.root, field.struct_name, offset};
            }
            offset += field.type == VarType::STRUCT ? count_leaves(field.struct_name) : 1;
        }
        throw CompileError(("unknown struct receiver field: " + member->getMember()).c_str());
    }
    throw CompileError("VM method receiver must be a struct variable, this, or a struct field");
}

// Convert the number in a register to another type, with the size of that type.
static void convert(vector<Code>& ofs, int reg, VarType from, VarType to) {
    if (from == to) return;
    if (is_float_type(to) && !is_float_type(from)) {
        ofs.push_back(Code::makeCode(Code::ITOF, reg, (int)to));
        return;
    }
    if (is_float_type(from) && !is_float_type(to)) ofs.push_back(Code::makeCode(Code::FTOI, reg, 0));
    if (to == VarType::CHAR || to == VarType::INT || to == VarType::FLOAT)
        ofs.push_back(Code::makeCode(Code::NARROW, reg, (int)to));
}

// Evaluate a condition and leave in register 2 whether it is not zero. Unlike its
// bits, the real number -0.0 is zero.
static void compile_truth(vector<Code>& ofs, map<string, int>& vars, map<string, int>& functions,
                   int offset, Expression* condition) {
    bool real = is_float_type(condition->compile_type(vars));
    condition->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    if (!real) return;
    ofs.push_back(Code::makeCode(Code::MOVEI, 3, 0)); // the bits of 0.0
    ofs.push_back(Code::makeCode(Code::FNE, 0, 0));
}

// The types of the functions compiled so far are kept in `functions`, and copied
// to the variables of each function, where compile_type finds the results.
static void reset_vars(map<string, int>& vars, const map<string, int>& functions, int slots) {
    vars.clear();
    vars["."] = slots;
    for (auto it = functions.lower_bound("$ret:"); it != functions.end() && it->first.compare(0, 5, "$ret:") == 0; ++it)
        vars.insert(*it);
}

// Whether a variable, or a field of a struct variable or `this`, holds a struct.
static bool vm_is_struct(Expression *expression, const map<string, int> &vars) {
    if (auto variable = dynamic_cast<Variable *>(expression)) {
        auto type = vars.find("$t:" + variable->getVarName());
        return type != vars.end() && type->second == (int)VarType::STRUCT;
    }
    auto member = dynamic_cast<MemberAccess *>(expression);
    if (!member || !(dynamic_cast<ThisExpr *>(member->getObject()) || vm_is_struct(member->getObject(), vars))) return false;
    const auto &definition = g_struct_defs.at(vm_struct_receiver(member->getObject()).type);
    int field = definition.fieldIndex(member->getMember());
    return field >= 0 && definition.fields[field].type == VarType::STRUCT;
}

// Push the address of one leaf of a struct value.
static void vm_push_leaf(const VMStructReceiver &value, int leaf, vector<Code> &ofs, map<string, int> &vars) {
    bool hidden = value.root == "$this" && vars.count("$thisptr");
    if (hidden) {
        map<string, int> unused;
        Variable("$thisptr").compile(ofs, vars, unused, 0);
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    } else {
        ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
    }
    ofs.push_back(Code::makeCode(Code::PUSHI, (hidden ? 0 : vars.at(value.root)) + value.offset + leaf, 0));
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
    ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

// Move what the tables know about the variable `from` to the name `to`.
static void rename_variable(map<string, int> &vars, const string &from, const string &to) {
    for (auto kind : {"", "$t:", "$const:", "$n:", "$e:"}) {
        vars.erase(kind + to);
        auto it = vars.find(kind + from);
        if (it == vars.end()) continue;
        vars[kind + to] = it->second;
        vars.erase(it);
    }
    g_var_struct_types.erase(to);
    auto type = g_var_struct_types.find(from);
    if (type == g_var_struct_types.end()) return;
    g_var_struct_types[to] = type->second;
    g_var_struct_types.erase(type);
}

// Give a declared variable its initial value. In `let x = x;`, the value still uses the
// variable that the new one hides, so `initialize` gets another name for the new one.
// Block::compile keeps the hidden one as `$outer:x`.
template <typename Initialize>
static void with_outer_variable(map<string, int> &vars, const string &id, Initialize initialize) {
    const string outer = "$outer:" + id, added = "$new:" + id;
    rename_variable(vars, id, added);
    rename_variable(vars, outer, id);
    initialize(added);
    rename_variable(vars, added, id);
}

// Copy the struct value of an expression into existing storage.
static void vm_store_struct(const VMStructReceiver &target, Expression *value, vector<Code> &ofs,
                            map<string, int> &vars, map<string, int> &functions, int offset) {
    VMStructReceiver source;
    if (dynamic_cast<StructInit *>(value)) {
        string id = "$value." + to_string(++vars["$values"]);
        InitializedDeclVar(id, VarType::STRUCT, false, value, target.type).compile(ofs, vars, functions, offset);
        source = {id, target.type, 0};
    } else {
        source = vm_struct_receiver(value);
    }
    if (source.type != target.type)
        throw CompileError(("cannot copy struct '" + source.type +
                            "' into variable of type '" + target.type + "'").c_str());
    int leaves = count_leaves(target.type);
    for (int leaf = 0; leaf < leaves; ++leaf) {
        vm_push_leaf(target, leaf, ofs, vars);
        vm_push_leaf(source, leaf, ofs, vars);
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::LOAD, 2, 2));
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
    }
}

void DeclVar::compile(vector<Code>& ofs, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    if (!vars[_id]) {
        if (_type == VarType::STRUCT) {
            // Allocate slots for all leaf fields (recursive)
            if (!g_struct_defs.count(_struct_name))
                throw CompileError(("undefined struct type: " + _struct_name).c_str());
            int n = count_leaves(_struct_name);
            int base = vars["."] + 1;
            vars["."] += n;
            vars[_id] = base;
            vars["$t:" + _id] = (int)VarType::STRUCT;
            if (_is_const) vars["$const:" + _id] = 1;
            g_var_struct_types[_id] = _struct_name;
            // Reserve all leaves before using the expression stack to initialize them.
            ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
            ofs.push_back(Code::makeCode(Code::PUSHI, vars["."], 0));
            ofs.push_back(Code::makeCode(Code::POP, 3, 0));
            ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
            ofs.push_back(Code::makeCode(Code::MOVE, 1, 2));
            for (int i = 0; i < n; i++) {
                int slot = base + i;
                ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
                ofs.push_back(Code::makeCode(Code::PUSHI, slot, 0));
                ofs.push_back(Code::makeCode(Code::POP, 3, 0));
                ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
                ofs.push_back(Code::makeCode(Code::MOVEI, 3, 0));
                ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
            }
            return;
        }
        vars["."]++;
        vars[_id] = vars["."];
        vars["$t:" + _id] = (int)_type;
        if (_is_const) vars["$const:" + _id] = 1;
        ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
        ofs.push_back(Code::makeCode(Code::PUSHI, vars[_id], 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
        ofs.push_back(Code::makeCode(Code::MOVE, 1, 2));
        // Zero-initialize the slot (r2 = address of variable)
        ofs.push_back(Code::makeCode(Code::MOVEI, 3, 0));
        ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
        return;
    }
    throw CompileError((string("redeclared variable: ") + _id).c_str());
}

void InitializedDeclVar::print(ostream& os, int tab) {
    os << (_is_const ? "let" : "var") << " " << _id << ": "
       << vartype_name(_type) << " = ";
    _init->print(os, tab);
}

static int call_address(map<string, int>& functions, const string& name);
static void compile_argument(vector<Code>& ofs, map<string, int>& vars, map<string, int>& functions,
                             int offset, Expression* argument, VarType type);

void InitializedDeclVar::compile(vector<Code>& ofs, map<string, int>& vars,
                                 map<string, int>& functions, int offset) {
    DeclVar::compile(ofs, vars, functions, offset);  // allocate slots + zero-init
    with_outer_variable(vars, _id, [&](const string& added) { initialize(ofs, vars, functions, offset, added); });
}

// Give the variable, which the tables know as `id`, its initial value.
void InitializedDeclVar::initialize(vector<Code>& ofs, map<string, int>& vars, map<string, int>& functions,
                                    int offset, const string& id) {
    if (_type == VarType::STRUCT) {
        // Copy the selected value's leaves, including a nested hidden receiver.
        if (!dynamic_cast<StructInit *>(_init)) {
            vm_store_struct({id, _struct_name, 0}, _init, ofs, vars, functions, offset);
            return;
        }

        auto si = dynamic_cast<StructInit*>(_init);
        if (!si)
            throw CompileError("struct variable must be initialized with struct literal or another struct variable");
        const auto& sdef = g_struct_defs[_struct_name];

        for (auto &field : si->getFieldArgs()) {
            // Another name for the variable, which may be constant.
            string alias = "$init:" + id;
            vars[alias] = vars.at(id);
            g_var_struct_types[alias] = _struct_name;
            Variable self(alias);
            MemberAccess target(&self, field.first);
            int index = sdef.fieldIndex(field.first);
            if (index < 0) throw CompileError(("no field '" + field.first + "' in struct " + _struct_name).c_str());
            if (sdef.fields[index].type == VarType::STRUCT) {
                vm_store_struct(vm_struct_receiver(&target), field.second, ofs, vars, functions, offset);
                continue;
            }
            Assign(&target, field.second).compile(ofs, vars, functions, offset);
            ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        }
        if (!sdef.constructor) return;
        Variable(id).lcompile(ofs, vars, functions, offset);
        for (size_t i = 0; i < si->getArgs().size(); ++i)
            compile_argument(ofs, vars, functions, offset, si->getArgs()[i], sdef.constructor->params.at(i).second);
        compile_call_site(ofs, _struct_name, si->location);
        ofs.push_back(Code::makeCode(Code::CALL, call_address(functions, _struct_name + ".constructor"), 0));
        for (size_t i = 0; i < si->getArgs().size() + 1; ++i) ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        return;
    }

    VarType init_type = _init->compile_declared_type(vars), type = _type;
    if (type == VarType::INFERRED) {
        type = canonical_type(init_type);
        if (is_float_type(type)) vars["$t:" + id] = (int)type;
    }

    // Primitive: push address, compile init, store
    ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
    ofs.push_back(Code::makeCode(Code::PUSHI, vars[id], 0));
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
    ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    _init->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    convert(ofs, 3, init_type, type);
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
}

// The variable of a fixed array holds the address of the first element.
static void set_array_type(map<string, int>& vars, const string& id, VarType element, int length) {
    vars["$n:" + id] = length;
    vars["$t:" + id] = (int)VarType::POINTER;
    vars["$e:" + id] = (int)element;
}

void DeclArrayVar::print(ostream& os, int tab) {
    DeclVar::print(os, tab);
    os << "[" << _num << "]";
}

void DeclArrayVar::compile(vector<Code>& ofs, map<string, int>& vars,
                           map<string, int>& functions, int offset) {
    if (!vars[_id]) {
        DeclVar::compile(ofs, vars, functions, offset);
        set_array_type(vars, _id, _type, _num);
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        ofs.push_back(Code::makeCode(Code::PUSHI, _num, 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
        ofs.push_back(Code::makeCode(Code::MOVE, 1, 3));
        ofs.push_back(Code::makeCode(Code::CLEAR, 3, _num));
        vars["."] += _num;
        return;
    }
    throw CompileError((string("redeclared variable: ") + _id).c_str());
}

void InitializedDeclArrayVar::print(ostream& os, int tab) {
    DeclVar::print(os, tab);
    os << "[" << _num << "]={";
    for (auto it = _values.begin(); it != _values.end(); ++it) {
        (*it)->print(os, tab);
        if (it + 1 != _values.end()) {
            os << ',';
        }
    }
    os << "}";
}

void InitializedDeclArrayVar::compile(vector<Code>& ofs, map<string, int>& vars,
                                      map<string, int>& functions, int offset) {
    DeclArrayVar::compile(ofs, vars, functions, offset); // elements without a value are 0
    with_outer_variable(vars, _id, [&](const string& added) { initialize(ofs, vars, functions, offset, added); });
}

void InitializedDeclArrayVar::initialize(vector<Code>& ofs, map<string, int>& vars, map<string, int>& functions,
                                         int offset, const string& id) {
    for (int i = 0; i < _values.size(); i++) {
        ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
        ofs.push_back(Code::makeCode(Code::PUSHI, vars[id], 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
        ofs.push_back(Code::makeCode(Code::LOAD, 2, 2));
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        ofs.push_back(Code::makeCode(Code::PUSHI, i, 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::ADD, 0, 0));
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        _values[i]->compile(ofs, vars, functions, offset);
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        convert(ofs, 3, _values[i]->compile_declared_type(vars), _type);
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
    }
}

void DeclVarSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    _decl->print(os, tab);
    os << ";" << endl;
}

void DeclVarSt::compile(vector<Code>& ofs, map<string, int>& vars,
                        map<string, int>& functions, int offset) {
    _decl->compile(ofs, vars, functions, offset);
}

void IfSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "if(";
    _cond->print(os, tab);
    os << ") ";
    _truest->print(os, tab);
    if (_falsest) {
        Node::addTab(os, tab);
        os << "else ";
        _falsest->print(os, tab);
    }
    os << endl;
}

void IfSt::compile(vector<Code>& ofs, map<string, int>& vars,
                   map<string, int>& functions, int offset) {
    int jumpToElse;
    int jumpFromTrue;
    compile_truth(ofs, vars, functions, offset, _cond);
    ofs.push_back(Code::makeCode(Code::JNE, 0, 0));
    jumpToElse = ofs.size() - 1;
    _truest->compile(ofs, vars, functions, offset);
    ofs[jumpToElse].op1 = ofs.size() + offset - 1;
    if (_falsest) {
        ofs[jumpToElse].op1 = ofs.size() + offset;
        ofs.push_back(Code::makeCode(Code::JMP, 0, 0));
        jumpFromTrue = ofs.size() - 1;
        _falsest->compile(ofs, vars, functions, offset);
        ofs[jumpFromTrue].op1 = ofs.size() - 1 + offset;
    }
}

void WhileSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "while(";
    _cond->print(os, tab);
    os << ") ";
    _body->print(os, tab);
    os << endl;
}

void WhileSt::compile(vector<Code>& ofs, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    int jumpToBottom = 0;
    int top = ofs.size() - 1 + offset;
    compile_truth(ofs, vars, functions, offset, _cond);
    ofs.push_back(Code::makeCode(Code::JNE, 0, 0));
    jumpToBottom = ofs.size() - 1;
    _body->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::JMP, top, 0));
    ofs[jumpToBottom].op1 = ofs.size() - 1 + offset;
}

void ForSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "for(";
    _init->print(os, tab);
    os << ";";
    _cond->print(os, tab);
    os << ";";
    _proceed->print(os, tab);
    os << ") ";
    _body->print(os, tab);
    os << endl;
}

void ForSt::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    int jumpToBottom = 0;
    _init->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    int top = ofs.size() + offset - 1;
    compile_truth(ofs, vars, functions, offset, _cond);
    ofs.push_back(Code::makeCode(Code::JNE, 0, 0));
    jumpToBottom = ofs.size() - 1;
    _body->compile(ofs, vars, functions, offset);
    _proceed->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::JMP, top, 0));
    ofs[jumpToBottom].op1 = ofs.size() - 1 + offset;
}

void Block::print(ostream& os, int tab) {
    os << "{" << endl;
    for (Statement* statement : _statements) {
        statement->print(os, tab + 1);
    }
    Node::addTab(os, tab);
    os << "}" << endl;
}

// In the body of a constructor with checks after it, the jumps of each `return` to them.
static bool g_has_checks_after = false;
static vector<size_t> g_returns;

void Block::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    // A variable of the block can hide one outside, which can be used again after the block.
    const auto outer = vars;
    const auto outer_types = g_var_struct_types;
    for (size_t i = 0; i < _statements.size(); ++i) {
        auto statement = _statements[i];
        auto st = dynamic_cast<DeclVarSt *>(statement);
        const bool is_body = i + 1 < _statements.size() && runs_after_return(_statements[i + 1]);
        const string id = st ? st->getDecl()->getId() : "";
        const auto hidden = outer.find(id);
        if (hidden != outer.end() && vars[id] == hidden->second)
            rename_variable(vars, id, "$outer:" + id);
        if (is_body) g_has_checks_after = true;
        statement->compile(ofs, vars, functions, offset);
        if (!is_body) continue;
        for (auto jump : g_returns) ofs[jump].op1 = ofs.size() - 1 + offset;
        g_has_checks_after = false;
        g_returns.clear();
    }
    const int slots = vars["."];
    vars = outer;
    vars["."] = slots;
    g_var_struct_types = outer_types;
}

void CallFuncSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << _id << "(";
    if (_args.size() > 0) {
        _args[0]->print(os, tab);
        for (int i = 1; i < _args.size(); i++) {
            os << ", ";
            _args[i]->print(os, tab);
        }
    }
    os << ")"
       << ";" << endl;
}

void CallFuncSt::compile(vector<Code>& ofs, map<string, int>& vars,
                         map<string, int>& functions, int offset) {
    if (_args.size() > 0) {
        for (auto arg : _args) {
            arg->compile(ofs, vars, functions, offset);
        }
    }
    if (functions[_id]) {
        ofs.push_back(Code::makeCode(Code::CALL, functions[_id], 0));
        if (_args.size() > 0) {
            for (auto arg : _args) {
                ofs.push_back(Code::makeCode(Code::POP, 3, 0));
            }
        }
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    } else {
        throw CompileError(
            format("undefined function: %s", _id.c_str()).c_str());
    }
}

void Function::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "func " << _id << "(";
    if (_args.size() > 0) {
        _args[0]->print(os, tab);
        for (int i = 1; i < _args.size(); i++) {
            os << ", ";
            _args[i]->print(os, tab);
        }
    }
    os << ")";
    _body->print(os, tab);
}

void Function::declare(map<string, int>& functions) const {
    functions["$declared:" + _id] = 1;
    functions["$ret:" + _id] = (int)_ret_type;
    for (size_t i = 0; i < _args.size(); i++)
        functions["$param:" + _id + ":" + to_string(i)] = (int)_args[i]->getType();
}

Function struct_constructor(const string& name) {
    const auto& constructor = *g_struct_defs.at(name).constructor;
    Function function(name + ".constructor", constructor.param_decls, constructor.body);
    function.setReceiverStruct(name);
    return function;
}

void compile_program(const vector<Function*>& program, vector<Code>& codes, map<string, int>& functions, int offset) {
    vector<Function> constructors;
    for (auto& entry : g_struct_defs)
        if (entry.second.constructor) constructors.push_back(struct_constructor(entry.first));
    for (auto function : program) function->declare(functions);
    for (auto& constructor : constructors) constructor.declare(functions);
    map<string, int> vars;
    for (auto function : program) function->compile(codes, vars, functions, offset);
    // The VM does not have what some constructors use, so only those that are called have code.
    for (bool found = true; found;) {
        found = false;
        for (auto& constructor : constructors) {
            if (!functions.count("$pending:" + constructor.getName())) continue;
            constructor.compile(codes, vars, functions, offset);
            found = true;
        }
    }
}

// The address to call before the function has one; resolve_calls fills it in.
// Unresolved calls carry a negative relocation ID owned by this compilation's
// function table, so independent or failed compilations cannot share fixups.
static int pending_call(map<string, int>& functions, const string& name) {
    string key = "$pending:" + name;
    if (!functions.count(key)) functions[key] = --functions["$next-method-relocation"];
    return functions.at(key);
}

// The address of a function, which may be compiled later, or 0 when nothing declares it.
static int call_address(map<string, int>& functions, const string& name) {
    auto known = functions.find(name);
    if (known != functions.end() && known->second) return known->second;
    return functions.count("$declared:" + name) ? pending_call(functions, name) : 0;
}

// The function now has an address: complete the calls that came before it.
static void resolve_calls(vector<Code>& ofs, map<string, int>& functions, const string& name) {
    auto pending = functions.find("$pending:" + name);
    if (pending == functions.end()) return;
    for (auto &code : ofs)
        if (code.mnemonic == Code::CALL && code.op1 == pending->second)
            code.op1 = functions[name];
    functions.erase(pending);
}

void Function::compile(vector<Code>& ofs, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    vector<DeclVar *> args = _args;
    DeclVar receiver("$thisptr");
    if (!_receiver_struct.empty()) args.insert(args.begin(), &receiver);
    declare(functions);
    reset_vars(vars, functions, 0);
    g_var_struct_types.clear();
    g_this_struct.clear();
    g_has_checks_after = false;
    g_returns.clear();
    functions[_id] = ofs.size() - 1 + offset;
    resolve_calls(ofs, functions, _id);
    ofs.push_back(Code::makeCode(Code::PUSHR, 0, 0));
    ofs.push_back(Code::makeCode(Code::MOVE, 0, 1));
    if (args.size() > 0) {
        for (auto arg : args) {
            arg->compile(ofs, vars, functions, offset);
        }
        for (int i = 0; i < args.size(); i++) {
            ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
            ofs.push_back(Code::makeCode(Code::MOVEI, 3, i + 2));
            ofs.push_back(Code::makeCode(Code::ADD, 0, 0));
            ofs.push_back(Code::makeCode(Code::LOAD, 2, 2));
            ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
            ofs.push_back(Code::makeCode(Code::MOVE, 2, 0));
            ofs.push_back(Code::makeCode(Code::MOVEI, 3, args.size() - i));
            ofs.push_back(Code::makeCode(Code::SUB, 0, 0));
            ofs.push_back(Code::makeCode(Code::POP, 3, 0));
            ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
        }
    }
    if (!_receiver_struct.empty()) {
        g_this_struct = _receiver_struct;
        g_var_struct_types["$this"] = _receiver_struct;
    }
    // The result of `main` is the exit code, whatever its type is.
    vars["$return-type"] = (int)(_id == "main" ? VarType::INT : _ret_type);
    _body->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::PUSHI, 0, 0));
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    ofs.push_back(Code::makeCode(Code::MOVE, 1, 0));
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::MOVE, 0, 3));
    ofs.push_back(Code::makeCode(Code::RET, 0, 0));
}

void ImportFunction::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "import " << _id << endl;
}

void ImportFunction::compile(vector<Code>& ofs, map<string, int>& vars,
                             map<string, int>& functions, int offset) {
    ifstream ifs(_id + ".bin");
    int of = offset + ofs.size();
    char str[256];
    if (ifs.fail()) {
        throw CompileError(
            format("can't find 'bin' file: %s", _id.c_str()).c_str());
    }
    functions[_id] = ofs.size() - 1 + offset;
    while (ifs.getline(str, 256 - 1)) {
        char s[128];
        int op1;
        int op2;
        sscanf(str, "%s %d %d", s, &op1, &op2);
        Code code;
        code.mnemonic = Code::getCodeFromName(s);
        code.op1 = op1;
        code.op2 = op2;
        if (code.mnemonic == Code::JMP || code.mnemonic == Code::JNE ||
            code.mnemonic == Code::CALL || code.mnemonic == Code::JE) {
            code.op1 += of;
        }
        ofs.push_back(code);
    }
    ifs.close();
    resolve_calls(ofs, functions, _id);
}

void ReturnSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "return ";
    _exp->print(os, tab);
    os << ";" << endl;
}

void ReturnSt::compile(vector<Code>& ofs, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    _exp->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    auto return_type = vars.find("$return-type");
    if (g_has_checks_after) {
        g_returns.push_back(ofs.size());
        ofs.push_back(Code::makeCode(Code::JMP, 0, 0));
        return;
    }
    if (return_type != vars.end()) convert(ofs, 2, _exp->compile_declared_type(vars), (VarType)return_type->second);
    ofs.push_back(Code::makeCode(Code::MOVE, 1, 0));
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::MOVE, 0, 3));
    ofs.push_back(Code::makeCode(Code::RET, 0, 0));
}

void ExpressionSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    _exp->print(os, tab);
    os << ";" << endl;
}

void ExpressionSt::compile(vector<Code>& ofs, map<string, int>& vars,
                           map<string, int>& functions, int offset) {
    _exp->compile(ofs, vars, functions, offset);
    // Every expression leaves one value; a statement does not use it.
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
}

void Assign::print(ostream& os, int tab) {
    _leftside->print(os, tab);
    os << "=";
    _expr->print(os, tab);
}

void Assign::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    const string& varname = _leftside->getVarName();
    if (!varname.empty() && vars.count("$const:" + varname))
        throw CompileError(("cannot assign to constant: " + varname).c_str());
    if (vm_is_struct(_leftside, vars)) {
        vm_store_struct(vm_struct_receiver(_leftside), _expr, ofs, vars, functions, offset);
        ofs.push_back(Code::makeCode(Code::PUSHI, 0, 0)); // dropped by the statement
        return;
    }
    _leftside->lcompile(ofs, vars, functions, offset);
    _expr->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    convert(ofs, 3, _expr->compile_declared_type(vars), _leftside->compile_declared_type(vars));
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
    ofs.push_back(Code::makeCode(Code::PUSHR, 3, 0));
}

void Assign::lcompile(vector<Code>&, map<string, int>&, map<string, int>&,
                      int) {
    print(cerr, 0);
    throw CompileError("can't compile as left side");
}

// Push the result of `op`, or of `real_op` when one of the operands is real.
static void compile_binary(vector<Code>& ofs, map<string, int>& vars,
                           map<string, int>& functions, int offset,
                           Expression* left, Expression* right,
                           Code::Mnemonic op, Code::Mnemonic real_op) {
    VarType left_type = left->compile_type(vars), right_type = right->compile_type(vars);
    bool real = promote_canonical(left_type, right_type) == VarType::DOUBLE;
    left->compile(ofs, vars, functions, offset);
    right->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    if (real) {
        convert(ofs, 2, left_type, VarType::DOUBLE);
        convert(ofs, 3, right_type, VarType::DOUBLE);
    }
    ofs.push_back(Code::makeCode(real ? real_op : op, 0, 0));
    ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

static void check_vm_address(const PointerArithmetic& pointers) {
    if (pointers.kind != PointerArithmetic::NONE && pointers.bytes)
        throw CompileError((pointers.position + "arithmetic on a plain 'pointer' counts bytes, which the memory of the VM "
                            "does not have; use 'pointer<T>' to count elements").c_str());
}

void AddExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "+";
    _right->print(os, tab);
}

void AddExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    check_vm_address(pointers);
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::ADD, Code::FADD);
}

void AddExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("ADD 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void SubExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "-";
    _right->print(os, tab);
}

void SubExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    check_vm_address(pointers);
    const VarType type = _right->compile_type(vars);
    if (negates && promote_canonical(VarType::LONG, type) == VarType::DOUBLE) {
        _right->compile(ofs, vars, functions, offset);
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        convert(ofs, 2, type, VarType::DOUBLE);
        ofs.push_back(Code::makeCode(Code::FNEG, 0, 0));
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        return;
    }
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::SUB, Code::FSUB);
}

void SubExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("SUB 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void MulExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "*";
    _right->print(os, tab);
}

void MulExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::MUL, Code::FMUL);
}

void MulExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("MUL 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void DivExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "/";
    _right->print(os, tab);
}

void DivExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::DIV, Code::FDIV);
}

void DivExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("DIV 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void ModExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "%";
    _right->print(os, tab);
}

void ModExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::MOD, Code::FMOD);
}

void ModExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("MOD 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void EQExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "==";
    _right->print(os, tab);
}

void EQExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::EQ, Code::FEQ);
}

void EQExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("EQ 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void NEExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "!=";
    _right->print(os, tab);
}

void NEExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::NE, Code::FNE);
}

void NEExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("NE 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void LogicalExp::print(ostream& os, int tab) {
    if (_op == NOT) {
        os << "!(";
        _left->print(os, tab);
        os << ")";
        return;
    }
    os << "(";
    _left->print(os, tab);
    os << (_op == AND ? " && " : " || ");
    _right->print(os, tab);
    os << ")";
}

void LogicalExp::compile(vector<Code>& ofs, map<string, int>& vars,
                         map<string, int>& functions, int offset) {
    // Leave out the code after the returned jump when the operand is 0.
    auto jump_if_zero = [&](Expression *operand) {
        compile_truth(ofs, vars, functions, offset, operand);
        ofs.push_back(Code::makeCode(Code::JNE, 0, 0));
        return ofs.size() - 1;
    };
    auto push = [&](int value) {
        ofs.push_back(Code::makeCode(Code::PUSHI, value, 0));
    };
    auto jump = [&]() {
        ofs.push_back(Code::makeCode(Code::JMP, 0, 0));
        return ofs.size() - 1;
    };
    auto land = [&](size_t from) { ofs[from].op1 = ofs.size() - 1 + offset; };

    size_t left_zero = jump_if_zero(_left);
    if (_op == AND) {
        size_t right_zero = jump_if_zero(_right);
        push(1);
        size_t end = jump();
        land(left_zero);
        land(right_zero);
        push(0);
        land(end);
        return;
    }
    push(_op == OR);
    size_t end = jump();
    land(left_zero);
    if (_op == NOT) {
        push(1);
    } else {
        size_t right_zero = jump_if_zero(_right);
        push(1);
        size_t right_end = jump();
        land(right_zero);
        push(0);
        land(right_end);
    }
    land(end);
}

void QuantifierExp::print(ostream& os, int tab) {
    os << "(" << (all ? "forall " : "exists ") << name << " in ";
    _low->print(os, tab);
    os << "..";
    _high->print(os, tab);
    os << " : ";
    _body->print(os, tab);
    os << ")";
}

void QuantifierExp::declare(Expression* exp, vector<Code>& ofs, map<string, int>& vars,
                            map<string, int>& functions, int offset) {
    if (!exp) return;
    if (auto quantifier = dynamic_cast<QuantifierExp*>(exp))
        for (string id : {quantifier->id, quantifier->id + "$end"})
            if (!vars.count(id)) DeclVar(id).compile(ofs, vars, functions, offset);
    for (auto part : parts_of(exp)) declare(part, ofs, vars, functions, offset);
}

void QuantifierExp::compile(vector<Code>& ofs, map<string, int>& vars,
                            map<string, int>& functions, int offset) {
    Variable variable(id), end(id + "$end");
    auto store = [&](Variable& target) { // what is on top of the stack
        target.lcompile(ofs, vars, functions, offset);
        ofs.push_back(Code::makeCode(Code::POP, 2, 0));
        ofs.push_back(Code::makeCode(Code::POP, 3, 0));
        ofs.push_back(Code::makeCode(Code::STORE, 2, 3));
    };
    auto jump = [&](Code::Mnemonic op) {
        ofs.push_back(Code::makeCode(op, 0, 0));
        return ofs.size() - 1;
    };
    auto land = [&](size_t from) { ofs[from].op1 = ofs.size() - 1 + offset; };

    _low->compile(ofs, vars, functions, offset);
    _high->compile(ofs, vars, functions, offset);
    store(end);
    store(variable);
    const int top = ofs.size() - 1 + offset;
    LTExp(&variable, &end).compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    size_t finished = jump(Code::JNE);
    compile_truth(ofs, vars, functions, offset, _body);
    size_t decided = jump(all ? Code::JNE : Code::JE);
    IntExp one(1);
    AddExp(&variable, &one).compile(ofs, vars, functions, offset);
    store(variable);
    ofs.push_back(Code::makeCode(Code::JMP, top, 0));
    land(finished);
    ofs.push_back(Code::makeCode(Code::PUSHI, all, 0));
    size_t done = jump(Code::JMP);
    land(decided);
    ofs.push_back(Code::makeCode(Code::PUSHI, !all, 0));
    land(done);
}

void LTExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "<";
    _right->print(os, tab);
}

void LTExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::LT, Code::FLT);
}

void LTExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("LT 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void LEExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << "<=";
    _right->print(os, tab);
}

void LEExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::LE, Code::FLE);
}

void LEExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("ADD 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void GTExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << ">";
    _right->print(os, tab);
}

void GTExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::GT, Code::FGT);
}

void GTExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("GT 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void GEExp::print(ostream& os, int tab) {
    _left->print(os, tab);
    os << ">=";
    _right->print(os, tab);
}

void GEExp::compile(vector<Code>& ofs, map<string, int>& vars,
                    map<string, int>& functions, int offset) {
    compile_binary(ofs, vars, functions, offset, _left, _right, Code::GE, Code::FGE);
}

void GEExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _left->lcompile(codes, vars, functions, offset);
    _right->lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode("POP 3 0"));
    codes.push_back(Code::makeCode("POP 2 0"));
    codes.push_back(Code::makeCode("GE 0 0"));
    codes.push_back(Code::makeCode("PUSHR 2 0"));
}

void NullExp::print(ostream& os, int tab) { os << "null"; }

void NullExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    ofs.push_back(Code::makeCode("PUSHI 0 0"));
}

void NullExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    codes.push_back(Code::makeCode(Code::PUSHI, 0, 0));
}

void IntExp::print(ostream& os, int tab) { os << _int_val; }

void IntExp::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    ofs.push_back(Code::makeCode(Code::PUSHI, _int_val, 0));
}

void IntExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    codes.push_back(Code::makeCode(Code::PUSHI, _int_val, 0));
}

void FloatExp::print(ostream& os, int tab) { os << _float_val; }

void FloatExp::compile(vector<Code>& ofs, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    int64_t bits;
    memcpy(&bits, &_float_val, sizeof(bits));
    ofs.push_back(Code::makeCode(Code::PUSHI, bits, 0));
}

void FloatExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                        map<string, int>& functions, int offset) {
    compile(codes, vars, functions, offset);
}

void StringExp::print(ostream& os, int tab) { os << "\"" << _str_val << "\""; }

void StringExp::compile(vector<Code>& ofs, map<string, int>& vars,
                        map<string, int>& functions, int offset) {
    ofs.push_back(Code::makeCode("PUSHI 0 0"));
}

void StringExp::lcompile(vector<Code>& codes, map<string, int>& vars,
                         map<string, int>& functions, int offset) {
    codes.push_back(Code::makeCode(Code::PUSHI, 0, 0));
}

void ArrayIndex::print(ostream& os, int tab) {
    _pointer->print(os, tab);
    os << "[";
    _index->print(os, tab);
    os << "]";
}

VarType ArrayIndex::compile_type(map<string, int>& vars) const {
    return canonical_type(compile_declared_type(vars));
}

VarType ArrayIndex::compile_declared_type(map<string, int>& vars) const {
    if (_has_pointee) return _pointee.base_type;
    auto array = dynamic_cast<const Variable *>(_pointer);
    auto element = array ? vars.find("$e:" + array->getVarName()) : vars.end();
    return element != vars.end() ? (VarType)element->second : VarType::LONG;
}

void ArrayIndex::compile(vector<Code>& codes, map<string, int>& vars,
                         map<string, int>& functions, int offset) {
    lcompile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode(Code::POP, 2, 0));
    codes.push_back(Code::makeCode(Code::LOAD, 2, 2));
    codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void ArrayIndex::lcompile(vector<Code>& ofs, map<string, int>& vars,
                          map<string, int>& functions, int offset) {
    _pointer->compile(ofs, vars, functions, offset);
    _index->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    // The length of a fixed array is known; that of the memory at a pointer is not.
    auto array = _has_pointee ? nullptr : dynamic_cast<const Variable *>(_pointer);
    auto length = array ? vars.find("$n:" + array->getVarName()) : vars.end();
    if (length != vars.end()) ofs.push_back(Code::makeCode(Code::CHECK, length->second, 0));
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    ofs.push_back(Code::makeCode(Code::ADD, 0, 0));
    ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void Address::print(ostream& os, int tab) {
    os << "&";
    _exp->print(os, tab);
}

void Address::compile(vector<Code>& ofs, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _exp->lcompile(ofs, vars, functions, offset);
}

void Address::lcompile(vector<Code>& ofs, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    print(cerr, 0);
    throw CompileError("can't use as left side");
}

void Access::print(ostream& os, int tab) {
    os << "*";
    _rightside->print(os, tab);
}

void Access::compile(vector<Code>& ofs, map<string, int>& vars,
                     map<string, int>& functions, int offset) {
    _rightside->compile(ofs, vars, functions, offset);
    ofs.push_back(Code::makeCode(Code::POP, 2, 0));
    ofs.push_back(Code::makeCode(Code::LOAD, 2, 2));
    ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void Access::lcompile(vector<Code>& ofs, map<string, int>& vars,
                      map<string, int>& functions, int offset) {
    _rightside->compile(ofs, vars, functions, offset);
}

void Variable::print(ostream& os, int tab) { os << _id; }

VarType Variable::llvm_etype(LLVMGenCtx& ctx) const {
    return canonical_type(llvm_declared_type(ctx));
}

VarType Variable::compile_type(map<string, int>& vars) const {
    return canonical_type(compile_declared_type(vars));
}

VarType Variable::compile_declared_type(map<string, int>& vars) const {
    auto it = vars.find("$t:" + _id);
    return (it != vars.end()) ? (VarType)it->second : VarType::LONG;
}

void Variable::compile(vector<Code>& codes, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    try {
        codes.push_back(Code::makeCode(Code::MOVE, 2, 0));
        codes.push_back(Code::makeCode(Code::PUSHI, vars.at(_id), 0));
        codes.push_back(Code::makeCode(Code::POP, 3, 0));
        codes.push_back(Code::makeCode(Code::SUB, 0, 0));
        codes.push_back(Code::makeCode(Code::LOAD, 2, 2));
        codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    } catch (exception& ex) {
        throw CompileError(
            format("undefined variable: %s", _id.c_str()).c_str());
    }
}

void Variable::lcompile(vector<Code>& codes, map<string, int>& vars,
                        map<string, int>& functions, int offset) {
    try {
        codes.push_back(Code::makeCode(Code::MOVE, 2, 0));
        codes.push_back(Code::makeCode(Code::PUSHI, vars.at(_id), 0));
        codes.push_back(Code::makeCode(Code::POP, 3, 0));
        codes.push_back(Code::makeCode(Code::SUB, 0, 0));
        codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    } catch (exception& ex) {
        throw CompileError(
            format("undefined variable: %s", _id.c_str()).c_str());
    }
}

void CallFuncExp::print(ostream& os, int tab) {
    os << _id << "(";
    if (_args.size() > 0) {
        _args[0]->print(os, tab);
        for (int i = 1; i < _args.size(); i++) {
            os << ", ";
            _args[i]->print(os, tab);
        }
    }
    os << ")";
}

VarType CallFuncExp::compile_type(map<string, int>& vars) const {
    return canonical_type(compile_declared_type(vars));
}

VarType CallFuncExp::compile_declared_type(map<string, int>& vars) const {
    auto it = vars.find("$ret:" + _id);
    return it != vars.end() ? (VarType)it->second : VarType::LONG;
}

// Push the value of an argument as the type of its parameter.
static void compile_argument(vector<Code>& ofs, map<string, int>& vars, map<string, int>& functions,
                             int offset, Expression* argument, VarType type) {
    argument->compile(ofs, vars, functions, offset);
    VarType from = argument->compile_declared_type(vars);
    if (from == type) return;
    ofs.push_back(Code::makeCode(Code::POP, 3, 0));
    convert(ofs, 3, from, type);
    ofs.push_back(Code::makeCode(Code::PUSHR, 3, 0));
}

void CallFuncExp::compile(vector<Code>& ofs, map<string, int>& vars,
                          map<string, int>& functions, int offset) {
    for (size_t i = 0; i < _args.size(); i++) {
        auto param = functions.find("$param:" + _id + ":" + to_string(i));
        compile_argument(ofs, vars, functions, offset, _args[i], param != functions.end() ?
                         (VarType)param->second : _args[i]->compile_declared_type(vars));
    }
    int address = call_address(functions, _id);
    if (address) {
        compile_call_site(ofs, _id, location);
        ofs.push_back(Code::makeCode(Code::CALL, address, 0));
        if (_args.size() > 0) {
            for (auto arg : _args) {
                ofs.push_back(Code::makeCode(Code::POP, 3, 0));
            }
        }
        ofs.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    } else {
        throw CompileError(((location.empty() ? "" : location + ": ") + "undefined function: " + _id).c_str());
    }
}

void CallFuncExp::lcompile(vector<Code>& ofs, map<string, int>& vars,
                           map<string, int>& functions, int offset) {
    print(cerr, 0);
    throw CompileError("can't use as left side");
}

// ===== MemberAccess =====

static void member_lcompile_impl(const string& varname, const string& path,
                                  vector<Code>& codes, map<string, int>& vars) {
    auto type_it = g_var_struct_types.find(varname);
    if (type_it == g_var_struct_types.end())
        throw CompileError(("not a struct variable: " + varname).c_str());
    const string& struct_name = type_it->second;
    int flat_idx = get_flat_index(struct_name, path);
    if (varname == "$this" && vars.count("$thisptr")) {
        map<string, int> unused;
        Variable("$thisptr").compile(codes, vars, unused, 0);
        codes.push_back(Code::makeCode(Code::POP, 2, 0));
        codes.push_back(Code::makeCode(Code::PUSHI, flat_idx, 0));
        codes.push_back(Code::makeCode(Code::POP, 3, 0));
        codes.push_back(Code::makeCode(Code::SUB, 0, 0));
        codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
        return;
    }
    int slot = vars.at(varname) + flat_idx;
    codes.push_back(Code::makeCode(Code::MOVE, 2, 0));
    codes.push_back(Code::makeCode(Code::PUSHI, slot, 0));
    codes.push_back(Code::makeCode(Code::POP, 3, 0));
    codes.push_back(Code::makeCode(Code::SUB, 0, 0));
    codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void MemberAccess::print(ostream& os, int tab) {
    _object->print(os, tab);
    os << "." << _member;
}

void MemberAccess::compile(vector<Code>& codes, map<string, int>& vars,
                            map<string, int>& functions, int offset) {
    member_lcompile_impl(_object->getVarName(), getFieldPath(), codes, vars);
    codes.push_back(Code::makeCode(Code::POP, 2, 0));
    codes.push_back(Code::makeCode(Code::LOAD, 2, 2));
    codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void MemberAccess::lcompile(vector<Code>& codes, map<string, int>& vars,
                             map<string, int>& functions, int offset) {
    member_lcompile_impl(_object->getVarName(), getFieldPath(), codes, vars);
}

VarType MemberAccess::compile_type(map<string, int>& vars) const {
    return canonical_type(compile_declared_type(vars));
}

VarType MemberAccess::compile_declared_type(map<string, int>& vars) const {
    const string& varname = _object->getVarName();
    auto it = g_var_struct_types.find(varname);
    if (it == g_var_struct_types.end()) return VarType::LONG;
    try {
        string path = getFieldPath(), struct_name = it->second;
        while (true) {
            size_t dot = path.find('.');
            const auto& sdef = g_struct_defs[struct_name];
            int fidx = sdef.fieldIndex(path.substr(0, dot));
            if (fidx < 0) return VarType::LONG;
            if (dot == string::npos) return sdef.fields[fidx].type;
            struct_name = sdef.fields[fidx].struct_name;
            path = path.substr(dot + 1);
        }
    } catch (...) {
        return VarType::LONG;
    }
}

// ===== ThisExpr =====

void ThisExpr::print(ostream& os, int tab) { os << "this"; }

void ThisExpr::compile(vector<Code>& codes, map<string, int>& vars,
                       map<string, int>& functions, int offset) {
    // 'this' alone as rval doesn't make sense; used only via MemberAccess
    throw CompileError("'this' cannot be used as a standalone expression");
}

void ThisExpr::lcompile(vector<Code>& codes, map<string, int>& vars,
                        map<string, int>& functions, int offset) {
    throw CompileError("'this' cannot be used as a standalone lvalue");
}

// ===== StructInit =====

vector<pair<string, Expression *>> StructInit::getFieldArgs() const {
    vector<pair<string, Expression *>> result;
    auto def = g_struct_defs.find(_struct_name);
    if (def == g_struct_defs.end()) return result;
    auto constructor = def->second.constructor;
    if (constructor && !constructor->implicit) return result;
    for (auto arg : _args) {
        auto assign = dynamic_cast<Assign *>(arg);
        auto field = assign ? dynamic_cast<Variable *>(assign->getLeftSide()) : nullptr;
        result.push_back({field ? field->getVarName() : "", field ? assign->getExpr() : arg});
    }
    return result;
}

vector<Expression *> StructInit::getValues() const {
    auto fields = getFieldArgs();
    if (fields.empty()) return _args;
    vector<Expression *> result;
    for (auto &field : fields) result.push_back(field.second);
    return result;
}

void StructInit::print(ostream& os, int tab) {
    os << _struct_name << "(";
    for (int i = 0; i < (int)_args.size(); i++) {
        if (i > 0) os << ", ";
        _args[i]->print(os, tab);
    }
    os << ")";
}

// ===== Class AST methods =====

void ClassInit::print(ostream& os, int tab) {
    os << _class_name << "(";
    for (int i = 0; i < (int)_args.size(); i++) {
        if (i > 0) os << ", ";
        _args[i]->print(os, tab);
    }
    os << ")";
}

void ClassInit::compile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    throw CompileError("classes are only supported in LLVM target");
}

void ClassInit::lcompile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    throw CompileError("cannot use class instance initialization as lvalue");
}

void CallMethodExp::print(ostream& os, int tab) {
    _object->print(os, tab);
    os << "." << _method_name << "(";
    for (int i = 0; i < (int)_args.size(); i++) {
        if (i > 0) os << ", ";
        _args[i]->print(os, tab);
    }
    os << ")";
}

void CallMethodExp::compile(vector<Code>& codes, map<string, int>& vars,
                            map<string, int>& functions, int offset) {
    auto receiver = vm_struct_receiver(_object);
    const auto &def = g_struct_defs.at(receiver.type);
    auto it = def.methods.find(_method_name);
    if (it == def.methods.end()) throw CompileError(("unknown struct method: " + _method_name).c_str());
    if (_args.size() != it->second->params.size()) throw CompileError("incorrect struct method argument count");

    if (receiver.root == "$this" && vars.count("$thisptr"))
        Variable("$thisptr").compile(codes, vars, functions, offset);
    else Variable(receiver.root).lcompile(codes, vars, functions, offset);
    if (receiver.offset) {
        codes.push_back(Code::makeCode(Code::POP, 2, 0));
        codes.push_back(Code::makeCode(Code::PUSHI, receiver.offset, 0));
        codes.push_back(Code::makeCode(Code::POP, 3, 0));
        codes.push_back(Code::makeCode(Code::SUB, 0, 0));
        codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
    }
    for (size_t i = 0; i < _args.size(); ++i)
        compile_argument(codes, vars, functions, offset, _args[i], it->second->params[i]->getType());
    string function = def.name + "." + callee();
    int address = functions.count(function) ? functions.at(function) : 0;
    if (!address) address = pending_call(functions, function);
    compile_call_site(codes, _method_name, location);
    codes.push_back(Code::makeCode(Code::CALL, address, 0));
    for (size_t i = 0; i < _args.size() + 1; ++i) codes.push_back(Code::makeCode(Code::POP, 3, 0));
    codes.push_back(Code::makeCode(Code::PUSHR, 2, 0));
}

void CallMethodExp::lcompile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    throw CompileError("cannot use method call as lvalue");
}

VarType CallMethodExp::compile_type(map<string, int> &vars) const {
    return canonical_type(compile_declared_type(vars));
}

VarType CallMethodExp::compile_declared_type(map<string, int> &) const {
    auto receiver = vm_struct_receiver(_object);
    const auto &def = g_struct_defs.at(receiver.type);
    auto method = def.methods.find(_method_name);
    return method == def.methods.end() ? VarType::LONG : method->second->ret_type;
}

VarType CallMethodExp::llvm_etype(LLVMGenCtx& ctx) const {
    return canonical_type(llvm_declared_type(ctx));
}

void CallMethodSt::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    _call->print(os, tab);
    os << ";" << endl;
}

void CallMethodSt::compile(vector<Code>& codes, map<string, int>& vars,
                           map<string, int>& functions, int offset) {
    _call->compile(codes, vars, functions, offset);
    codes.push_back(Code::makeCode(Code::POP, 3, 0));
}

void ClassDef::print(ostream& os, int tab) {
    Node::addTab(os, tab);
    os << "class " << _info.name;
    os << " {" << endl;
    for (auto& f : _info.fields) {
        Node::addTab(os, tab + 1);
        os << "var " << f.name << ": " << vartype_name(f.type) << ";" << endl;
    }
    Node::addTab(os, tab);
    os << "}" << endl;
}

void ClassDef::compile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    // No-op for bytecode compiler
}

void ArrayLiteralExp::print(ostream& os, int tab) {
    os << "[";
    for (size_t i = 0; i < _elements.size(); i++) {
        if (i > 0) os << ", ";
        _elements[i]->print(os, tab);
    }
    os << "]";
}

void ArrayLiteralExp::compile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    throw CompileError("dynamic arrays are only supported in LLVM target");
}

void ArrayLiteralExp::lcompile(vector<Code>&, map<string, int>&, map<string, int>&, int) {
    throw CompileError("cannot use array literal as lvalue");
}

void ArrayLiteralExp::collect_strings(LLVMGenCtx& ctx) {
    for (auto* e : _elements) {
        if (e) e->collect_strings(ctx);
    }
}



void AsExp::print(ostream &os, int tab) {
    _value->print(os, tab);
    os << " as " << _class_name;
}
