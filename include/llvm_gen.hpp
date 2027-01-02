/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <iostream>
#include <map>
#include <sstream>
#include <set>
#include <string>
#include <vector>

#include "./vartype.hpp"

struct ParamInfo {
    VarType type;
    std::string struct_name;  // non-empty when type == VarType::STRUCT
};

// Signature info for a C function imported via a C header file.
struct CImportedFunc {
    std::string ret_type;            // LLVM return type: "i32", "i64", "ptr", "void", etc.
    std::vector<std::string> param_types;  // LLVM types for known (non-variadic) params
    bool is_variadic;
    bool ret_unsigned = false;       // widen the returned integer without a sign
    std::set<size_t> texts = {};     // the parameters declared as `char *`, from 0
};

// C functions that the generated code declares itself, so that a program can
// call them without importing their header.
bool is_runtime_c_function(const std::string &name);

// The target whose headers the functions below read, as for LLVMGenCtx. Set it before
// a program is parsed; the default is the host.
void set_c_target(const std::string &target_triple);
// The C function that a program with these headers calls, which a header or the runtime
// declares. Null if none of them does, as far as clang can tell.
const CImportedFunc *c_function(const std::vector<std::string> &header_paths, const std::string &name);
// Whether clang could read all of the headers, so that they have no other functions.
bool c_headers_are_known(const std::vector<std::string> &header_paths);
// Whether a C function that the header declares returns a real number. Reads the
// header with clang, once; false when clang or the header is missing.
bool c_function_returns_real(const std::string &header_path, const std::string &name);
// The same for all headers of a program, in the order of the imports. UNKNOWN if
// none of them, nor the runtime, declares the function as far as clang can tell.
enum class CResult { UNKNOWN, REAL, ADDRESS, OTHER };
CResult c_function_result(const std::vector<std::string> &header_paths, const std::string &name);

// Writes the functions of a header, one on each line, for `--emit-c-functions`.
// See docs/spec/selfhost-compare.md. The triple is empty for the host.
void print_c_functions(const std::string &header_path, const std::string &target_triple, std::ostream &out);

struct LLVMGenCtx {
    std::ostream& out;
    // Output target, whose ABI C headers are read for. Empty: the default
    // target of clang (the host), which also compiles the IR in that case.
    std::string target_triple;
    int counter;
    std::map<std::string, std::string> vars;
    std::map<std::string, VarType> var_types;
    std::set<std::string> defined_funcs;
    std::set<std::string> const_vars;
    std::map<std::string, std::vector<VarType>> func_param_types;
    // struct support
    std::map<std::string, std::map<std::string, std::string>> struct_field_ptrs;
    std::map<std::string, std::string> struct_var_types;
    std::string this_var;  // current 'this' variable name during struct init
    bool terminated;
    std::string current_function;
    // struct param/return support
    std::map<std::string, std::vector<ParamInfo>> func_param_info;
    std::map<std::string, std::string> func_return_struct;  // func -> return struct name
    std::map<std::string, TypeInfo> func_return_class;     // func -> class or `any Trait` it returns
    std::vector<std::string> sret_field_ptrs;  // ptr regs for sret params
    std::string current_ret_struct;            // struct name if current func returns struct
    std::vector<std::string> struct_result;    // where the next method call writes the struct it returns
    VarType current_method_ret_type = VarType::LONG; // declared type; `main` has LONG
    std::set<std::string> func_return_pointer;
    std::set<std::string> func_return_float;   // free functions returning float/double
    std::set<std::string> func_return_string;  // Dorothy functions returning string (+1)
    bool current_ret_is_pointer = false;
    bool current_ret_is_class = false;         // true if current func returns class
    bool in_class_constructor = false;         // it returns nothing
    bool current_ret_is_string = false;        // true if current func returns string
    // nested struct support: var -> (dotted-path -> struct_name)
    std::map<std::string, std::map<std::string, std::string>> struct_subfield_types;
    // C header import: function name -> signature (populated by ImportCHeader::llvm_pre_register)
    std::map<std::string, CImportedFunc> c_imported_funcs;
    std::set<std::string> named_imports;  // declared by `import name;`, without a signature
    // Array variable name -> raw alloca ptr register (for provenance-safe pointer passing)
    std::map<std::string, std::string> array_data_ptrs;
    // Fixed array variable name -> number of elements
    std::map<std::string, int> array_lengths;
    // Array variable name -> declared element type
    std::map<std::string, VarType> array_elem_types;
    // Class support
    std::map<std::string, std::string> class_var_types;
    std::map<std::string, bool> class_var_nullable;
    std::string this_class;
    std::string this_ptr_reg;
    bool classes_emitted = false;
    // String primitive support
    std::map<std::string, std::string> str_literal_map;
    int str_lit_counter = 0;
    std::map<std::string, std::string> diag_literals; // plain C strings for reports
    bool str_runtime_emitted = false;
    // Dynamic Array support
    std::map<std::string, TypeInfo> array_var_typeinfo;
    bool array_runtime_emitted = false;
    std::map<std::string, bool> struct_boxes;  // structs stored in arrays -> box code emitted
    bool null_check_emitted = false;

    std::map<std::string, TypeInfo> func_return_array;  // Dorothy functions returning Array (+1)
    bool current_ret_is_array = false;         // true if current func returns Array

    // A slot that owns a reference: its address and the kind of reference it
    // holds (STRING, CLASS or ARRAY).
    struct OwnedSlot {
        std::string addr;
        VarType type;
    };

    // Scope management for reference counting (ARC). Every slot registered
    // here (variables, parameters and the reference leaves of struct
    // variables) is released when the scope ends.
    struct Scope {
        std::vector<OwnedSlot> owned;
    };
    std::vector<Scope> scopes;

    // References that an expression created and the current statement owns
    // (concatenations, array literals, calls returning a string or an
    // array). They are released when the statement ends (see
    // flush_ref_temps in llvm_gen.cpp).
    std::vector<OwnedSlot> ref_temps;

    // While a function body is being emitted, allocas go here so they can be
    // placed at the top of the entry block (see FunctionBodyBuffer).
    std::ostringstream* alloca_out = nullptr;
    std::ostream& allocas() { return alloca_out ? *alloca_out : out; }

    void push_scope() {
        scopes.emplace_back();
    }

    // Register a slot holding a STRING, CLASS or ARRAY reference.
    void register_owned(const std::string& addr_ptr, VarType type) {
        if (scopes.empty()) {
            push_scope();
        }
        scopes.back().owned.push_back({addr_ptr, type});
    }

    void register_class_var(const std::string& addr_ptr) {
        register_owned(addr_ptr, VarType::CLASS);
    }

    void register_string_var(const std::string& addr_ptr) {
        register_owned(addr_ptr, VarType::STRING);
    }

    void register_array_var(const std::string& addr_ptr) {
        register_owned(addr_ptr, VarType::ARRAY);
    }

    void emit_release_scope(const Scope& scope);
    void pop_scope();
    void emit_release_all_scopes();

    explicit LLVMGenCtx(std::ostream& o, const std::string& triple = "")
        : out(o), target_triple(triple), counter(0), terminated(false), classes_emitted(false) {}

    std::string fresh(const std::string& prefix = "t") {
        return "%" + prefix + "." + std::to_string(counter++);
    }

    std::string freshLabel(const std::string& prefix = "bb") {
        return prefix + "." + std::to_string(counter++);
    }

    void startBlock(const std::string& label) {
        out << "\n" << label << ":\n";
        terminated = false;
    }
};

