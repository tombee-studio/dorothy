/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <cstdio>
#include <cstring>
#include <map>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <unistd.h>
#ifdef _WIN32
#include <process.h>
#endif
#include "../include/ast.hpp"
#include "../include/contract.hpp"

using std::to_string;
using std::string;
using std::vector;

// ===== C header import: type conversion and clang AST parsing =====

static string trim_str(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
    return (a == string::npos) ? "" : s.substr(a, b - a + 1);
}

// The types of a header, as clang reports them for one output target.
struct CTypeMap {
    std::map<string, string> llvm;       // `long` and every typedef -> LLVM type
    std::set<string> unsigned_typedefs;
};

// Convert a C type string (e.g. "const char *restrict") to an LLVM type.
static string c_type_to_llvm(string t, const CTypeMap& target_types) {
    t = trim_str(t);
    // Pointer: any type containing '*' or '[]', or '^' for a block of macOS
    if (t.find_first_of("*[^") != string::npos) return "ptr";
    // Remove qualifiers
    for (const char* q : {"const ", "volatile ", "restrict ", "__restrict__ ",
                           "__restrict ", "unsigned ", "signed "}) {
        size_t pos;
        string qw(q);
        while ((pos = t.find(qw)) != string::npos) t.erase(pos, qw.size());
    }
    t = trim_str(t);
    // A tag may have the same name as a typedef; it is not looked up.
    for (const char* tag : {"struct ", "enum ", "union "})
        if (t.rfind(tag, 0) == 0) return "i32";
    // Widths that depend on the target
    if (t == "long int") t = "long";
    auto known = target_types.llvm.find(t);
    if (known != target_types.llvm.end()) return known->second;
    // Widths that are the same on every supported target
    if (t == "void")   return "void";
    if (t == "_Bool" || t == "bool") return "i1";
    if (t == "char")   return "i8";
    if (t == "short" || t == "short int") return "i16";
    if (t == "long long" || t == "long long int") return "i64";
    // Names clang gives to the types of sizeof and pointer differences
    if (t == "__size_t" || t == "__signed_size_t" || t == "__ptrdiff_t") return "i64";
    if (t == "float")  return "float";
    if (t == "double" || t == "long double") return "double";
    return "i32";  // int, enums and unknown types
}

// Whether a C type string is an unsigned integer, also through a typedef.
static bool is_unsigned_c_type(const string& t, const CTypeMap& target_types) {
    if (t.find_first_of("*[(") != string::npos) return false;
    std::istringstream words(t);
    for (string word, previous; words >> word; previous = word) {
        bool tag = previous == "struct" || previous == "enum" || previous == "union";
        if (word == "unsigned" || (!tag && target_types.unsigned_typedefs.count(word))) return true;
    }
    return false;
}

// Whether a C type string is `char *`, such as "const char *restrict". A typedef is not,
// as Windows has names for it, such as LPCSTR, that stand for a number too.
static bool is_c_text(const string& t) {
    size_t star = t.find('*');
    if (star == string::npos || t.find_first_of("*[(", star + 1) != string::npos) return false;
    std::istringstream words(t.substr(0, star));
    bool text = false;
    for (string word; words >> word;) {
        if (word == "char") text = true;
        else if (word != "const" && word != "volatile") return false;
    }
    return text;
}

// Where the parameter list of a function type starts. A function that returns a pointer to a
// function or to an array has it inside: "void (*(int, void (*)(int)))(int)" takes an int and a
// pointer, and "int (*(*(char))(long))(int)" takes a char.
static size_t c_parameters(const string& type, bool& returns_pointer) {
    size_t open = type.find('(');
    returns_pointer = false;
    while (open != string::npos) {
        size_t next = type.find_first_not_of(' ', open + 1);
        if (next == string::npos || (type[next] != '*' && type[next] != '^')) break;
        returns_pointer = true;
        open = type.find('(', next);
    }
    return open;
}

// Parse "int (const char *, ...)" → {ret_llvm, [param_llvm_or_"..."]}, and the
// parameters that are texts.
static std::pair<string, vector<string>> parse_c_func_type(const string& type_str,
                                                        const CTypeMap& target_types,
                                                        std::set<size_t>& texts) {
    bool returns_pointer;
    size_t lp = c_parameters(type_str, returns_pointer);
    if (lp == string::npos) return {"i64", {}};
    string ret_llvm = returns_pointer ? "ptr" : c_type_to_llvm(type_str.substr(0, lp), target_types);

    // Find the ')' matching the parameter list's '(' (the type may be followed
    // by attributes such as "__attribute__((cdecl))" on Windows).
    size_t rp = string::npos;
    {
        int d = 0;
        for (size_t i = lp; i < type_str.size(); i++) {
            if (type_str[i] == '(') d++;
            else if (type_str[i] == ')' && --d == 0) { rp = i; break; }
        }
    }
    if (rp == string::npos || rp <= lp) return {ret_llvm, {}};
    string params_str = trim_str(type_str.substr(lp + 1, rp - lp - 1));

    vector<string> params;
    if (params_str.empty() || params_str == "void") return {ret_llvm, params};

    int depth = 0;
    string cur;
    auto add = [&] {
        string p = trim_str(cur);
        if (is_c_text(p)) texts.insert(params.size());
        params.push_back(p == "..." ? "..." : c_type_to_llvm(p, target_types));
        cur.clear();
    };
    for (char c : params_str) {
        if (c == '(' || c == '<') { depth++; cur += c; }
        else if (c == ')' || c == '>') { depth--; cur += c; }
        else if (c == ',' && depth == 0) add();
        else cur += c;
    }
    if (!cur.empty()) add();
    return {ret_llvm, params};
}

// Escape raw characters for LLVM IR string literal constant
static string llvm_escape_string(const string& s) {
    string out;
    for (unsigned char c : s) {
        if (c >= 32 && c <= 126 && c != '\\' && c != '"') {
            out += c;
        } else {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\%02X", c);
            out += buf;
        }
    }
    return out;
}

// Header of a string created at runtime (see emit_string_runtime).
static const int kStrHeaderSize = 24;
static const char* const kStrMagic = "4931285939461059105";  // "DoroStr!"

// Class instances start with { ptr vtable, i64 strong_rc, i64 weak_rc };
// field i of a class is at index kClassFieldBase + i.
static const int kClassFieldBase = 3;

// Element kind stored in an array header: which elements the array owns.
static const int kElemOther = 0;
static const int kElemString = 1;
static const int kElemClass = 2;
static const int kElemArray = 3;
// The array has numbers (or C pointers), and maybe references too, because the type `Array` does not
// say what its elements are. It owns none of them: a number must never be released.
static const int kElemNumber = 4;

static int elem_kind_of(VarType type) {
    switch (type) {
        case VarType::STRING: return kElemString;
        case VarType::CLASS:  return kElemClass;
        case VarType::ARRAY:  return kElemArray;
        default:              return kElemOther;
    }
}

static VarType type_of_elem_kind(int kind) {
    switch (kind) {
        case kElemString: return VarType::STRING;
        case kElemClass:  return VarType::CLASS;
        case kElemArray:  return VarType::ARRAY;
        default:          return VarType::LONG;
    }
}

// True for the types whose values are references the holder owns.
static bool is_owned_ref_type(VarType type) {
    return elem_kind_of(type) != kElemOther;
}

static const std::map<string, CImportedFunc>& runtime_c_functions() {
    static const std::map<string, CImportedFunc> functions = {
        {"malloc", {"ptr", {"i64"}, false}},          {"realloc", {"ptr", {"ptr", "i64"}, false}},
        {"free", {"void", {"ptr"}, false}},           {"strlen", {"i64", {"ptr"}, false, false, {0}}},
        {"strcpy", {"ptr", {"ptr", "ptr"}, false, false, {0, 1}}}, {"strcat", {"ptr", {"ptr", "ptr"}, false, false, {0, 1}}},
        {"strcmp", {"i32", {"ptr", "ptr"}, false, false, {0, 1}}}, {"puts", {"i32", {"ptr"}, false, false, {0}}},
        {"printf", {"i32", {"ptr"}, true, false, {0}}}, {"exit", {"void", {"i32"}, false}}};
    return functions;
}

// The C function that a call of `id` runs, or nullptr. A function of the program
// comes before a C function with the same name.
static const CImportedFunc* called_c_function(const LLVMGenCtx& ctx, const string& id) {
    auto it = ctx.c_imported_funcs.find(id);
    return it == ctx.c_imported_funcs.end() || ctx.defined_funcs.count(id) ? nullptr : &it->second;
}

// The name of a function in the IR. A function of the program gets another name when
// a C header or the runtime declares a C function with its name. Call this only after
// every header is registered. emit_contract_runtime declares `write` and `snprintf`.
static string function_symbol(const LLVMGenCtx& ctx, const string& id) {
    if (id == "main" || !ctx.defined_funcs.count(id)) return id;
    bool taken = ctx.c_imported_funcs.count(id) || is_runtime_c_function(id) || id == "write" || id == "snprintf";
    return taken ? "_dorothy_user." + id : id;
}

static void emit_string_runtime(LLVMGenCtx& ctx) {
    if (ctx.str_runtime_emitted) return;
    ctx.str_runtime_emitted = true;

    if (!ctx.c_imported_funcs.count("malloc")) {
        ctx.out << "declare ptr @malloc(i64)\n\n";
        ctx.c_imported_funcs["malloc"] = {"ptr", {"i64"}, false};
    }
    if (!ctx.c_imported_funcs.count("strlen")) {
        ctx.out << "declare i64 @strlen(ptr)\n\n";
        ctx.c_imported_funcs["strlen"] = {"i64", {"ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("strcpy")) {
        ctx.out << "declare ptr @strcpy(ptr, ptr)\n\n";
        ctx.c_imported_funcs["strcpy"] = {"ptr", {"ptr", "ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("strcat")) {
        ctx.out << "declare ptr @strcat(ptr, ptr)\n\n";
        ctx.c_imported_funcs["strcat"] = {"ptr", {"ptr", "ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("strcmp")) {
        ctx.out << "declare i32 @strcmp(ptr, ptr)\n\n";
        ctx.c_imported_funcs["strcmp"] = {"i32", {"ptr", "ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("free")) {
        ctx.out << "declare void @free(ptr)\n\n";
        ctx.c_imported_funcs["free"] = {"void", {"ptr"}, false};
    }

    ctx.out << "@.str.empty = private unnamed_addr constant [1 x i8] c\"\\00\", align 1\n\n";

    // Strings created at runtime carry a 24-byte header in front of their
    // characters, so a `string` is still a plain `char*` for C functions:
    //
    //   base + 0   (unused, keeps the characters at 8 mod 16)
    //   base + 8   i64 reference count      (chars - 16)
    //   base + 16  i64 magic number         (chars - 8)
    //   base + 24  characters, NUL-terminated
    //
    // String literals and pointers that came from C have no header, and
    // retain/release must leave them alone. malloc returns 16-byte aligned
    // memory, so runtime strings are the only ones that are *guaranteed* to
    // sit at 8 mod 16; anything else is skipped without reading memory. For a
    // pointer at 8 mod 16, chars - 8 is in the same page as chars, so checking
    // the magic number never touches an unmapped page.
    // For a literal that read is still out of bounds, which the optimizer may
    // treat as undefined and then free the literal. The empty asm hides where
    // the pointer came from.
    ctx.out << "define ptr @_dorothy_str_concat(ptr %s1, ptr %s2) {\n"
            << "entry:\n"
            << "  %s1_null = icmp eq ptr %s1, null\n"
            << "  %s1_safe = select i1 %s1_null, ptr @.str.empty, ptr %s1\n"
            << "  %s2_null = icmp eq ptr %s2, null\n"
            << "  %s2_safe = select i1 %s2_null, ptr @.str.empty, ptr %s2\n"
            << "  %l1 = call i64 @strlen(ptr %s1_safe)\n"
            << "  %l2 = call i64 @strlen(ptr %s2_safe)\n"
            << "  %tot = add i64 %l1, %l2\n"
            << "  %tot1 = add i64 %tot, " << (kStrHeaderSize + 1) << "\n"
            << "  %base = call ptr @malloc(i64 %tot1)\n"
            << "  %rc_slot = getelementptr i8, ptr %base, i64 8\n"
            << "  store i64 1, ptr %rc_slot\n"
            << "  %magic_slot = getelementptr i8, ptr %base, i64 16\n"
            << "  store i64 " << kStrMagic << ", ptr %magic_slot\n"
            << "  %mem = getelementptr i8, ptr %base, i64 " << kStrHeaderSize << "\n"
            << "  %c1 = call ptr @strcpy(ptr %mem, ptr %s1_safe)\n"
            << "  %c2 = call ptr @strcat(ptr %mem, ptr %s2_safe)\n"
            << "  ret ptr %mem\n"
            << "}\n\n";

    // Returns true when %s points at the characters of a runtime string.
    ctx.out << "define i1 @_dorothy_str_is_managed(ptr %s) {\n"
            << "entry:\n"
            << "  %addr = ptrtoint ptr %s to i64\n"
            << "  %low = and i64 %addr, 15\n"
            << "  %aligned = icmp eq i64 %low, 8\n"
            << "  br i1 %aligned, label %check, label %no\n"
            << "check:\n"
            << "  %opaque = call ptr asm \"\", \"=r,0\"(ptr %s)\n"
            << "  %magic_slot = getelementptr i8, ptr %opaque, i64 -8\n"
            << "  %magic = load i64, ptr %magic_slot\n"
            << "  %ours = icmp eq i64 %magic, " << kStrMagic << "\n"
            << "  ret i1 %ours\n"
            << "no:\n"
            << "  ret i1 false\n"
            << "}\n\n";

    ctx.out << "define void @_dorothy_str_retain(ptr %s) {\n"
            << "entry:\n"
            << "  %managed = call i1 @_dorothy_str_is_managed(ptr %s)\n"
            << "  br i1 %managed, label %inc, label %done\n"
            << "inc:\n"
            << "  %rc_slot = getelementptr i8, ptr %s, i64 -16\n"
            << "  %rc = load i64, ptr %rc_slot\n"
            << "  %next = add i64 %rc, 1\n"
            << "  store i64 %next, ptr %rc_slot\n"
            << "  br label %done\n"
            << "done:\n"
            << "  ret void\n"
            << "}\n\n";

    ctx.out << "define void @_dorothy_str_release(ptr %s) {\n"
            << "entry:\n"
            << "  %managed = call i1 @_dorothy_str_is_managed(ptr %s)\n"
            << "  br i1 %managed, label %dec, label %done\n"
            << "dec:\n"
            << "  %rc_slot = getelementptr i8, ptr %s, i64 -16\n"
            << "  %rc = load i64, ptr %rc_slot\n"
            << "  %next = sub i64 %rc, 1\n"
            << "  store i64 %next, ptr %rc_slot\n"
            << "  %is_zero = icmp eq i64 %next, 0\n"
            << "  br i1 %is_zero, label %do_free, label %done\n"
            << "do_free:\n"
            << "  %magic_slot = getelementptr i8, ptr %s, i64 -8\n"
            << "  store i64 0, ptr %magic_slot\n"
            << "  %base = getelementptr i8, ptr %s, i64 -" << kStrHeaderSize << "\n"
            << "  call void @free(ptr %base)\n"
            << "  br label %done\n"
            << "done:\n"
            << "  ret void\n"
            << "}\n\n";

    ctx.out << "define i32 @_dorothy_str_cmp(ptr %s1, ptr %s2) {\n"
            << "entry:\n"
            << "  %s1_null = icmp eq ptr %s1, null\n"
            << "  %s1_safe = select i1 %s1_null, ptr @.str.empty, ptr %s1\n"
            << "  %s2_null = icmp eq ptr %s2, null\n"
            << "  %s2_safe = select i1 %s2_null, ptr @.str.empty, ptr %s2\n"
            << "  %res = call i32 @strcmp(ptr %s1_safe, ptr %s2_safe)\n"
            << "  ret i32 %res\n"
            << "}\n\n";
}

static void emit_null_check_runtime(LLVMGenCtx& ctx) {
    if (ctx.null_check_emitted) return;
    ctx.null_check_emitted = true;

    if (!ctx.c_imported_funcs.count("puts")) {
        ctx.out << "declare i32 @puts(ptr)\n\n";
        ctx.c_imported_funcs["puts"] = {"i32", {"ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("exit")) {
        ctx.out << "declare void @exit(i32)\n\n";
        ctx.c_imported_funcs["exit"] = {"void", {"i32"}, false};
    }

    ctx.out << "@.str.npe = private unnamed_addr constant [57 x i8] c\"NullPointerException: Attempted to access null reference\\00\", align 1\n\n";

    ctx.out << "define void @_dorothy_panic_null() noreturn cold {\n"
            << "entry:\n"
            << "  call i32 @puts(ptr @.str.npe)\n"
            << "  call void @exit(i32 1)\n"
            << "  unreachable\n"
            << "}\n\n";

    // `alwaysinline`, here and below, is for the small functions that programs call most. What they
    // seldom need is in functions of its own, so that little code is repeated.
    ctx.out << "define void @_dorothy_check_null(ptr %obj) alwaysinline {\n"
            << "entry:\n"
            << "  %is_null = icmp eq ptr %obj, null\n"
            << "  br i1 %is_null, label %err, label %ok\n"
            << "err:\n"
            << "  call void @_dorothy_panic_null()\n"
            << "  unreachable\n"
            << "ok:\n"
            << "  ret void\n"
            << "}\n\n";
}

static void emit_array_runtime(LLVMGenCtx& ctx) {
    if (ctx.array_runtime_emitted) return;
    ctx.array_runtime_emitted = true;

    // Clears fixed-size arrays.
    ctx.out << "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n\n";

    emit_null_check_runtime(ctx);

    if (!ctx.c_imported_funcs.count("malloc")) {
        ctx.out << "declare ptr @malloc(i64)\n\n";
        ctx.c_imported_funcs["malloc"] = {"ptr", {"i64"}, false};
    }
    if (!ctx.c_imported_funcs.count("free")) {
        ctx.out << "declare void @free(ptr)\n\n";
        ctx.c_imported_funcs["free"] = {"void", {"ptr"}, false};
    }
    if (!ctx.c_imported_funcs.count("realloc")) {
        ctx.out << "declare ptr @realloc(ptr, i64)\n\n";
        ctx.c_imported_funcs["realloc"] = {"ptr", {"ptr", "i64"}, false};
    }
    if (!ctx.c_imported_funcs.count("exit")) {
        ctx.out << "declare void @exit(i32)\n\n";
        ctx.c_imported_funcs["exit"] = {"void", {"i32"}, false};
    }
    if (!ctx.c_imported_funcs.count("printf")) {
        ctx.out << "declare i32 @printf(ptr, ...)\n\n";
        ctx.c_imported_funcs["printf"] = {"i32", {"ptr"}, true};
    }

    // Array header (see the ownership rules above flush_ref_temps):
    //   0: ptr data, 1: i64 size, 2: i64 capacity,
    //   3: i64 reference count, 4: i64 element kind (kElem*)
    // Elements are untyped i64 slots; the element kind says which of them are
    // references the array owns. An array starts with the kind of the elements
    // of its literal when it is known, and takes the kind of the first push/set
    // that knows it otherwise. An array that gets a number has kElemNumber from then on.
    ctx.out << "%struct._dorothy_array = type { ptr, i64, i64, i64, i64 }\n\n";

    ctx.out << "@.str.bounds_err = private unnamed_addr constant [38 x i8] c\"IndexOutOfBoundsException: index %ld\\0A\\00\", align 1\n\n";

    ctx.out << "define void @_dorothy_panic_bounds(i64 %idx) noreturn cold {\n"
            << "entry:\n"
            << "  %p = call i32 (ptr, ...) @printf(ptr @.str.bounds_err, i64 %idx)\n"
            << "  call void @exit(i32 1)\n"
            << "  unreachable\n"
            << "}\n\n";

    ctx.out << "@.str.division_err = private unnamed_addr constant [39 x i8] c\"ArithmeticException: division by zero\\0A\\00\", align 1\n\n";
    ctx.out << "define void @_dorothy_panic_division() noreturn cold {\n"
            << "entry:\n"
            << "  %p = call i32 (ptr, ...) @printf(ptr @.str.division_err)\n"
            << "  call void @exit(i32 1)\n"
            << "  unreachable\n"
            << "}\n\n";

    // Retain/release one element according to the array's element kind.
    for (const char* op : {"retain", "release"}) {
        string o(op);
        ctx.out << "define void @_dorothy_array_" << o << "_elem(i64 %kind, i64 %val) {\n"
                << "entry:\n"
                << "  %p = inttoptr i64 %val to ptr\n"
                << "  switch i64 %kind, label %done [ i64 " << kElemString << ", label %str"
                << " i64 " << kElemClass << ", label %cls i64 " << kElemArray << ", label %arr ]\n"
                << "str:\n"
                << "  call void @_dorothy_str_" << o << "(ptr %p)\n"
                << "  br label %done\n"
                << "cls:\n"
                << "  call void @_dorothy_" << o << "(ptr %p)\n"
                << "  br label %done\n"
                << "arr:\n"
                << "  call void @_dorothy_array_" << o << "(ptr %p)\n"
                << "  br label %done\n"
                << "done:\n"
                << "  ret void\n"
                << "}\n\n";
    }

    // Updates the element kind of %arr for a value that it gets, and returns the kind by which the
    // value is retained. %kind is 0 if the program does not say what %val is. Then it is like the
    // other elements, and in an array without a kind it can be a number, unless it is null.
    ctx.out << "define i64 @_dorothy_array_adopt_kind(ptr %arr, i64 %kind, i64 %val) {\n"
            << "entry:\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  %cur = load i64, ptr %kind_ptr\n"
            << "  %unset = icmp eq i64 %cur, 0\n"
            << "  %unknown = icmp eq i64 %kind, 0\n"
            << "  %none = icmp eq i64 %val, 0\n"
            << "  %guess = select i1 %none, i64 0, i64 " << kElemNumber << "\n"
            << "  %given = select i1 %unknown, i64 %guess, i64 %kind\n"
            << "  %number = icmp eq i64 %kind, " << kElemNumber << "\n"
            << "  %change = or i1 %unset, %number\n"
            << "  %next = select i1 %change, i64 %given, i64 %cur\n"
            << "  store i64 %next, ptr %kind_ptr\n"
            << "  %res = select i1 %unknown, i64 %cur, i64 %kind\n"
            << "  ret i64 %res\n"
            << "}\n\n";

    // An array without capacity has no buffer until the first push.
    ctx.out << "define ptr @_dorothy_array_new(i64 %cap, i64 %kind) {\n"
            << "entry:\n"
            << "  %arr = call ptr @malloc(i64 40)\n"
            << "  %empty = icmp eq i64 %cap, 0\n"
            << "  br i1 %empty, label %init, label %alloc\n"
            << "alloc:\n"
            << "  %bytes = mul i64 %cap, 8\n"
            << "  %new_buf = call ptr @malloc(i64 %bytes)\n"
            << "  br label %init\n"
            << "init:\n"
            << "  %buf = phi ptr [ null, %entry ], [ %new_buf, %alloc ]\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  store ptr %buf, ptr %data_ptr\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  store i64 0, ptr %size_ptr\n"
            << "  %cap_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 2\n"
            << "  store i64 %cap, ptr %cap_ptr\n"
            << "  %rc_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 3\n"
            << "  store i64 1, ptr %rc_ptr\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  store i64 %kind, ptr %kind_ptr\n"
            << "  ret ptr %arr\n"
            << "}\n\n";

    ctx.out << "define void @_dorothy_array_retain(ptr %arr) {\n"
            << "entry:\n"
            << "  %is_null = icmp eq ptr %arr, null\n"
            << "  br i1 %is_null, label %done, label %inc\n"
            << "inc:\n"
            << "  %rc_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 3\n"
            << "  %rc = load i64, ptr %rc_ptr\n"
            << "  %next = add i64 %rc, 1\n"
            << "  store i64 %next, ptr %rc_ptr\n"
            << "  br label %done\n"
            << "done:\n"
            << "  ret void\n"
            << "}\n\n";

    // When the last reference goes away, the array releases the elements it
    // owns and frees its buffer and header.
    ctx.out << "define void @_dorothy_array_release(ptr %arr) {\n"
            << "entry:\n"
            << "  %is_null = icmp eq ptr %arr, null\n"
            << "  br i1 %is_null, label %done, label %dec\n"
            << "dec:\n"
            << "  %rc_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 3\n"
            << "  %rc = load i64, ptr %rc_ptr\n"
            << "  %next = sub i64 %rc, 1\n"
            << "  store i64 %next, ptr %rc_ptr\n"
            << "  %is_zero = icmp eq i64 %next, 0\n"
            << "  br i1 %is_zero, label %destroy, label %done\n"
            << "destroy:\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  %kind = load i64, ptr %kind_ptr\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %buf = load ptr, ptr %data_ptr\n"
            << "  %owned = and i64 %kind, 3\n"
            << "  %owns = icmp ne i64 %owned, 0\n"
            << "  br i1 %owns, label %loop, label %free_buf\n"
            << "loop:\n"
            << "  %i = phi i64 [ 0, %destroy ], [ %next_i, %body ]\n"
            << "  %more = icmp slt i64 %i, %size\n"
            << "  br i1 %more, label %body, label %free_buf\n"
            << "body:\n"
            << "  %slot = getelementptr i64, ptr %buf, i64 %i\n"
            << "  %val = load i64, ptr %slot\n"
            << "  call void @_dorothy_array_release_elem(i64 %kind, i64 %val)\n"
            << "  %next_i = add i64 %i, 1\n"
            << "  br label %loop\n"
            << "free_buf:\n"
            << "  call void @free(ptr %buf)\n"
            << "  call void @free(ptr %arr)\n"
            << "  br label %done\n"
            << "done:\n"
            << "  ret void\n"
            << "}\n\n";

    // Makes room for more elements.
    ctx.out << "define void @_dorothy_array_grow(ptr %arr) {\n"
            << "entry:\n"
            << "  %cap_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 2\n"
            << "  %cap = load i64, ptr %cap_ptr\n"
            << "  %first = icmp eq i64 %cap, 0\n"
            << "  %twice = mul i64 %cap, 2\n"
            << "  %new_cap = select i1 %first, i64 4, i64 %twice\n"
            << "  store i64 %new_cap, ptr %cap_ptr\n"
            << "  %new_bytes = mul i64 %new_cap, 8\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %old_buf = load ptr, ptr %data_ptr\n"
            << "  %new_buf = call ptr @realloc(ptr %old_buf, i64 %new_bytes)\n"
            << "  store ptr %new_buf, ptr %data_ptr\n"
            << "  ret void\n"
            << "}\n\n";

    // The array takes its own reference to %val. Nothing has to be counted if
    // both the array and the value are of kElemNumber.
    ctx.out << "define void @_dorothy_array_push(ptr %arr, i64 %val, i64 %static_kind) alwaysinline {\n"
            << "entry:\n"
            << "  call void @_dorothy_check_null(ptr %arr)\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  %cur = load i64, ptr %kind_ptr\n"
            << "  %both = and i64 %cur, %static_kind\n"
            << "  %plain = icmp eq i64 %both, " << kElemNumber << "\n"
            << "  br i1 %plain, label %add, label %own\n"
            << "own:\n"
            << "  %kind = call i64 @_dorothy_array_adopt_kind(ptr %arr, i64 %static_kind, i64 %val)\n"
            << "  call void @_dorothy_array_retain_elem(i64 %kind, i64 %val)\n"
            << "  br label %add\n"
            << "add:\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  %cap_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 2\n"
            << "  %cap = load i64, ptr %cap_ptr\n"
            << "  %full = icmp sge i64 %size, %cap\n"
            << "  br i1 %full, label %grow, label %store\n"
            << "grow:\n"
            << "  call void @_dorothy_array_grow(ptr %arr)\n"
            << "  br label %store\n"
            << "store:\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %buf = load ptr, ptr %data_ptr\n"
            << "  %slot = getelementptr i64, ptr %buf, i64 %size\n"
            << "  store i64 %val, ptr %slot\n"
            << "  %new_size = add i64 %size, 1\n"
            << "  store i64 %new_size, ptr %size_ptr\n"
            << "  ret void\n"
            << "}\n\n";

    ctx.out << "define i64 @_dorothy_array_size(ptr %arr) alwaysinline {\n"
            << "entry:\n"
            << "  call void @_dorothy_check_null(ptr %arr)\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  ret i64 %size\n"
            << "}\n\n";

    ctx.out << "define i64 @_dorothy_array_get(ptr %arr, i64 %idx) alwaysinline {\n"
            << "entry:\n"
            << "  call void @_dorothy_check_null(ptr %arr)\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  %neg = icmp slt i64 %idx, 0\n"
            << "  %oob = icmp sge i64 %idx, %size\n"
            << "  %bad = or i1 %neg, %oob\n"
            << "  br i1 %bad, label %err, label %ok\n"
            << "err:\n"
            << "  call void @_dorothy_panic_bounds(i64 %idx)\n"
            << "  unreachable\n"
            << "ok:\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %buf = load ptr, ptr %data_ptr\n"
            << "  %slot = getelementptr i64, ptr %buf, i64 %idx\n"
            << "  %val = load i64, ptr %slot\n"
            << "  ret i64 %val\n"
            << "}\n\n";

    // Retains the new element before releasing the one it replaces, so
    // `a[i] = a[i]` keeps the element alive. As in push, other elements need neither.
    ctx.out << "define void @_dorothy_array_set(ptr %arr, i64 %idx, i64 %val, i64 %static_kind) alwaysinline {\n"
            << "entry:\n"
            << "  call void @_dorothy_check_null(ptr %arr)\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  %neg = icmp slt i64 %idx, 0\n"
            << "  %oob = icmp sge i64 %idx, %size\n"
            << "  %bad = or i1 %neg, %oob\n"
            << "  br i1 %bad, label %err, label %ok\n"
            << "err:\n"
            << "  call void @_dorothy_panic_bounds(i64 %idx)\n"
            << "  unreachable\n"
            << "ok:\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %buf = load ptr, ptr %data_ptr\n"
            << "  %slot = getelementptr i64, ptr %buf, i64 %idx\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  %cur = load i64, ptr %kind_ptr\n"
            << "  %both = and i64 %cur, %static_kind\n"
            << "  %plain = icmp eq i64 %both, " << kElemNumber << "\n"
            << "  br i1 %plain, label %store, label %own\n"
            << "store:\n"
            << "  store i64 %val, ptr %slot\n"
            << "  ret void\n"
            << "own:\n"
            << "  %kind = call i64 @_dorothy_array_adopt_kind(ptr %arr, i64 %static_kind, i64 %val)\n"
            << "  call void @_dorothy_array_retain_elem(i64 %kind, i64 %val)\n"
            << "  %old = load i64, ptr %slot\n"
            << "  store i64 %val, ptr %slot\n"
            << "  call void @_dorothy_array_release_elem(i64 %cur, i64 %old)\n"
            << "  ret void\n"
            << "}\n\n";

    // Removes the first element equal to %val and releases the array's
    // reference to it. Strings are compared by their contents; null is only
    // equal to null, and a number only to itself.
    ctx.out << "define i64 @_dorothy_array_remove(ptr %arr, i64 %val, i64 %static_kind) {\n"
            << "entry:\n"
            << "  call void @_dorothy_check_null(ptr %arr)\n"
            << "  %size_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 1\n"
            << "  %size = load i64, ptr %size_ptr\n"
            << "  %kind_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 4\n"
            << "  %kind = load i64, ptr %kind_ptr\n"
            << "  %strings = icmp eq i64 %kind, " << kElemString << "\n"
            << "  %given = icmp ne i64 %val, 0\n"
            << "  %text = icmp ne i64 %static_kind, " << kElemNumber << "\n"
            << "  %maybe_text = and i1 %given, %text\n"
            << "  %by_text = and i1 %strings, %maybe_text\n"
            << "  br label %loop_cond\n"
            << "loop_cond:\n"
            << "  %i = phi i64 [ 0, %entry ], [ %next_i, %loop_step ]\n"
            << "  %has_more = icmp slt i64 %i, %size\n"
            << "  br i1 %has_more, label %loop_body, label %not_found\n"
            << "loop_body:\n"
            << "  %data_ptr = getelementptr %struct._dorothy_array, ptr %arr, i32 0, i32 0\n"
            << "  %buf = load ptr, ptr %data_ptr\n"
            << "  %slot = getelementptr i64, ptr %buf, i64 %i\n"
            << "  %cur_val = load i64, ptr %slot\n"
            << "  %match = icmp eq i64 %cur_val, %val\n"
            << "  br i1 %match, label %found, label %differ\n"
            << "differ:\n"
            << "  %present = icmp ne i64 %cur_val, 0\n"
            << "  %texts = and i1 %by_text, %present\n"
            << "  br i1 %texts, label %compare, label %loop_step\n"
            << "compare:\n"
            << "  %cur_text = inttoptr i64 %cur_val to ptr\n"
            << "  %val_text = inttoptr i64 %val to ptr\n"
            << "  %diff = call i32 @_dorothy_str_cmp(ptr %cur_text, ptr %val_text)\n"
            << "  %equal = icmp eq i32 %diff, 0\n"
            << "  br i1 %equal, label %found, label %loop_step\n"
            << "loop_step:\n"
            << "  %next_i = add i64 %i, 1\n"
            << "  br label %loop_cond\n"
            << "found:\n"
            << "  %shift_start = add i64 %i, 1\n"
            << "  br label %shift_cond\n"
            << "shift_cond:\n"
            << "  %si = phi i64 [ %shift_start, %found ], [ %next_si, %shift_body ]\n"
            << "  %shift_more = icmp slt i64 %si, %size\n"
            << "  br i1 %shift_more, label %shift_body, label %done_shift\n"
            << "shift_body:\n"
            << "  %src_slot = getelementptr i64, ptr %buf, i64 %si\n"
            << "  %elem = load i64, ptr %src_slot\n"
            << "  %prev_si = sub i64 %si, 1\n"
            << "  %dst_slot = getelementptr i64, ptr %buf, i64 %prev_si\n"
            << "  store i64 %elem, ptr %dst_slot\n"
            << "  %next_si = add i64 %si, 1\n"
            << "  br label %shift_cond\n"
            << "done_shift:\n"
            << "  %new_size = sub i64 %size, 1\n"
            << "  store i64 %new_size, ptr %size_ptr\n"
            << "  call void @_dorothy_array_release_elem(i64 %kind, i64 %cur_val)\n"
            << "  ret i64 1\n"
            << "not_found:\n"
            << "  ret i64 0\n"
            << "}\n\n";
}

// Strip ANSI escape codes from a string.
static string strip_ansi(const string& s) {
    string out;
    bool esc = false;
    for (char c : s) {
        if (c == '\033') { esc = true; continue; }
        if (esc) { if (c == 'm') esc = false; continue; }
        out += c;
    }
    return out;
}

static const char* const kLongSizeProbe = "_dorothy_sizeof_long";
static const char* const kLongDoubleProbe = "_dorothy_long_double_digits";

static bool is_real_llvm_type(const string& type) {
    return type == "float" || type == "double" || type == "x86_fp80" || type == "fp128" || type == "ppc_fp128";
}

// The LLVM type of a `long double` whose mantissa has this many bits.
static string long_double_type(int digits) {
    return digits == 64 ? "x86_fp80" : digits == 113 ? "fp128" : digits == 106 ? "ppc_fp128" : "double";
}

struct CHeader {
    std::map<string, CImportedFunc> funcs; // the public ones
    bool complete = false;                 // clang could read all of it
};

// Run `clang -Xclang -ast-dump -fsyntax-only` on a C header. The header is read for
// `target_triple`, or for clang's default target (the host) when it is empty.
static CHeader parse_c_header(const string& header_path, const string& target_triple) {
    CHeader header;
    auto& result = header.funcs;
    CTypeMap target_types;

    // Write a small C file that includes the header. The name is unique so
    // that several compilers can run at the same time.
#ifdef _WIN32
    const char* tmp_dir = getenv("TEMP");
    if (!tmp_dir) tmp_dir = getenv("TMP");
    if (!tmp_dir) tmp_dir = ".";
    string tmp_c_path = string(tmp_dir) + "\\_dorothy_hdr_import_" + to_string(_getpid()) + ".c";
    const char* tmp_c = tmp_c_path.c_str();
    const char* null_dev = "NUL";
    {
        FILE* f = fopen(tmp_c, "w");
        if (!f) return header;
#else
    char tmp_c[] = "/tmp/_dorothy_hdr_import_XXXXXX.c";
    const char* null_dev = "/dev/null";
    {
        int fd = mkstemps(tmp_c, 2);
        if (fd < 0) return header;
        FILE* f = fdopen(fd, "w");
        if (!f) { close(fd); remove(tmp_c); return header; }
#endif
        // Dumped as 'char[4]' or 'char[8]': the size of long on the target.
        fprintf(f, "typedef char %s[sizeof(long)];\n", kLongSizeProbe);
        fprintf(f, "typedef char %s[__LDBL_MANT_DIG__];\n", kLongDoubleProbe);
        if (header_path.rfind("./", 0) == 0 || header_path.rfind("../", 0) == 0 || header_path[0] == '/')
            fprintf(f, "#include \"%s\"\n", header_path.c_str());
        else if (header_path.rfind("GL/", 0) == 0)
            // macOS keeps the OpenGL headers in a framework: <OpenGL/gl.h>. The
            // preprocessor decides, so this follows the output target.
            fprintf(f,
                    "#if defined(__APPLE__) && __has_include(<OpenGL/%s>)\n"
                    "#include <OpenGL/%s>\n"
                    "#else\n"
                    "#include <%s>\n"
                    "#endif\n",
                    header_path.c_str() + 3, header_path.c_str() + 3, header_path.c_str());
        else
            fprintf(f, "#include <%s>\n", header_path.c_str());
        fclose(f);
    }

    string cmd = "clang -Xclang -ast-dump -fsyntax-only -I. -I./include";
    if (!target_triple.empty()) cmd += " --target=" + target_triple;
    // For an explicit target the headers of its own sysroot come first: these
    // directories may hold the C library of the host.
    const char* dir_flag = target_triple.empty() ? " -I" : " -idirafter ";
    for (const char* dir : {"/opt/homebrew/include", "/opt/homebrew/include/SDL2", "/usr/local/include",
                            "/usr/local/include/SDL2", "/usr/include"})
        cmd += string(dir_flag) + dir;
    cmd += " \"" + string(tmp_c) + "\" 2>" + null_dev;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) { remove(tmp_c); return header; }

    char buf[8192];
    while (fgets(buf, sizeof(buf), pipe)) {
        string line = strip_ansi(string(buf));

        // Typedefs count at file scope only; they precede their uses.
        bool is_typedef = line.rfind("|-TypedefDecl", 0) == 0 || line.rfind("`-TypedefDecl", 0) == 0;
        size_t fd_pos = is_typedef ? 2 : line.find("FunctionDecl");
        if (fd_pos == string::npos) continue;

        // Find the type string in single quotes: 'int (const char *, ...)'
        size_t q1 = line.find('\'', fd_pos);
        if (q1 == string::npos) continue;
        size_t q2 = line.find('\'', q1 + 1);
        if (q2 == string::npos) continue;
        string type_str = line.substr(q1 + 1, q2 - q1 - 1);

        // Extract the declared name: last word before the opening quote
        string before_quote = line.substr(fd_pos, q1 - fd_pos);
        size_t name_end = before_quote.find_last_not_of(" \t");
        if (name_end == string::npos) continue;
        size_t name_start = before_quote.find_last_of(" \t", name_end);
        if (name_start == string::npos) continue;
        string func_name = before_quote.substr(name_start + 1, name_end - name_start);

        if (is_typedef) {
            if (func_name == kLongSizeProbe) {
                size_t bracket = type_str.find('[');
                if (bracket != string::npos)
                    target_types.llvm["long"] = "i" + to_string(8 * atoi(type_str.c_str() + bracket + 1));
            } else if (func_name == kLongDoubleProbe) {
                size_t bracket = type_str.find('[');
                if (bracket != string::npos)
                    target_types.llvm["long double"] = long_double_type(atoi(type_str.c_str() + bracket + 1));
            } else {
                target_types.llvm[func_name] = c_type_to_llvm(type_str, target_types);
                if (is_unsigned_c_type(type_str, target_types)) target_types.unsigned_typedefs.insert(func_name);
            }
            continue;
        }

        // A declaration with an error has types that clang made up
        if (before_quote.find(" invalid ") != string::npos) continue;
        // Skip internal/compiler-private names
        if (func_name.empty() || func_name[0] == '_') continue;
        // Must look like a C identifier
        bool valid = true;
        for (char c : func_name)
            if (!isalnum(c) && c != '_') { valid = false; break; }
        if (!valid) continue;

        // Only add the first (most general) declaration for each name
        if (result.count(func_name)) continue;

        CImportedFunc info;
        auto parsed_sig = parse_c_func_type(type_str, target_types, info.texts);
        info.ret_type = parsed_sig.first;
        info.ret_unsigned = info.ret_type != "ptr" && is_unsigned_c_type(type_str.substr(0, type_str.find('(')), target_types);
        info.is_variadic = false;
        for (const auto& p : parsed_sig.second) {
            if (p == "...") info.is_variadic = true;
            else            info.param_types.push_back(p);
        }
        result[func_name] = info;
    }

    int status = pclose(pipe);
    remove(tmp_c);
    if (status != 0 && !target_triple.empty())
        std::cerr << "warning: clang could not read all of '" << header_path << "' for target "
                  << target_triple << "; are the C headers of that target installed?" << std::endl;
    header.complete = status == 0;
    return header;
}

// The checks and the code generator may both need a header.
static const CHeader& c_header(const string& header_path, const string& target_triple) {
    static std::map<std::pair<string, string>, CHeader> headers;
    auto key = std::make_pair(header_path, target_triple);
    auto it = headers.find(key);
    if (it == headers.end()) it = headers.emplace(key, parse_c_header(header_path, target_triple)).first;
    return it->second;
}

static const std::map<string, CImportedFunc>& c_header_funcs(const string& header_path, const string& target_triple) {
    return c_header(header_path, target_triple).funcs;
}

static string g_c_target;
void set_c_target(const string& target_triple) { g_c_target = target_triple; }

const CImportedFunc* c_function(const vector<string>& header_paths, const string& name) {
    auto runtime = runtime_c_functions().find(name);
    if (runtime != runtime_c_functions().end()) return &runtime->second;
    for (auto& path : header_paths) {
        const auto& funcs = c_header_funcs(path, g_c_target);
        auto it = funcs.find(name);
        if (it != funcs.end()) return &it->second;
    }
    return nullptr;
}

bool c_headers_are_known(const vector<string>& header_paths) {
    for (auto& path : header_paths)
        if (!c_header(path, g_c_target).complete) return false;
    return true;
}

CResult c_function_result(const vector<string>& header_paths, const string& name) {
    static const std::set<string> addresses = {"malloc", "realloc", "strcpy", "strcat"};
    if (is_runtime_c_function(name)) return addresses.count(name) ? CResult::ADDRESS : CResult::OTHER;
    for (auto& path : header_paths) {
        const auto& funcs = c_header_funcs(path, g_c_target);
        auto it = funcs.find(name);
        if (it == funcs.end()) continue;
        const string& type = it->second.ret_type;
        return is_real_llvm_type(type) ? CResult::REAL : type == "ptr" ? CResult::ADDRESS : CResult::OTHER;
    }
    return CResult::UNKNOWN;
}

void print_c_functions(const string& header_path, const string& target_triple, std::ostream& out) {
    for (auto& entry : c_header_funcs(header_path, target_triple)) {
        const CImportedFunc& func = entry.second;
        out << entry.first << (func.ret_unsigned ? " unsigned " : " ") << func.ret_type;
        for (auto& type : func.param_types) out << " " << type;
        out << (func.is_variadic ? " ...\n" : "\n");
    }
}

static void hold_argument(LLVMGenCtx&, const vector<Expression*>&, size_t, const string&);
static string llvm_promote_to_double(LLVMGenCtx&, const string&, VarType);
static string indexed_variable(const Expression*);

// Convert a number in canonical form to the type of a C parameter.
static string emit_c_number(LLVMGenCtx& ctx, string val, VarType canonical, const string& type) {
    if (is_real_llvm_type(type)) {
        val = llvm_promote_to_double(ctx, val, canonical);
        if (type == "double") return val;
        string r = ctx.fresh("arg." + type);
        ctx.out << "  " << r << (type == "float" ? " = fptrunc" : " = fpext") << " double " << val << " to " << type << "\n";
        return r;
    }
    if (type == "i1") { // any number that is not 0 is true
        string r = ctx.fresh("arg.i1");
        if (canonical == VarType::DOUBLE) ctx.out << "  " << r << " = fcmp une double " << val << ", 0.0\n";
        else ctx.out << "  " << r << " = icmp ne i64 " << val << ", 0\n";
        return r;
    }
    if (canonical == VarType::DOUBLE) {
        string integer = ctx.fresh("arg.integer");
        ctx.out << "  " << integer << " = fptosi double " << val << " to i64\n";
        val = integer;
    }
    if (type == "i64") return val;
    string r = ctx.fresh("arg." + type);
    ctx.out << "  " << r << " = trunc i64 " << val << " to " << type << "\n";
    return r;
}

// Emit a call to a C-imported function using the raw Expression objects.
// Applies C default argument promotions for variadic arguments.
// Returns the result in canonical form: a double, an i64, or "0" for void.
static string emitCImportedCall(LLVMGenCtx& ctx, const string& id,
                                const CImportedFunc& info,
                                const vector<Expression*>& args,
                                const string& location) {
    auto fail = [&](const string& message) {
        throw CompileError(((location.empty() ? "" : location + ": ") + message).c_str());
    };
    // A header can leave out the parameters, as in `int f();`.
    size_t known = info.param_types.size();
    if (known && (args.size() < known || (args.size() > known && !info.is_variadic)))
        fail("the C function '" + id + "' takes " + (info.is_variadic ? "at least " : "") + to_string(known) +
             (known == 1 ? " argument, not " : " arguments, not ") + to_string(args.size()));
    vector<std::pair<string, string>> final_args;

    for (int i = 0; i < (int)args.size(); i++) {
        string val = args[i]->llvm_rval(ctx);      // canonical form (i64 or double)
        hold_argument(ctx, args, i, val);
        VarType canonical = args[i]->llvm_etype(ctx);

        if (i < (int)info.param_types.size()) {
            // Known parameter: convert to the declared C type
            const string& ptype = info.param_types[i];
            if (ptype == "ptr") {
                if (canonical == VarType::DOUBLE)
                    fail("argument " + to_string(i + 1) + " of the C function '" + id + "' is an address, not a real number");
                // Prefer the raw alloca ptr for array variables (better provenance)
                const string varname = indexed_variable(args[i]);
                auto it = ctx.array_data_ptrs.find(varname);
                if (it != ctx.array_data_ptrs.end()) {
                    final_args.push_back({"ptr", it->second});
                } else {
                    string r = ctx.fresh("arg.ptr");
                    ctx.out << "  " << r << " = inttoptr i64 " << val << " to ptr\n";
                    final_args.push_back({"ptr", r});
                }
            } else {
                if (canonical == VarType::STRING && is_real_llvm_type(ptype))
                    fail("argument " + to_string(i + 1) + " of the C function '" + id + "' is a real number, not a string");
                final_args.push_back({ptype, emit_c_number(ctx, val, canonical, ptype)});
            }
        } else {
            // Variadic argument: apply C default argument promotions.
            //   float  → double (already double in canonical form)
            //   char/int/short → int (i32)
            //   long   → i64
            //   address-of (&var) → ptr (use raw alloca when available)
            if (canonical == VarType::DOUBLE) {
                final_args.push_back({"double", val});
            } else {
                // Check if this is an address-of expression pointing to an array
                // or a scalar variable: prefer passing as ptr for better provenance
                auto* addr_expr = dynamic_cast<Address*>(args[i]);
                if (addr_expr) {
                    // &expr: pass as ptr using llvm_lval for provenance safety
                    string ptr_reg = addr_expr->llvm_ptr(ctx);
                    if (!ptr_reg.empty()) {
                        final_args.push_back({"ptr", ptr_reg});
                    } else {
                        // Fallback: inttoptr (loses provenance)
                        string r = ctx.fresh("va.ptr");
                        ctx.out << "  " << r << " = inttoptr i64 " << val << " to ptr\n";
                        final_args.push_back({"ptr", r});
                    }
                } else {
                    VarType declared = args[i]->llvm_declared_type(ctx);
                    if (declared == VarType::LONG) {
                        final_args.push_back({"i64", val});
                    } else if (declared == VarType::INT || declared == VarType::CHAR) {
                        string r = ctx.fresh("va.i32");
                        ctx.out << "  " << r << " = trunc i64 " << val << " to i32\n";
                        final_args.push_back({"i32", r});
                    } else { // an address, such as null
                        string r = ctx.fresh("va.ptr");
                        ctx.out << "  " << r << " = inttoptr i64 " << val << " to ptr\n";
                        final_args.push_back({"ptr", r});
                    }
                }
            }
        }
    }

    const string& ret = info.ret_type;
    string tmp = (ret != "void") ? ctx.fresh("call.c") : "";

    // Build the explicit function type annotation required for correct AArch64 ABI.
    // Without it, variadic calls misbehave on macOS ARM64.
    string fn_type = ret + " (";
    for (int i = 0; i < (int)info.param_types.size(); i++) {
        if (i > 0) fn_type += ", ";
        fn_type += info.param_types[i];
    }
    if (info.is_variadic) {
        if (!info.param_types.empty()) fn_type += ", ";
        fn_type += "...";
    }
    fn_type += ")";

    ctx.out << "  ";
    if (ret != "void") ctx.out << tmp << " = ";
    ctx.out << "call " << fn_type << " @" << id << "(";
    for (int i = 0; i < (int)final_args.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << final_args[i].first << " " << final_args[i].second;
    }
    ctx.out << ")\n";

    if (ret == "void")   return "0";
    if (ret == "i1") {
        string r = ctx.fresh("zext");
        ctx.out << "  " << r << " = zext i1 " << tmp << " to i64\n";
        return r;
    }
    if (ret == "i8" || ret == "i16" || ret == "i32") {
        string op = info.ret_unsigned ? "zext" : "sext", r = ctx.fresh(op);
        ctx.out << "  " << r << " = " << op << " " << ret << " " << tmp << " to i64\n";
        return r;
    }
    if (ret == "ptr") {
        string r = ctx.fresh("ptrtoint");
        ctx.out << "  " << r << " = ptrtoint ptr " << tmp << " to i64\n";
        return r;
    }
    if (is_real_llvm_type(ret) && ret != "double") {
        string r = ctx.fresh("result");
        ctx.out << "  " << r << (ret == "float" ? " = fpext " : " = fptrunc ") << ret << " " << tmp << " to double\n";
        return r;
    }
    return tmp;  // i64 or double
}

static std::vector<std::pair<string, string>>
prepareCallArgs(LLVMGenCtx&, const string&, const vector<Expression*>&);

static string resolve_struct_var(LLVMGenCtx&, const string&);

// ===== Nested-struct helpers =====

struct LeafField { string path; VarType type; };

// Recursively enumerate all primitive leaf fields of a struct with dotted paths.
static vector<LeafField> get_leaf_fields(const string& struct_name, const string& prefix = "") {
    vector<LeafField> result;
    const auto& sdef = g_struct_defs[struct_name];
    for (auto& field : sdef.fields) {
        string full = prefix.empty() ? field.name : prefix + "." + field.name;
        if (field.type == VarType::STRUCT) {
            for (auto& sub : get_leaf_fields(field.struct_name, full))
                result.push_back(sub);
        } else {
            result.push_back({full, field.type});
        }
    }
    return result;
}

static string struct_storage_type(const string &name) {
    string result = "{ ";
    auto leaves = get_leaf_fields(name);
    for (size_t i = 0; i < leaves.size(); ++i) {
        if (i) result += ", ";
        result += llvm_type_str(leaves[i].type);
    }
    return result + " }";
}

// Resolve the VarType at a dotted path within a struct hierarchy.
static VarType resolve_path_field_type(const string& struct_name, const string& path) {
    size_t dot = path.find('.');
    const auto& sdef = g_struct_defs[struct_name];
    if (dot == string::npos) {
        int idx = sdef.fieldIndex(path);
        if (idx < 0) throw CompileError(("no field '" + path + "' in " + struct_name).c_str());
        return sdef.fields[idx].type;
    }
    string head = path.substr(0, dot);
    string tail = path.substr(dot + 1);
    int idx = sdef.fieldIndex(head);
    if (idx < 0) throw CompileError(("no field '" + head + "' in " + struct_name).c_str());
    if (sdef.fields[idx].type != VarType::STRUCT)
        throw CompileError(("field '" + head + "' is not a struct").c_str());
    return resolve_path_field_type(sdef.fields[idx].struct_name, tail);
}

// Resolve the struct_name at a dotted path (for non-leaf struct fields).
static string resolve_path_struct_name(const string& struct_name, const string& path) {
    size_t dot = path.find('.');
    const auto& sdef = g_struct_defs[struct_name];
    string head = (dot == string::npos) ? path : path.substr(0, dot);
    string tail = (dot == string::npos) ? "" : path.substr(dot + 1);
    int idx = sdef.fieldIndex(head);
    if (idx < 0) throw CompileError(("no field '" + head + "' in " + struct_name).c_str());
    if (sdef.fields[idx].type != VarType::STRUCT)
        throw CompileError(("field '" + head + "' is not a struct type").c_str());
    if (tail.empty()) return sdef.fields[idx].struct_name;
    return resolve_path_struct_name(sdef.fields[idx].struct_name, tail);
}

// Emits a function body with every alloca placed at the top of the entry block.
// An alloca inside a loop body would otherwise grow the stack on each iteration
// (LLVM only frees allocas when the function returns). Construct it right after
// writing "entry:"; finish() writes the allocas followed by the body. If code
// generation throws, the destructor restores the original output stream.
class FunctionBodyBuffer {
    LLVMGenCtx& _ctx;
    std::ostringstream _body;
    std::ostringstream _allocas;
    std::streambuf* _saved_buf;
    std::ostringstream* _saved_allocas;
    bool _restored = false;

    void restore() {
        if (_restored) return;
        _ctx.out.rdbuf(_saved_buf);
        _ctx.alloca_out = _saved_allocas;
        _restored = true;
    }

public:
    explicit FunctionBodyBuffer(LLVMGenCtx& ctx)
        : _ctx(ctx), _saved_buf(ctx.out.rdbuf(_body.rdbuf())), _saved_allocas(ctx.alloca_out) {
        _ctx.alloca_out = &_allocas;
    }
    ~FunctionBodyBuffer() { restore(); }

    void finish() {
        restore();
        _ctx.out << _allocas.str() << _body.str();
    }
};

// Variable tables are keyed by name, so a new declaration of a name must drop
// whatever an earlier variable of another type used.
static void forget_binding(LLVMGenCtx& ctx, const string& id) {
    ctx.vars.erase(id); ctx.var_types.erase(id); ctx.const_vars.erase(id);
    ctx.struct_field_ptrs.erase(id); ctx.struct_var_types.erase(id); ctx.struct_subfield_types.erase(id);
    ctx.class_var_types.erase(id); ctx.class_var_nullable.erase(id);
    ctx.array_var_typeinfo.erase(id);
    ctx.array_elem_types.erase(id);
    ctx.array_data_ptrs.erase(id);
    ctx.array_lengths.erase(id);
}

// Move what the variable tables know about `from` to the name `to`.
static void rename_binding(LLVMGenCtx& ctx, const string& from, const string& to) {
    forget_binding(ctx, to);
    auto rename = [&](auto& table) {
        auto it = table.find(from);
        if (it != table.end()) table[to] = it->second;
    };
    rename(ctx.vars); rename(ctx.var_types);
    rename(ctx.struct_field_ptrs); rename(ctx.struct_var_types); rename(ctx.struct_subfield_types);
    rename(ctx.class_var_types); rename(ctx.class_var_nullable);
    rename(ctx.array_var_typeinfo); rename(ctx.array_elem_types);
    rename(ctx.array_data_ptrs); rename(ctx.array_lengths);
    if (ctx.const_vars.count(from)) ctx.const_vars.insert(to);
    forget_binding(ctx, from);
}

// Declare a variable and give it its initial value. In `let x = x;`, the value still
// uses the variable that the new one hides, so `initialize` gets another name for the new one.
template <typename Declare, typename Initialize>
static void declare_initialized(LLVMGenCtx& ctx, const string& id, Declare declare, Initialize initialize) {
    const string outer = "$outer:" + id, added = "$new:" + id;
    rename_binding(ctx, id, outer);
    declare();
    rename_binding(ctx, id, added);
    rename_binding(ctx, outer, id);
    initialize(added);
    rename_binding(ctx, added, id);
}

static void clear_array_vars(LLVMGenCtx& ctx) {
    ctx.array_var_typeinfo.clear();
    ctx.array_elem_types.clear();
    ctx.array_data_ptrs.clear();
    ctx.array_lengths.clear();
}

// Allocate all leaf allocas for a struct variable (recursive).
static void alloc_struct_fields(LLVMGenCtx& ctx, const string& var_id,
                                 const string& struct_name, const string& prefix) {
    const auto& sdef = g_struct_defs[struct_name];
    for (auto& field : sdef.fields) {
        string full = prefix.empty() ? field.name : prefix + "." + field.name;
        if (field.type == VarType::STRUCT) {
            ctx.struct_subfield_types[var_id][full] = field.struct_name;
            alloc_struct_fields(ctx, var_id, field.struct_name, full);
        } else {
            int n = ctx.counter++;
            string tstr = llvm_type_str(field.type);
            string ptr = "%" + var_id + "." + full + ".addr." + to_string(n);
            ctx.allocas() << "  " << ptr << " = alloca " << tstr << "\n";
            ctx.struct_field_ptrs[var_id][full] = ptr;
        }
    }
}

// Convert a value in canonical form to the declared target LLVM type.
static string llvm_coerce(LLVMGenCtx& ctx, const string& val,
                          VarType from_canonical, VarType to_declared) {
    if (to_declared == VarType::POINTER) {
        if (from_canonical == VarType::DOUBLE) throw CompileError("a real number cannot be used as a pointer");
        string ptr = ctx.fresh("pointer");
        ctx.out << "  " << ptr << " = inttoptr i64 " << val << " to ptr\n";
        return ptr;
    }
    if (from_canonical == VarType::DOUBLE && !is_float_type(to_declared)) {
        // double → integer. One that is too large for a small type wraps around,
        // like a `long`; fptosi to that type would give an undefined value.
        string conv = ctx.fresh("conv");
        ctx.out << "  " << conv << " = fptosi double " << val << " to i64\n";
        return llvm_coerce(ctx, conv, VarType::LONG, to_declared);
    }
    if (from_canonical == VarType::LONG && is_float_type(to_declared)) {
        // integer → float/double
        string conv = ctx.fresh("conv");
        ctx.out << "  " << conv << " = sitofp i64 " << val
                << " to " << llvm_type_str(to_declared) << "\n";
        return conv;
    }
    if (from_canonical == VarType::DOUBLE && to_declared == VarType::FLOAT) {
        // double → float
        string conv = ctx.fresh("conv");
        ctx.out << "  " << conv << " = fptrunc double " << val << " to float\n";
        return conv;
    }
    if (from_canonical == VarType::LONG && to_declared == VarType::INT) {
        string conv = ctx.fresh("conv");
        ctx.out << "  " << conv << " = trunc i64 " << val << " to i32\n";
        return conv;
    }
    if (from_canonical == VarType::LONG && to_declared == VarType::CHAR) {
        string conv = ctx.fresh("conv");
        ctx.out << "  " << conv << " = trunc i64 " << val << " to i8\n";
        return conv;
    }
    return val;
}

// Ensure a value is in its canonical form (i64 for ints, double for floats).
static string llvm_to_canonical(LLVMGenCtx& ctx, const string& val,
                                VarType declared) {
    if (declared == VarType::CLASS || declared == VarType::STRING || declared == VarType::ARRAY || declared == VarType::POINTER) {
        string r = ctx.fresh("reference.i64");
        ctx.out << "  " << r << " = ptrtoint ptr " << val << " to i64\n";
        return r;
    }
    if (declared == VarType::CHAR) {
        string r = ctx.fresh("sext");
        ctx.out << "  " << r << " = sext i8 " << val << " to i64\n";
        return r;
    }
    if (declared == VarType::INT) {
        string r = ctx.fresh("sext");
        ctx.out << "  " << r << " = sext i32 " << val << " to i64\n";
        return r;
    }
    if (declared == VarType::FLOAT) {
        string r = ctx.fresh("fpext");
        ctx.out << "  " << r << " = fpext float " << val << " to double\n";
        return r;
    }
    return val;
}

// Promote a canonical value to double if needed (for mixed int+float arithmetic).
static string llvm_promote_to_double(LLVMGenCtx& ctx, const string& val,
                                     VarType canonical) {
    if (canonical == VarType::LONG) {
        string r = ctx.fresh("sitofp");
        ctx.out << "  " << r << " = sitofp i64 " << val << " to double\n";
        return r;
    }
    return val;
}

static void own_class_temporary(LLVMGenCtx &, Expression *, const string &);

// An i1 that tells whether a condition is not zero.
static string emit_truth(LLVMGenCtx& ctx, Expression* operand) {
    string value = operand->llvm_rval(ctx);
    own_class_temporary(ctx, operand, value);
    string truth = ctx.fresh("truth");
    if (operand->llvm_etype(ctx) == VarType::DOUBLE)
        ctx.out << "  " << truth << " = fcmp une double " << value << ", 0.0\n";
    else
        ctx.out << "  " << truth << " = icmp ne i64 " << value << ", 0\n";
    return truth;
}

// ===== Scope & ARC helper implementations =====

// Retain/release a reference held in a `ptr` register, by the kind of
// reference (STRING, CLASS or ARRAY). Other types are not owned.
static void emit_ref_retain(LLVMGenCtx &ctx, VarType type, const string &ptr) {
    switch (type) {
        case VarType::STRING: ctx.out << "  call void @_dorothy_str_retain(ptr " << ptr << ")\n"; break;
        case VarType::CLASS:  ctx.out << "  call void @_dorothy_retain(ptr " << ptr << ")\n"; break;
        case VarType::ARRAY:  ctx.out << "  call void @_dorothy_array_retain(ptr " << ptr << ")\n"; break;
        default: break;
    }
}

static void emit_ref_release(LLVMGenCtx &ctx, VarType type, const string &ptr) {
    switch (type) {
        case VarType::STRING: ctx.out << "  call void @_dorothy_str_release(ptr " << ptr << ")\n"; break;
        case VarType::CLASS:  ctx.out << "  call void @_dorothy_release(ptr " << ptr << ")\n"; break;
        case VarType::ARRAY:  ctx.out << "  call void @_dorothy_array_release(ptr " << ptr << ")\n"; break;
        default: break;
    }
}

// Same, for a value in canonical (i64) form.
static void emit_ref_retain_i64(LLVMGenCtx &ctx, VarType type, const string &value) {
    if (!is_owned_ref_type(type)) return;
    string ptr = ctx.fresh("ref.retain");
    ctx.out << "  " << ptr << " = inttoptr i64 " << value << " to ptr\n";
    emit_ref_retain(ctx, type, ptr);
}

static void emit_ref_release_i64(LLVMGenCtx &ctx, VarType type, const string &value) {
    if (!is_owned_ref_type(type)) return;
    string ptr = ctx.fresh("ref.release");
    ctx.out << "  " << ptr << " = inttoptr i64 " << value << " to ptr\n";
    emit_ref_release(ctx, type, ptr);
}

void LLVMGenCtx::emit_release_scope(const LLVMGenCtx::Scope& scope) {
    for (auto it = scope.owned.rbegin(); it != scope.owned.rend(); ++it) {
        string loaded = fresh(it->type == VarType::STRING ? "rel.str" : "rel.var");
        out << "  " << loaded << " = load ptr, ptr " << it->addr << "\n";
        emit_ref_release(*this, it->type, loaded);
    }
}

void LLVMGenCtx::pop_scope() {
    if (!scopes.empty()) {
        emit_release_scope(scopes.back());
        scopes.pop_back();
    }
}

// The first `kept` scopes are not released.
void LLVMGenCtx::emit_release_all_scopes(size_t kept) {
    for (size_t i = scopes.size(); i-- > kept;) emit_release_scope(scopes[i]);
}

// ===== Class resolution helpers =====

static TypeInfo method_return_type(const MethodInfo *method) {
    TypeInfo result = method->ret_type_info;
    result.base_type = method->ret_type;
    result.type_name = method->ret_type == VarType::ARRAY ? "Array" : method->ret_type_name;
    result.is_nullable = method->is_ret_nullable;
    return result;
}

// Resolve the complete receiver expression, including mixed struct/class paths.
// Looking up only getVarName() loses the type of every nested field.
static TypeInfo resolve_expr_type(LLVMGenCtx &ctx, const Expression *expr) {
    auto make_type = [](VarType type, const string &name = "") {
        return TypeInfo{type, name, false, {}};
    };
    if (!expr) return make_type(VarType::LONG);
    if (dynamic_cast<const ThisExpr *>(expr)) {
        if (!ctx.this_class.empty()) return make_type(VarType::CLASS, ctx.this_class);
        string root = ctx.this_var.empty() ? "$this" : ctx.this_var;
        auto it = ctx.struct_var_types.find(root);
        if (it != ctx.struct_var_types.end()) return make_type(VarType::STRUCT, it->second);
    }
    if (auto variable = dynamic_cast<const Variable *>(expr)) {
        const string &name = variable->getVarName();
        if (ctx.class_var_types.count(name)) return make_type(VarType::CLASS, ctx.class_var_types.at(name));
        if (ctx.struct_var_types.count(name)) return make_type(VarType::STRUCT, ctx.struct_var_types.at(name));
        if (ctx.array_var_typeinfo.count(name)) return ctx.array_var_typeinfo.at(name);
        auto it = ctx.var_types.find(name);
        if (it != ctx.var_types.end()) return make_type(it->second);
    }
    if (auto member = dynamic_cast<const MemberAccess *>(expr)) {
        auto object = resolve_expr_type(ctx, member->getObject());
        if (object.base_type == VarType::ARRAY &&
            (member->getMember() == "length" || member->getMember() == "size"))
            return make_type(VarType::LONG);
        const vector<FieldInfo> *fields = nullptr;
        if (object.base_type == VarType::CLASS && g_class_defs.count(object.type_name))
            fields = &g_class_defs.at(object.type_name).fields;
        if (object.base_type == VarType::STRUCT && g_struct_defs.count(object.type_name))
            fields = &g_struct_defs.at(object.type_name).fields;
        if (fields) {
            for (const auto &field : *fields) {
                if (field.name != member->getMember()) continue;
                auto result = field.type_info;
                result.base_type = field.type;
                if (result.type_name.empty()) result.type_name = field.struct_name;
                result.is_nullable = field.is_nullable;
                return result;
            }
            throw CompileError(("no field '" + member->getMember() + "' in " + object.type_name).c_str());
        }
        throw CompileError(("cannot access field '" + member->getMember() + "' on a primitive receiver").c_str());
    }
    if (auto assign = dynamic_cast<const Assign *>(expr)) return resolve_expr_type(ctx, assign->getLeftSide());
    if (auto access = dynamic_cast<const Access *>(expr)) return access->getPointee();
    if (auto index = dynamic_cast<const ArrayIndex *>(expr)) {
        if (index->getPointee()) return *index->getPointee();
        auto array = resolve_expr_type(ctx, index->getPointer());
        if (array.base_type == VarType::ARRAY) return array.get_element_type();
    }
    if (auto call = dynamic_cast<const CallMethodExp *>(expr)) {
        auto receiver = resolve_expr_type(ctx, call->getObject());
        if (receiver.base_type == VarType::STRUCT && g_struct_defs.count(receiver.type_name)) {
            const auto &methods = g_struct_defs.at(receiver.type_name).methods;
            auto method = methods.find(call->getMethodName());
            if (method != methods.end()) return method_return_type(method->second);
        }
        if (receiver.base_type == VarType::CLASS && g_class_defs.count(receiver.type_name)) {
            auto method = g_class_defs.at(receiver.type_name).getMethod(call->getMethodName());
            if (method) return method_return_type(method);
        }
    }
    if (auto call = dynamic_cast<const CallFuncExp *>(expr)) {
        auto it = ctx.func_return_array.find(call->getId());
        if (it != ctx.func_return_array.end()) return it->second;
        auto structure = ctx.func_return_struct.find(call->getId());
        if (structure != ctx.func_return_struct.end()) return make_type(VarType::STRUCT, structure->second);
        auto object = ctx.func_return_class.find(call->getId());
        if (object != ctx.func_return_class.end()) return object->second;
    }
    if (auto init = dynamic_cast<const ClassInit *>(expr)) return make_type(VarType::CLASS, init->getClassName());
    if (auto cast = dynamic_cast<const AsExp *>(expr)) {
        auto result = make_type(VarType::CLASS, cast->getClassName());
        result.is_nullable = true;
        return result;
    }
    if (auto init = dynamic_cast<const StructInit *>(expr)) return make_type(VarType::STRUCT, init->getStructName());
    auto literal = dynamic_cast<const ArrayLiteralExp *>(expr);
    if (literal && literal->getElementType().base_type != VarType::INFERRED) {
        auto result = make_type(VarType::ARRAY, "Array");
        result.generic_args = {literal->getElementType()};
        return result;
    }
    if (dynamic_cast<const StringExp *>(expr)) return make_type(VarType::STRING);
    if (dynamic_cast<const FloatExp *>(expr)) return make_type(VarType::DOUBLE);
    return make_type(VarType::LONG);
}

static string resolve_expr_class_name(LLVMGenCtx &ctx, const Expression *expr) {
    auto type = resolve_expr_type(ctx, expr);
    return type.base_type == VarType::CLASS ? type.type_name : "";
}

// Select the actual flattened leaf addresses of a value receiver. A nested
// struct aliases its owner's storage; it is never copied for a method call.
static void register_struct_subfields(LLVMGenCtx &ctx, const string &root,
                                     const string &name, const string &prefix = "") {
    for (const auto &field : g_struct_defs.at(name).fields) {
        if (field.type != VarType::STRUCT) continue;
        string path = prefix.empty() ? field.name : prefix + "." + field.name;
        ctx.struct_subfield_types[root][path] = field.struct_name;
        register_struct_subfields(ctx, root, field.struct_name, path);
    }
}

static void pin_class_owner(LLVMGenCtx &, Expression *, const string &, vector<string> &);
static void release_class_owners(LLVMGenCtx &, const vector<string> &);
static void hold_across(LLVMGenCtx &, Expression *, const string &, const Expression *);
static string struct_box_type(const string &);

static map<string, string> struct_receiver_fields(LLVMGenCtx &ctx, Expression *expr,
                                                 vector<string> *owners = nullptr) {
    auto receiver = resolve_expr_type(ctx, expr);
    if (receiver.base_type != VarType::STRUCT || !g_struct_defs.count(receiver.type_name))
        throw CompileError("method receiver is not a struct value");
    auto leaves = get_leaf_fields(receiver.type_name);
    map<string, string> result;
    if (dynamic_cast<Variable *>(expr) || dynamic_cast<ThisExpr *>(expr)) {
        string root = expr->getVarName();
        if (dynamic_cast<ThisExpr *>(expr)) root = ctx.this_var.empty() ? "$this" : ctx.this_var;
        auto found = ctx.struct_field_ptrs.find(root);
        if (found == ctx.struct_field_ptrs.end() && !leaves.empty())
            throw CompileError("cannot locate struct receiver storage");
        for (const auto &leaf : leaves) {
            auto field = found->second.find(leaf.path);
            if (field == found->second.end()) throw CompileError("missing struct receiver field storage");
            result[leaf.path] = field->second;
        }
        return result;
    }
    if (auto member = dynamic_cast<MemberAccess *>(expr)) {
        auto parent = resolve_expr_type(ctx, member->getObject());
        if (parent.base_type == VarType::STRUCT) {
            auto parent_fields = struct_receiver_fields(ctx, member->getObject(), owners);
            for (const auto &leaf : leaves) {
                string key = member->getMember() + "." + leaf.path;
                auto field = parent_fields.find(key);
                if (field == parent_fields.end()) throw CompileError("missing nested struct receiver field storage");
                result[leaf.path] = field->second;
            }
            return result;
        }
        if (parent.base_type == VarType::CLASS && g_class_defs.count(parent.type_name)) {
            const auto &definition = g_class_defs.at(parent.type_name);
            int field = definition.fieldIndex(member->getMember());
            string value = member->getObject()->llvm_rval(ctx);
            string object = ctx.fresh("receiver.object");
            ctx.out << "  " << object << " = inttoptr i64 " << value << " to ptr\n";
            ctx.out << "  call void @_dorothy_check_null(ptr " << object << ")\n";
            if (owners) pin_class_owner(ctx, member->getObject(), object, *owners);
            else own_class_temporary(ctx, member->getObject(), value);
            string slot = ctx.fresh("receiver.slot");
            ctx.out << "  " << slot << " = getelementptr %class." << parent.type_name
                    << ", ptr " << object << ", i32 0, i32 " << (field + kClassFieldBase) << "\n";
            string storage = ctx.fresh("receiver.storage");
            ctx.out << "  " << storage << " = load ptr, ptr " << slot << "\n";
            string layout = struct_storage_type(receiver.type_name);
            for (size_t i = 0; i < leaves.size(); ++i) {
                string pointer = ctx.fresh("receiver.field");
                ctx.out << "  " << pointer << " = getelementptr " << layout << ", ptr " << storage
                        << ", i32 0, i32 " << i << "\n";
                result[leaves[i].path] = pointer;
            }
            return result;
        }
    }
    if (auto index = dynamic_cast<ArrayIndex *>(expr)) {
        // The fields of the element itself, inside its box.
        string array = index->getPointer()->llvm_rval(ctx);
        hold_across(ctx, index->getPointer(), array, index->getIndex());
        string pointer = ctx.fresh("elem.array");
        ctx.out << "  " << pointer << " = inttoptr i64 " << array << " to ptr\n";
        string position = index->getIndex()->llvm_rval(ctx);
        string value = ctx.fresh("elem.value");
        ctx.out << "  " << value << " = call i64 @_dorothy_array_get(ptr " << pointer << ", i64 " << position << ")\n";
        string box = ctx.fresh("elem.box");
        ctx.out << "  " << box << " = inttoptr i64 " << value << " to ptr\n";
        if (owners) pin_class_owner(ctx, expr, box, *owners);
        string layout = struct_box_type(receiver.type_name);
        for (size_t i = 0; i < leaves.size(); ++i) {
            string field = ctx.fresh("elem.field");
            ctx.out << "  " << field << " = getelementptr " << layout << ", ptr " << box
                    << ", i32 0, i32 " << (i + kClassFieldBase) << "\n";
            result[leaves[i].path] = field;
        }
        return result;
    }
    throw CompileError("struct method receiver must be a variable, this, a struct field, or an array element");
}

static bool is_class_expr(LLVMGenCtx& ctx, Expression* expr) {
    if (!expr) return false;
    if (expr->llvm_declared_type(ctx) == VarType::CLASS || expr->llvm_etype(ctx) == VarType::CLASS) return true;
    if (!resolve_expr_class_name(ctx, expr).empty()) return true;
    return false;
}

static bool is_class_returning_call(LLVMGenCtx& ctx, Expression* expr) {
    if (!expr) return false;
    if (dynamic_cast<ClassInit*>(expr)) return true;
    if (auto* cfe = dynamic_cast<CallFuncExp*>(expr)) {
        if (ctx.func_return_class.count(cfe->getId())) return true;
    }
    if (auto* cme = dynamic_cast<CallMethodExp*>(expr)) {
        if (cme->llvm_declared_type(ctx) == VarType::CLASS) return true;
        string cname = resolve_expr_class_name(ctx, cme->getObject());
        if (!cname.empty() && g_class_defs.count(cname)) {
            auto* minfo = g_class_defs[cname].getMethod(cme->getMethodName());
            if (minfo && minfo->ret_type == VarType::CLASS) return true;
        }
    }
    return false;
}

// Capture the actual owning instance before argument/RHS evaluation can replace
// an alias to it. Calls returning a class already transfer an owned reference.
static void pin_class_owner(LLVMGenCtx &ctx, Expression *source, const string &object,
                            vector<string> &owners) {
    if (!is_class_returning_call(ctx, source))
        ctx.out << "  call void @_dorothy_retain(ptr " << object << ")\n";
    owners.push_back(object);
}

static void release_class_owners(LLVMGenCtx &ctx, const vector<string> &owners) {
    for (auto it = owners.rbegin(); it != owners.rend(); ++it)
        ctx.out << "  call void @_dorothy_release(ptr " << *it << ")\n";
}

// ===== Reference counting helpers for strings, arrays and structs =====
//
// Ownership rules for runtime strings (see emit_string_runtime) and arrays
// (see emit_array_runtime). Classes follow the same rules, except that a new
// or returned instance hands its +1 reference to the consumer that stores it
// (see is_class_returning_call). One that is only used by the statement, as an
// argument, receiver or operand, belongs to it (see own_class_temporary).
//  - Variables, parameters, class fields and the leaves of struct variables
//    own a reference: a store retains the new value and releases the old
//    one, and the owner releases its value when it goes away (end of scope,
//    destructor). Copying a struct retains each reference leaf.
//  - An array owns the references among its elements (by element kind). A
//    struct element lives in a box of its own (see box_struct), which the
//    array owns like a class instance.
//  - A concatenation, an array literal, or a call to a Dorothy
//    function/method returning `string` or `Array` yields a new reference
//    that belongs to the current statement. It is registered with
//    track_temp and released when the statement ends (flush_ref_temps),
//    after every use of the value.
//  - Every other value is borrowed. When it is used after evaluating something
//    that may release it (see may_release), the statement keeps it alive.
//  - A string or array stored where its type is not tracked (a `long`
//    variable, a `pointer` parameter, an array with no element kind, ...)
//    is retained and never released ("pinned"), so it stays alive however
//    the untracked value is copied afterwards.

// True when the expression's value is a string pointer (possibly null).
static bool is_string_valued(LLVMGenCtx &ctx, Expression *expr) {
    if (!expr || dynamic_cast<NullExp *>(expr)) return false;
    if (dynamic_cast<StringExp *>(expr)) return true;
    if (auto assign = dynamic_cast<Assign *>(expr)) return is_string_valued(ctx, assign->getExpr());
    if (auto call = dynamic_cast<CallFuncExp *>(expr))
        return !called_c_function(ctx, call->getId()) && ctx.func_return_string.count(call->getId());
    try {
        if (dynamic_cast<AddExp *>(expr)) return expr->llvm_etype(ctx) == VarType::STRING;
        if (dynamic_cast<Variable *>(expr) || dynamic_cast<MemberAccess *>(expr) ||
            dynamic_cast<ArrayIndex *>(expr) || dynamic_cast<CallMethodExp *>(expr) ||
            dynamic_cast<Access *>(expr))
            return expr->llvm_declared_type(ctx) == VarType::STRING;
    } catch (const CompileError &) {
    }
    return false;
}

// True when the expression's value is an Array pointer (possibly null).
static bool is_array_valued(LLVMGenCtx &ctx, Expression *expr) {
    if (!expr || dynamic_cast<NullExp *>(expr)) return false;
    if (dynamic_cast<ArrayLiteralExp *>(expr)) return true;
    if (auto assign = dynamic_cast<Assign *>(expr)) return is_array_valued(ctx, assign->getExpr());
    if (auto call = dynamic_cast<CallFuncExp *>(expr))
        return !called_c_function(ctx, call->getId()) && ctx.func_return_array.count(call->getId());
    try {
        if (dynamic_cast<Variable *>(expr) || dynamic_cast<MemberAccess *>(expr) ||
            dynamic_cast<ArrayIndex *>(expr) || dynamic_cast<CallMethodExp *>(expr) ||
            dynamic_cast<Access *>(expr))
            return expr->llvm_declared_type(ctx) == VarType::ARRAY;
    } catch (const CompileError &) {
    }
    return false;
}

// The kind of reference an expression's value is (kElem*).
static int value_ref_kind(LLVMGenCtx &ctx, Expression *expr) {
    if (!expr || dynamic_cast<NullExp *>(expr)) return kElemOther;
    if (is_string_valued(ctx, expr)) return kElemString;
    if (is_array_valued(ctx, expr)) return kElemArray;
    try {
        if (is_class_expr(ctx, expr) || is_class_returning_call(ctx, expr)) return kElemClass;
    } catch (const CompileError &) {
    }
    return kElemOther;
}

// True for an expression whose type does not say what the value is: an element
// of an array whose type is only `Array`.
static bool is_untyped_element(LLVMGenCtx &ctx, Expression *expr) {
    if (auto assign = dynamic_cast<Assign *>(expr)) return is_untyped_element(ctx, assign->getExpr());
    auto index = dynamic_cast<ArrayIndex *>(expr);
    if (!index) return false;
    auto array = resolve_expr_type(ctx, index->getPointer());
    return array.base_type == VarType::ARRAY && array.generic_args.empty();
}

// The kind by which an array stores `expr`: that of a reference or a number, and
// otherwise `kind`, such as for null.
static int stored_kind(LLVMGenCtx &ctx, Expression *expr, int kind) {
    int value_kind = value_ref_kind(ctx, expr);
    if (value_kind != kElemOther) return value_kind;
    if (dynamic_cast<NullExp *>(expr)) return kind;
    try {
        if (is_number(resolve_expr_type(ctx, expr).base_type) && !is_untyped_element(ctx, expr)) return kElemNumber;
    } catch (const CompileError &) {
    }
    return kind;
}

// The element kind of an array expression's static type (kElemOther when it is unknown).
static int array_elem_kind(LLVMGenCtx &ctx, Expression *array) {
    try {
        auto type = resolve_expr_type(ctx, array);
        if (type.base_type == VarType::ARRAY && !type.generic_args.empty()) {
            auto element = type.get_element_type().base_type;
            if (is_number(element) || element == VarType::POINTER) return kElemNumber;
            return elem_kind_of(element);
        }
    } catch (const CompileError &) {
    }
    return kElemOther;
}

// The kind by which `array` stores `expr`. Its static type decides, if it has one for references.
static int stored_kind(LLVMGenCtx &ctx, Expression *array, Expression *expr) {
    int kind = array_elem_kind(ctx, array);
    return is_owned_ref_type(type_of_elem_kind(kind)) ? kind : stored_kind(ctx, expr, kind);
}

static void emit_str_retain(LLVMGenCtx &ctx, const string &ptr) {
    emit_ref_retain(ctx, VarType::STRING, ptr);
}

static void emit_str_retain_i64(LLVMGenCtx &ctx, const string &value) {
    emit_ref_retain_i64(ctx, VarType::STRING, value);
}

// Retain a string or array that is stored in a slot of type `target`, when
// that slot does not track it.
static void pin_if_ref(LLVMGenCtx &ctx, Expression *expr, const string &value, VarType target) {
    if (target != VarType::STRING && is_string_valued(ctx, expr))
        emit_ref_retain_i64(ctx, VarType::STRING, value);
    else if (target != VarType::ARRAY && is_array_valued(ctx, expr))
        emit_ref_retain_i64(ctx, VarType::ARRAY, value);
}

// Register a new reference owned by the current statement.
static void track_temp(LLVMGenCtx &ctx, const string &ptr, VarType type) {
    ctx.ref_temps.push_back({ptr, type});
}

static void track_temp_i64(LLVMGenCtx &ctx, const string &value, VarType type) {
    string ptr = ctx.fresh(type == VarType::STRING ? "str.temp" : "ref.temp");
    ctx.out << "  " << ptr << " = inttoptr i64 " << value << " to ptr\n";
    track_temp(ctx, ptr, type);
}

static void track_str_temp(LLVMGenCtx &ctx, const string &ptr) {
    track_temp(ctx, ptr, VarType::STRING);
}

static void track_str_temp_i64(LLVMGenCtx &ctx, const string &value) {
    track_temp_i64(ctx, value, VarType::STRING);
}

// Give the statement a new or returned instance that nothing else takes over.
static void own_class_temporary(LLVMGenCtx &ctx, Expression *source, const string &value) {
    if (is_class_returning_call(ctx, source)) track_temp_i64(ctx, value, VarType::CLASS);
}

// Whether evaluating the expression can run code that releases a reference held
// elsewhere. Dorothy calls and assignments can; imported C functions cannot.
static bool may_release(LLVMGenCtx &ctx, const Expression *expr) {
    if (!expr) return false;
    auto any = [&](const vector<Expression *> &list) {
        for (auto item : list) if (may_release(ctx, item)) return true;
        return false;
    };
    if (auto call = dynamic_cast<const CallFuncExp *>(expr))
        return !called_c_function(ctx, call->getId()) || any(call->getArgs());
    if (auto call = dynamic_cast<const CallMethodExp *>(expr)) {
        const string &name = call->getMethodName();
        return !((name == "size" || name == "length") && is_array_valued(ctx, call->getObject())) ||
               may_release(ctx, call->getObject());
    }
    if (dynamic_cast<const Assign *>(expr) || dynamic_cast<const ClassInit *>(expr) ||
        dynamic_cast<const StructInit *>(expr)) return true;
    if (auto member = dynamic_cast<const MemberAccess *>(expr)) return may_release(ctx, member->getObject());
    if (auto index = dynamic_cast<const ArrayIndex *>(expr))
        return may_release(ctx, index->getPointer()) || may_release(ctx, index->getIndex());
    if (auto literal = dynamic_cast<const ArrayLiteralExp *>(expr)) return any(literal->getElements());
    return any(expr->children());
}

// Keep a borrowed value alive until the end of the statement.
static void hold_ref(LLVMGenCtx &ctx, const string &ptr, VarType type) {
    emit_ref_retain(ctx, type, ptr);
    track_temp(ctx, ptr, type);
}

// `expr` was evaluated to `value` and is used after evaluating `next`.
static void hold_across(LLVMGenCtx &ctx, Expression *expr, const string &value, const Expression *next) {
    if (is_class_returning_call(ctx, expr) || !may_release(ctx, next)) return;
    VarType type = type_of_elem_kind(value_ref_kind(ctx, expr));
    if (!is_owned_ref_type(type)) return;
    string ptr = ctx.fresh("held.ref");
    ctx.out << "  " << ptr << " = inttoptr i64 " << value << " to ptr\n";
    hold_ref(ctx, ptr, type);
}

// An argument is borrowed until the callee retains it, so it must survive the
// evaluation of the arguments after it.
static bool later_args_may_release(LLVMGenCtx &ctx, const vector<Expression *> &args, size_t index) {
    for (size_t i = index + 1; i < args.size(); ++i) if (may_release(ctx, args[i])) return true;
    return false;
}

static void hold_argument(LLVMGenCtx &ctx, const vector<Expression *> &args, size_t index,
                          const string &value) {
    for (size_t i = index + 1; i < args.size(); ++i) {
        if (!may_release(ctx, args[i])) continue;
        hold_across(ctx, args[index], value, args[i]);
        break;
    }
}

// The variable indexed directly by `name[i]`. getVarName() names the root of a
// whole path, so it would confuse `grid[0][1]` or `list[0].items[1]` with `grid[1]`.
static string indexed_variable(const Expression *pointer) {
    auto variable = dynamic_cast<const Variable *>(pointer);
    return variable ? variable->getVarName() : "";
}

// Release the statement's temporaries registered after `mark`. Must be called
// in the block where the statement's expressions were evaluated.
static void flush_ref_temps(LLVMGenCtx &ctx, size_t mark) {
    if (mark >= ctx.ref_temps.size()) return;
    if (!ctx.terminated) {
        for (size_t i = ctx.ref_temps.size(); i-- > mark;)
            emit_ref_release(ctx, ctx.ref_temps[i].type, ctx.ref_temps[i].addr);
    }
    ctx.ref_temps.resize(mark);
}

// Release every pending temporary before leaving the function.
static void release_pending_ref_temps(LLVMGenCtx &ctx) {
    for (size_t i = ctx.ref_temps.size(); i-- > 0;)
        emit_ref_release(ctx, ctx.ref_temps[i].type, ctx.ref_temps[i].addr);
}

// Releases the temporaries of one statement when it goes out of scope.
class RefTempScope {
    LLVMGenCtx &_ctx;
    size_t _mark;
    bool _done = false;

public:
    explicit RefTempScope(LLVMGenCtx &ctx) : _ctx(ctx), _mark(ctx.ref_temps.size()) {}
    void flush() {
        if (_done) return;
        _done = true;
        flush_ref_temps(_ctx, _mark);
    }
    ~RefTempScope() {
        // On a CompileError just drop the registrations.
        if (!_done && _ctx.ref_temps.size() > _mark) _ctx.ref_temps.resize(_mark);
    }
};

// Register the reference leaves of a struct variable with the current
// scope, so they are released (the struct is destroyed) when it ends.
static void register_struct_var(LLVMGenCtx &ctx, const string &var_id, const string &struct_name) {
    for (auto &leaf : get_leaf_fields(struct_name))
        if (is_owned_ref_type(leaf.type))
            ctx.register_owned(ctx.struct_field_ptrs[var_id][leaf.path], leaf.type);
}

// Copy one struct leaf: the copy takes its own reference.
static void copy_struct_leaf(LLVMGenCtx &ctx, VarType type, const string &src, const string &dst) {
    string tstr = llvm_type_str(type);
    string val = ctx.fresh("copy.field");
    ctx.out << "  " << val << " = load " << tstr << ", ptr " << src << "\n";
    emit_ref_retain(ctx, type, val);
    ctx.out << "  store " << tstr << " " << val << ", ptr " << dst << "\n";
}

// ===== Struct elements of arrays =====
//
// An array has 8 bytes for each element, so it holds a struct in a box: a heap
// block with the header of a class instance, followed by the leaves of the
// struct. The array then retains and releases the box as it does an instance,
// and the destructor of the box releases the leaves. Every store makes a new
// box, so two elements never share one.

static string struct_box_type(const string &name) {
    string result = "{ ptr, i64, i64";
    for (auto &leaf : get_leaf_fields(name)) result += ", " + llvm_type_str(leaf.type);
    return result + " }";
}

// The vtable and the destructor of each box used so far. Called between functions.
static void emit_struct_boxes(LLVMGenCtx &ctx) {
    for (auto &entry : ctx.struct_boxes) {
        if (entry.second) continue;
        entry.second = true;
        const string &name = entry.first;
        string layout = struct_box_type(name);
        ctx.out << "@box.vtable." << name << " = private constant [1 x ptr] [ptr @box.destructor." << name << "]\n";
        ctx.out << "define private void @box.destructor." << name << "(ptr %this) {\nentry:\n";
        auto leaves = get_leaf_fields(name);
        for (size_t i = 0; i < leaves.size(); ++i) {
            if (!is_owned_ref_type(leaves[i].type)) continue;
            string field = ctx.fresh("box.field"), child = ctx.fresh("box.child");
            ctx.out << "  " << field << " = getelementptr " << layout << ", ptr %this, i32 0, i32 "
                    << (i + kClassFieldBase) << "\n";
            ctx.out << "  " << child << " = load ptr, ptr " << field << "\n";
            emit_ref_release(ctx, leaves[i].type, child);
        }
        ctx.out << "  ret void\n}\n\n";
    }
}

// True for an array element, and for a field inside one.
static bool in_array_element(const Expression *expr) {
    if (dynamic_cast<const ArrayIndex *>(expr)) return true;
    auto member = dynamic_cast<const MemberAccess *>(expr);
    return member && in_array_element(member->getObject());
}

// Whether the expression reads a struct out of an array.
static bool is_struct_element(LLVMGenCtx &ctx, const Expression *expr) {
    return in_array_element(expr) && resolve_expr_type(ctx, expr).base_type == VarType::STRUCT;
}

// The leaves of an existing struct value, which must be a `name`.
static map<string, string> struct_source_fields(LLVMGenCtx &ctx, Expression *expr, const string &name) {
    auto type = resolve_expr_type(ctx, expr);
    if (type.base_type != VarType::STRUCT || type.type_name != name)
        throw CompileError(("expected a value of struct '" + name + "'").c_str());
    return struct_receiver_fields(ctx, expr);
}

// True for an expression that makes a struct value, which has no storage yet.
static bool is_new_struct(const Expression *expr) {
    return dynamic_cast<const StructInit *>(expr) || dynamic_cast<const CallFuncExp *>(expr) ||
           dynamic_cast<const CallMethodExp *>(expr);
}

// The leaves of any struct value, which must be a `name`. The current scope
// owns a new one.
static map<string, string> struct_value_fields(LLVMGenCtx &ctx, Expression *expr, const string &name) {
    if (!is_new_struct(expr)) return struct_source_fields(ctx, expr, name);
    if (resolve_expr_type(ctx, expr).type_name != name)
        throw CompileError(("expected a value of struct '" + name + "'").c_str());
    string id = "$elem." + to_string(ctx.counter++);
    InitializedDeclVar(id, VarType::STRUCT, false, expr, name).llvm_emit(ctx);
    auto fields = ctx.struct_field_ptrs[id];
    forget_binding(ctx, id);
    return fields;
}

// Set the fields that `P(x=1)` names in a new struct variable, whose leaves are 0 or null.
static void emit_field_arguments(LLVMGenCtx &ctx, const StructInit *init, const string &var_id) {
    const string &name = init->getStructName();
    const auto &definition = g_struct_defs.at(name);
    for (auto &argument : init->getFieldArgs()) {
        int index = definition.fieldIndex(argument.first);
        if (index < 0) throw CompileError(("no field '" + argument.first + "' in " + name).c_str());
        const auto &field = definition.fields[index];
        if (field.type == VarType::STRUCT) {
            ctx.push_scope();
            auto fields = struct_value_fields(ctx, argument.second, field.struct_name);
            for (auto &leaf : get_leaf_fields(field.struct_name))
                copy_struct_leaf(ctx, leaf.type, fields.at(leaf.path),
                                 ctx.struct_field_ptrs[var_id][field.name + "." + leaf.path]);
            ctx.pop_scope();
            continue;
        }
        // Another name for the variable, which may be constant.
        string id = "$init." + to_string(ctx.counter++);
        ctx.struct_field_ptrs[id] = ctx.struct_field_ptrs[var_id];
        ctx.struct_var_types[id] = name;
        Variable variable(id);
        MemberAccess target(&variable, field.name);
        Assign(&target, argument.second).llvm_rval(ctx);
        forget_binding(ctx, id);
    }
}

// Copy a struct value into a new box. The caller owns the result.
static string box_struct(LLVMGenCtx &ctx, Expression *expr, const string &name) {
    ctx.struct_boxes.insert({name, false});
    ctx.push_scope();
    auto fields = struct_value_fields(ctx, expr, name);
    string layout = struct_box_type(name);
    string end = ctx.fresh("box.end"), size = ctx.fresh("box.size"), box = ctx.fresh("box");
    ctx.out << "  " << end << " = getelementptr " << layout << ", ptr null, i32 1\n";
    ctx.out << "  " << size << " = ptrtoint ptr " << end << " to i64\n";
    ctx.out << "  " << box << " = call ptr @malloc(i64 " << size << ")\n";
    ctx.out << "  store { ptr, i64, i64 } { ptr @box.vtable." << name << ", i64 1, i64 1 }, ptr " << box << "\n";
    auto leaves = get_leaf_fields(name);
    for (size_t i = 0; i < leaves.size(); ++i) {
        string field = ctx.fresh("box.field");
        ctx.out << "  " << field << " = getelementptr " << layout << ", ptr " << box
                << ", i32 0, i32 " << (i + kClassFieldBase) << "\n";
        copy_struct_leaf(ctx, leaves[i].type, fields.at(leaves[i].path), field);
    }
    ctx.pop_scope();
    string value = ctx.fresh("box.i64");
    ctx.out << "  " << value << " = ptrtoint ptr " << box << " to i64\n";
    return value;
}

// ===== Class emission helpers =====

// The destructor releases what the fields own; the memory itself is freed by
// _dorothy_weak_release once no weak reference is left.
static void emit_class_destructor(LLVMGenCtx& ctx, const string& cname, const ClassDefInfo& cdef) {
    ctx.out << "define void @" << cname << ".destructor(ptr %this) {\nentry:\n";
    for (int fi = 0; fi < (int)cdef.fields.size(); fi++) {
        const auto &field = cdef.fields[fi];
        if (!is_owned_ref_type(field.type)) continue;
        string fptr = ctx.fresh("dtor.fptr");
        ctx.out << "  " << fptr << " = getelementptr %class." << cname
                << ", ptr %this, i32 0, i32 " << (fi + kClassFieldBase) << "\n";
        string child = ctx.fresh("dtor.child");
        ctx.out << "  " << child << " = load ptr, ptr " << fptr << "\n";
        if (field.is_weak)
            ctx.out << "  call void @_dorothy_weak_release(ptr " << child << ")\n";
        else
            emit_ref_release(ctx, field.type, child);
    }
    for (int fi = 0; fi < (int)cdef.fields.size(); ++fi) {
        const auto &field = cdef.fields[fi];
        if (field.type != VarType::STRUCT) continue;
        string slot = ctx.fresh("dtor.struct.slot");
        ctx.out << "  " << slot << " = getelementptr %class." << cname
                << ", ptr %this, i32 0, i32 " << (fi + kClassFieldBase) << "\n";
        string storage = ctx.fresh("dtor.struct");
        ctx.out << "  " << storage << " = load ptr, ptr " << slot << "\n";
        auto leaves = get_leaf_fields(field.struct_name, "");
        string layout = struct_storage_type(field.struct_name);
        for (size_t i = 0; i < leaves.size(); ++i) {
            if (!is_owned_ref_type(leaves[i].type)) continue;
            string pointer = ctx.fresh("dtor.struct.field");
            ctx.out << "  " << pointer << " = getelementptr " << layout << ", ptr " << storage
                    << ", i32 0, i32 " << i << "\n";
            string child = ctx.fresh("dtor.struct.child");
            ctx.out << "  " << child << " = load ptr, ptr " << pointer << "\n";
            emit_ref_release(ctx, leaves[i].type, child);
        }
        ctx.out << "  call void @free(ptr " << storage << ")\n";
    }
    ctx.out << "  ret void\n";
    ctx.out << "}\n\n";
}

// The LLVM parameters of a function or method. A struct is passed as its leaves.
static void add_params(const vector<DeclVar *> &params, vector<pair<string, string>> &out) {
    int index = 0;
    for (auto param : params) {
        vector<LeafField> leaves{{"", param->getType()}};
        if (param->getType() == VarType::STRUCT) leaves = get_leaf_fields(param->getStructName());
        for (auto &leaf : leaves) out.push_back({llvm_type_str(leaf.type), "%param." + to_string(index++)});
    }
}

// Store the parameters in variables.
static void bind_params(LLVMGenCtx &ctx, const vector<DeclVar *> &params) {
    int index = 0;
    for (auto param : params) {
        if (param->getType() != VarType::STRUCT) {
            param->llvm_param(ctx, "%param." + to_string(index++));
            continue;
        }
        const string &id = param->getId(), &name = param->getStructName();
        ctx.struct_var_types[id] = name;
        if (param->isConst()) ctx.const_vars.insert(id);
        // Allocate all leaf fields (recursive) and populate subfield types
        alloc_struct_fields(ctx, id, name, "");
        // The parameter is a copy of the caller's struct: it owns a reference
        // to each reference leaf until the function returns. There is no other
        // store before, as the AddressSanitizer of clang 18 would swap them.
        for (auto &leaf : get_leaf_fields(name)) {
            string value = "%param." + to_string(index++);
            emit_ref_retain(ctx, leaf.type, value);
            ctx.out << "  store " << llvm_type_str(leaf.type) << " " << value << ", ptr "
                    << ctx.struct_field_ptrs[id][leaf.path] << "\n";
        }
        register_struct_var(ctx, id, name);
    }
}

// Pass a struct as the values of its leaves.
static void add_struct_argument(LLVMGenCtx &ctx, const vector<Expression *> &args, size_t index,
                                const string &name, vector<pair<string, string>> &out) {
    bool hold = is_new_struct(args[index]) || later_args_may_release(ctx, args, index);
    ctx.push_scope();
    auto source = struct_value_fields(ctx, args[index], name);
    for (auto &leaf : get_leaf_fields(name)) {
        string type = llvm_type_str(leaf.type), value = ctx.fresh("arg.field");
        ctx.out << "  " << value << " = load " << type << ", ptr " << source.at(leaf.path) << "\n";
        if (hold && is_owned_ref_type(leaf.type)) hold_ref(ctx, value, leaf.type);
        out.push_back({type, value});
    }
    ctx.pop_scope();
}

static void emit_class_constructor(LLVMGenCtx& ctx, const string& cname, const ClassDefInfo& cdef) {
    if (!cdef.constructor) return;
    ctx.vars.clear();
    ctx.var_types.clear();
    ctx.const_vars.clear();
    clear_array_vars(ctx);
    ctx.struct_field_ptrs.clear();
    ctx.struct_var_types.clear();
    ctx.struct_subfield_types.clear();
    ctx.class_var_types.clear();
    ctx.this_var.clear();
    ctx.this_ptr_reg = "%this";
    ctx.this_class = cname;
    ctx.sret_field_ptrs.clear();
    ctx.current_ret_struct.clear();
    ctx.current_ret_is_class = false;
    ctx.current_ret_is_pointer = false;
    ctx.current_ret_is_string = false;
    ctx.current_ret_is_array = false;
    ctx.current_method_ret_type = VarType::LONG;
    ctx.terminated = false;
    ctx.current_function = cname + ".constructor";
    ctx.scopes.clear();
    ctx.ref_temps.clear();
    ctx.push_scope();

    vector<pair<string, string>> fn_params;
    fn_params.push_back({"ptr", "%this"});
    add_params(cdef.constructor->param_decls, fn_params);

    ctx.out << "define void @" << cname << ".constructor(";
    for (int i = 0; i < (int)fn_params.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << fn_params[i].first << " " << fn_params[i].second;
    }
    ctx.out << ") {\nentry:\n";
    FunctionBodyBuffer body_buffer(ctx);

    bind_params(ctx, cdef.constructor->param_decls);
    ctx.in_constructor = true;
    cdef.constructor->body->llvm_emit(ctx);
    ctx.in_constructor = false;

    if (!ctx.terminated) {
        ctx.pop_scope();
        ctx.out << "  ret void\n";
    }
    body_buffer.finish();
    ctx.out << "}\n\n";
}

static void emit_class_method(LLVMGenCtx& ctx, const string& cname, MethodInfo* m) {
    if (!m->body) return;
    ctx.vars.clear();
    ctx.var_types.clear();
    ctx.const_vars.clear();
    clear_array_vars(ctx);
    ctx.struct_field_ptrs.clear();
    ctx.struct_var_types.clear();
    ctx.struct_subfield_types.clear();
    ctx.class_var_types.clear();
    ctx.this_var.clear();
    ctx.this_ptr_reg = "%this";
    ctx.this_class = cname;
    ctx.sret_field_ptrs.clear();
    ctx.current_ret_struct = (m->ret_type == VarType::STRUCT) ? m->ret_type_name : "";
    ctx.current_ret_is_class = (m->ret_type == VarType::CLASS);
    ctx.current_ret_is_pointer = (m->ret_type == VarType::POINTER);
    ctx.current_ret_is_string = (m->ret_type == VarType::STRING);
    ctx.current_ret_is_array = (m->ret_type == VarType::ARRAY);
    ctx.current_method_ret_type = m->ret_type;
    ctx.terminated = false;
    ctx.current_function = cname + "." + m->name;
    ctx.scopes.clear();
    ctx.ref_temps.clear();
    ctx.push_scope();

    string ret_llvm = (m->ret_type == VarType::STRUCT) ? "void" :
                      (m->ret_type == VarType::POINTER ? "ptr" :
                       (is_float_type(m->ret_type) ? "double" : "i64"));

    vector<pair<string, string>> fn_params;
    fn_params.push_back({"ptr", "%this"});
    if (m->ret_type == VarType::STRUCT)
        for (size_t i = 0; i < get_leaf_fields(m->ret_type_name).size(); ++i) {
            ctx.sret_field_ptrs.push_back("%sret." + to_string(i));
            fn_params.push_back({"ptr", ctx.sret_field_ptrs.back()});
        }
    add_params(m->params, fn_params);

    ctx.out << "define " << ret_llvm << " @" << cname << "." << m->name << "(";
    for (int i = 0; i < (int)fn_params.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << fn_params[i].first << " " << fn_params[i].second;
    }
    ctx.out << ") {\nentry:\n";
    FunctionBodyBuffer body_buffer(ctx);

    bind_params(ctx, m->params);
    m->body->llvm_emit(ctx);

    if (!ctx.terminated) {
        ctx.pop_scope();
        if (m->ret_type == VarType::STRUCT) {
            ctx.out << "  ret void\n";
        } else {
            ctx.out << "  ret " << ret_llvm << (m->ret_type == VarType::POINTER ? " null\n" :
                (is_float_type(m->ret_type) ? " 0.0\n" : " 0\n"));
        }
    }
    body_buffer.finish();
    ctx.out << "}\n\n";
}

// ===== Contracts =====

static void collect_diag_literal(LLVMGenCtx& ctx, const string& text) {
    if (ctx.diag_literals.count(text)) return;
    string name = "@.diag." + to_string(ctx.diag_literals.size());
    ctx.diag_literals[text] = name;
    ctx.out << name << " = private unnamed_addr constant [" << text.size() + 1 << " x i8] c\""
            << llvm_escape_string(text) << "\\00\", align 1\n";
}

static void collect_call_site(LLVMGenCtx& ctx, const string& callee, const string& location) {
    if (!location.empty() && g_contracts.required.count(callee)) collect_diag_literal(ctx, location);
}

static void emit_call_site(LLVMGenCtx& ctx, const string& callee, const string& location) {
    if (location.empty() || !g_contracts.required.count(callee)) return;
    ctx.out << "  call void @_dorothy_set_call_site(ptr " << ctx.diag_literals.at(location) << ")\n";
}

static void emit_contract_runtime(LLVMGenCtx& ctx) {
    if (!g_contracts.active) return;
    auto declare = [&](const string& name, const string& ret, const string& params, bool variadic) {
        if (ctx.c_imported_funcs.count(name)) return;
        ctx.out << "declare " << ret << " @" << name << "(" << params << (variadic ? ", ..." : "") << ")\n";
        ctx.c_imported_funcs[name] = {ret, {}, variadic};
        std::istringstream types(params);
        for (string type; std::getline(types, type, ',');)
            ctx.c_imported_funcs[name].param_types.push_back(type[0] == ' ' ? type.substr(1) : type);
    };
    declare("write", "i64", "i32, ptr, i64", false);
    declare("snprintf", "i32", "ptr, i64, ptr", true);
    // Use the declared types, which a C header may have given differently.
    string write_ret = ctx.c_imported_funcs["write"].ret_type;
    auto& write_params = ctx.c_imported_funcs["write"].param_types;
    string count_type = write_params.size() == 3 ? write_params[2] : "i64";
    string count = "%n";
    ctx.out << R"(
@.diag.none = private unnamed_addr constant [1 x i8] zeroinitializer
@.diag.null = private unnamed_addr constant [5 x i8] c"null\00"
@.diag.int = private unnamed_addr constant [5 x i8] c"%lld\00"
@.diag.float = private unnamed_addr constant [6 x i8] c"%.17g\00"
@_dorothy_in_contract = internal global i64 0
@_dorothy_call_site = internal global ptr @.diag.none
define internal void @_dorothy_set_call_site(ptr %site) {
entry:
  %busy = load i64, ptr @_dorothy_in_contract
  %free = icmp eq i64 %busy, 0
  br i1 %free, label %set, label %end
set:
  store ptr %site, ptr @_dorothy_call_site
  br label %end
end:
  ret void
}
define internal void @_dorothy_diag_str(ptr %s) {
entry:
  %null = icmp eq ptr %s, null
  %text = select i1 %null, ptr @.diag.null, ptr %s
  %n = call i64 @strlen(ptr %text)
)";
    if (count_type != "i64") {
        ctx.out << "  %n.arg = trunc i64 %n to " << count_type << "\n";
        count = "%n.arg";
    }
    ctx.out << "  " << (write_ret == "void" ? "" : "%r = ") << "call " << write_ret << " @write(i32 2, ptr %text, "
            << count_type << " " << count << ")\n" << R"(  ret void
}
define internal void @_dorothy_diag_int(i64 %v) {
entry:
  %b = alloca [64 x i8]
  %r = call i32 (ptr, i64, ptr, ...) @snprintf(ptr %b, i64 64, ptr @.diag.int, i64 %v)
  call void @_dorothy_diag_str(ptr %b)
  ret void
}
define internal void @_dorothy_diag_float(double %v) {
entry:
  %b = alloca [64 x i8]
  %r = call i32 (ptr, i64, ptr, ...) @snprintf(ptr %b, i64 64, ptr @.diag.float, double %v)
  call void @_dorothy_diag_str(ptr %b)
  ret void
}

)";
}

void ContractSt::collect_strings(LLVMGenCtx& ctx) {
    if (!needed) return;
    _cond->collect_strings(ctx);
    for (auto& piece : contract_report(*this, g_contracts.records))
        if (piece.kind == ContractPiece::TEXT) collect_diag_literal(ctx, piece.text);
}

void ContractSt::llvm_emit(LLVMGenCtx& ctx) {
    if (!needed) return;
    string fails = ctx.freshLabel("contract.fails"), holds = ctx.freshLabel("contract.holds");
    {
        RefTempScope temps(ctx);
        if (_kind != EXPECT) ctx.out << "  store i64 1, ptr @_dorothy_in_contract\n";
        string value = _cond->llvm_rval(ctx);
        if (_kind != EXPECT) ctx.out << "  store i64 0, ptr @_dorothy_in_contract\n";
        string test = ctx.fresh("contract");
        ctx.out << "  " << test << " = icmp ne i64 " << value << ", 0\n";
        temps.flush();
        ctx.out << "  br i1 " << test << ", label %" << holds << ", label %" << fails << "\n";
    }
    ctx.startBlock(fails);
    {
        RefTempScope unused(ctx); // the program ends here
        for (auto& piece : contract_report(*this, g_contracts.records)) {
            if (piece.kind == ContractPiece::TEXT) {
                ctx.out << "  call void @_dorothy_diag_str(ptr " << ctx.diag_literals.at(piece.text) << ")\n";
            } else if (piece.kind == ContractPiece::CALL_SITE) {
                string site = ctx.fresh("site");
                ctx.out << "  " << site << " = load ptr, ptr @_dorothy_call_site\n"
                        << "  call void @_dorothy_diag_str(ptr " << site << ")\n";
            } else {
                string value = piece.value->exp->llvm_rval(ctx);
                if (piece.value->type == VarType::STRING) {
                    string text = ctx.fresh("text");
                    ctx.out << "  " << text << " = inttoptr i64 " << value << " to ptr\n"
                            << "  call void @_dorothy_diag_str(ptr " << text << ")\n";
                } else if (piece.value->exp->llvm_etype(ctx) == VarType::DOUBLE) {
                    ctx.out << "  call void @_dorothy_diag_float(double " << value << ")\n";
                } else {
                    ctx.out << "  call void @_dorothy_diag_int(i64 " << value << ")\n";
                }
            }
        }
    }
    ctx.out << "  call void @exit(i32 1)\n  unreachable\n";
    ctx.startBlock(holds);
}

void ContractModeSt::llvm_emit(LLVMGenCtx& ctx) {
    ctx.out << "  store i64 " << _on << ", ptr @_dorothy_in_contract\n";
}

string InContractExp::llvm_rval(LLVMGenCtx& ctx) {
    string value = ctx.fresh("in.contract");
    ctx.out << "  " << value << " = load i64, ptr @_dorothy_in_contract\n";
    return value;
}

static void emit_all_classes(LLVMGenCtx& ctx) {
    if (ctx.classes_emitted) return;
    ctx.classes_emitted = true;

    emit_string_runtime(ctx);
    emit_array_runtime(ctx);

    for (const auto& pair : g_class_defs) {
        const auto& cdef = pair.second;
        if (cdef.constructor && cdef.constructor->body) {
            cdef.constructor->body->collect_strings(ctx);
        }
        for (auto* m : cdef.vtable_methods) {
            if (m && m->body) m->body->collect_strings(ctx);
        }
        for (const auto& mp : cdef.methods) {
            if (mp.second && mp.second->body) mp.second->body->collect_strings(ctx);
        }
    }
    vector<Function> struct_constructors;
    for (const auto& pair : g_struct_defs)
        if (pair.second.constructor) struct_constructors.push_back(struct_constructor(pair.first));
    for (auto& constructor : struct_constructors) {
        ctx.defined_funcs.insert(constructor.getName());
        constructor.llvm_pre_register(ctx);
    }

    emit_null_check_runtime(ctx);
    emit_contract_runtime(ctx);

    {
        // ARC helper functions. They are emitted even without classes, as
        // arrays refer to them when releasing their elements.
        //
        // A class instance starts with { ptr vtable, i64 strong, i64 weak }.
        // The strong references collectively hold one weak reference, so the
        // weak count starts at 1. When the strong count reaches 0 the
        // destructor releases the fields, and that implicit weak reference is
        // dropped; the memory is freed when the weak count reaches 0. Until
        // then, weak references see strong == 0 and read null.
        ctx.out << "define void @_dorothy_weak_retain(ptr %obj) {\n"
                << "entry:\n"
                << "  %is_null = icmp eq ptr %obj, null\n"
                << "  br i1 %is_null, label %ret, label %inc\n"
                << "inc:\n"
                << "  %weak_slot = getelementptr { ptr, i64, i64 }, ptr %obj, i32 0, i32 2\n"
                << "  %cnt = load i64, ptr %weak_slot\n"
                << "  %next = add i64 %cnt, 1\n"
                << "  store i64 %next, ptr %weak_slot\n"
                << "  br label %ret\n"
                << "ret:\n"
                << "  ret void\n"
                << "}\n\n";

        ctx.out << "define void @_dorothy_weak_release(ptr %obj) {\n"
                << "entry:\n"
                << "  %is_null = icmp eq ptr %obj, null\n"
                << "  br i1 %is_null, label %ret, label %dec\n"
                << "dec:\n"
                << "  %weak_slot = getelementptr { ptr, i64, i64 }, ptr %obj, i32 0, i32 2\n"
                << "  %cnt = load i64, ptr %weak_slot\n"
                << "  %next = sub i64 %cnt, 1\n"
                << "  store i64 %next, ptr %weak_slot\n"
                << "  %is_zero = icmp eq i64 %next, 0\n"
                << "  br i1 %is_zero, label %do_free, label %ret\n"
                << "do_free:\n"
                << "  call void @free(ptr %obj)\n"
                << "  br label %ret\n"
                << "ret:\n"
                << "  ret void\n"
                << "}\n\n";

        // Reads a weak reference: null once the object has been destroyed.
        ctx.out << "define ptr @_dorothy_weak_load(ptr %obj) {\n"
                << "entry:\n"
                << "  %is_null = icmp eq ptr %obj, null\n"
                << "  br i1 %is_null, label %dead, label %check\n"
                << "check:\n"
                << "  %ref_slot = getelementptr { ptr, i64, i64 }, ptr %obj, i32 0, i32 1\n"
                << "  %cnt = load i64, ptr %ref_slot\n"
                << "  %alive = icmp sgt i64 %cnt, 0\n"
                << "  br i1 %alive, label %live, label %dead\n"
                << "live:\n"
                << "  ret ptr %obj\n"
                << "dead:\n"
                << "  ret ptr null\n"
                << "}\n\n";

        ctx.out << "define void @_dorothy_retain(ptr %obj) {\n"
                << "entry:\n"
                << "  %is_null = icmp eq ptr %obj, null\n"
                << "  br i1 %is_null, label %ret, label %retain.body\n"
                << "retain.body:\n"
                << "  %ref_slot = getelementptr { ptr, i64 }, ptr %obj, i32 0, i32 1\n"
                << "  %cnt = load i64, ptr %ref_slot\n"
                << "  %next = add i64 %cnt, 1\n"
                << "  store i64 %next, ptr %ref_slot\n"
                << "  br label %ret\n"
                << "ret:\n"
                << "  ret void\n"
                << "}\n\n";

        ctx.out << "define void @_dorothy_release(ptr %obj) {\n"
                << "entry:\n"
                << "  %is_null = icmp eq ptr %obj, null\n"
                << "  br i1 %is_null, label %ret, label %rel.body\n"
                << "rel.body:\n"
                << "  %ref_slot = getelementptr { ptr, i64 }, ptr %obj, i32 0, i32 1\n"
                << "  %cnt = load i64, ptr %ref_slot\n"
                << "  %next = sub i64 %cnt, 1\n"
                << "  store i64 %next, ptr %ref_slot\n"
                << "  %is_zero = icmp eq i64 %next, 0\n"
                << "  br i1 %is_zero, label %do_dtor, label %ret\n"
                << "do_dtor:\n"
                << "  %vtable_slot = getelementptr { ptr, i64 }, ptr %obj, i32 0, i32 0\n"
                << "  %vtable_ptr = load ptr, ptr %vtable_slot\n"
                << "  %dtor_slot = getelementptr ptr, ptr %vtable_ptr, i32 0\n"
                << "  %dtor_fn = load ptr, ptr %dtor_slot\n"
                << "  call void %dtor_fn(ptr %obj)\n"
                << "  call void @_dorothy_weak_release(ptr %obj)\n"
                << "  br label %ret\n"
                << "ret:\n"
                << "  ret void\n"
                << "}\n\n";
    }

    if (!g_class_defs.empty()) {
        // Class struct type definitions:
        //   %class.ClassName = type { ptr vtable, i64 strong, i64 weak, ...fields }
        for (auto& pair : g_class_defs) {
            const auto& cname = pair.first;
            auto& cdef = pair.second;
            ctx.out << "%class." << cname << " = type { ptr, i64, i64";
            for (auto& f : cdef.fields) {
                ctx.out << ", " << llvm_type_str(f.type);
            }
            ctx.out << " }\n";
        }
        ctx.out << "\n";

        // Class vtables: slot 0 is always destructor, slot 1..N are methods
        for (auto& pair : g_class_defs) {
            const auto& cname = pair.first;
            auto& cdef = pair.second;
            if (cdef.is_trait) continue;
            int n_methods = (int)cdef.vtable_methods.size();
            ctx.out << "@vtable." << cname << " = global [" << (n_methods + 1) << " x ptr] [";
            ctx.out << "ptr @" << cname << ".destructor";
            for (int i = 0; i < n_methods; i++) {
                ctx.out << ", ";
                auto* m = cdef.vtable_methods[i];
                // Slots of traits the class does not implement stay empty.
                if (m->name.empty()) ctx.out << "ptr null";
                else ctx.out << "ptr @" << m->class_name << "." << m->name;
            }
            ctx.out << "]\n";
        }
        ctx.out << "\n";

        // Destructors, Constructors and methods
        for (auto& pair : g_class_defs) {
            const auto& cname = pair.first;
            auto& cdef = pair.second;
            if (!cdef.is_trait) {
                emit_class_destructor(ctx, cname, cdef);
            }
            if (cdef.constructor) {
                emit_class_constructor(ctx, cname, cdef);
            }
            for (auto& mpair : cdef.methods) {
                auto* minfo = mpair.second;
                if (minfo->class_name == cname) {
                    emit_class_method(ctx, cname, minfo);
                }
            }
        }
    }
    for (auto& constructor : struct_constructors) constructor.llvm_emit(ctx);
    emit_struct_boxes(ctx);
}

// ===== Expression base =====

string Expression::llvm_lval(LLVMGenCtx& ctx) {
    throw CompileError("expression cannot be used as left-value");
}

// ===== DeclVar =====

void DeclVar::llvm_emit(LLVMGenCtx& ctx) {
    forget_binding(ctx, _id);
    if (_type == VarType::CLASS) {
        if (!g_class_defs.count(_struct_name))
            throw CompileError(("undefined class type: " + _struct_name).c_str());
        int n = ctx.counter++;
        string ptr = "%" + _id + ".addr." + to_string(n);
        ctx.allocas() << "  " << ptr << " = alloca ptr\n";
        ctx.out << "  store ptr null, ptr " << ptr << "\n";
        ctx.vars[_id] = ptr;
        ctx.var_types[_id] = VarType::CLASS;
        ctx.class_var_types[_id] = _struct_name;
        ctx.class_var_nullable[_id] = _is_nullable;
        if (_is_const) ctx.const_vars.insert(_id);
        ctx.register_class_var(ptr);
        return;
    }
    if (_type == VarType::STRING || _type == VarType::POINTER) {
        int n = ctx.counter++;
        string ptr = "%" + _id + ".addr." + to_string(n);
        ctx.allocas() << "  " << ptr << " = alloca ptr\n";
        ctx.out << "  store ptr null, ptr " << ptr << "\n";
        ctx.vars[_id] = ptr;
        ctx.var_types[_id] = _type;
        if (_is_const) ctx.const_vars.insert(_id);
        if (_type == VarType::STRING) ctx.register_string_var(ptr);
        return;
    }
    if (_type == VarType::ARRAY) {
        int n = ctx.counter++;
        string ptr = "%" + _id + ".addr." + to_string(n);
        ctx.allocas() << "  " << ptr << " = alloca ptr\n";
        ctx.out << "  store ptr null, ptr " << ptr << "\n";
        ctx.vars[_id] = ptr;
        ctx.var_types[_id] = VarType::ARRAY;
        ctx.array_var_typeinfo[_id] = _type_info;
        if (_is_const) ctx.const_vars.insert(_id);
        ctx.register_array_var(ptr);
        return;
    }
    if (_type == VarType::STRUCT) {
        if (!g_struct_defs.count(_struct_name))
            throw CompileError(("undefined struct type: " + _struct_name).c_str());
        ctx.struct_var_types[_id] = _struct_name;
        if (_is_const) ctx.const_vars.insert(_id);
        alloc_struct_fields(ctx, _id, _struct_name, "");
        for (auto& leaf : get_leaf_fields(_struct_name)) {
            string tstr = llvm_type_str(leaf.type);
            ctx.out << "  store " << tstr << (tstr == "ptr" ? " null" : is_float_type(leaf.type) ? " 0.0" : " 0")
                    << ", ptr " << ctx.struct_field_ptrs[_id][leaf.path] << "\n";
        }
        register_struct_var(ctx, _id, _struct_name);
        return;
    }
    int n = ctx.counter++;
    string tstr = llvm_type_str(_type);
    string ptr = "%" + _id + ".addr." + to_string(n);
    ctx.allocas() << "  " << ptr << " = alloca " << tstr << "\n";
    if (is_float_type(_type)) {
        ctx.out << "  store " << tstr << " 0.0, ptr " << ptr << "\n";
    } else {
        ctx.out << "  store " << tstr << " 0, ptr " << ptr << "\n";
    }
    ctx.vars[_id] = ptr;
    ctx.var_types[_id] = _type;
    if (_is_const) ctx.const_vars.insert(_id);
}

// ===== InitializedDeclVar =====

void InitializedDeclVar::llvm_emit(LLVMGenCtx& ctx) {
    // ===== Type inference: resolve INFERRED before allocating =====
    if (_type == VarType::INFERRED) {
        auto* ci = dynamic_cast<ClassInit*>(_init);
        if (ci) {
            _type = VarType::CLASS;
            _struct_name = ci->getClassName();
        } else if (dynamic_cast<StringExp*>(_init)) {
            _type = VarType::STRING;
        } else if (auto* literal = dynamic_cast<ArrayLiteralExp*>(_init)) {
            _type = VarType::ARRAY;
            _struct_name = "Array<long>";
            // The element type comes from the first element, so the variable
            // knows which elements its array owns.
            TypeInfo element{VarType::LONG, "", false, {}};
            if (!literal->getElements().empty())
                element = resolve_expr_type(ctx, literal->getElements()[0]);
            _type_info = TypeInfo{VarType::ARRAY, "Array", false, {element}};
        } else if (auto* cfe = dynamic_cast<CallFuncExp*>(_init)) {
            if (ctx.func_return_struct.count(cfe->getId())) {
                _type = VarType::STRUCT;
                _struct_name = ctx.func_return_struct[cfe->getId()];
            } else {
                _type = _init->llvm_etype(ctx);
            }
        } else if (auto* var_expr = dynamic_cast<Variable*>(_init)) {
            if (ctx.class_var_types.count(var_expr->getVarName())) {
                _type = VarType::CLASS;
                _struct_name = ctx.class_var_types[var_expr->getVarName()];
            } else if (ctx.struct_var_types.count(var_expr->getVarName())) {
                _type = VarType::STRUCT;
                _struct_name = ctx.struct_var_types[var_expr->getVarName()];
            } else {
                _type = _init->llvm_etype(ctx);
            }
        } else if (is_struct_element(ctx, _init)) {
            _type = VarType::STRUCT;
            _struct_name = resolve_expr_type(ctx, _init).type_name;
        } else {
            _type = _init->llvm_etype(ctx);
        }
    }
    // ===== End type inference =====

    declare_initialized(ctx, _id, [&]() { DeclVar::llvm_emit(ctx); },
                        [&](const string& added) { initialize(ctx, added); });
}

// Give the variable, which the tables know as `id`, its initial value.
void InitializedDeclVar::initialize(LLVMGenCtx& ctx, const string& id) {
    if (_type == VarType::CLASS) {
        string val = _init->llvm_rval(ctx);
        string ptr_val = ctx.fresh("init.ptr");
        ctx.out << "  " << ptr_val << " = inttoptr i64 " << val << " to ptr\n";
        bool rhs_is_new_or_returned = is_class_returning_call(ctx, _init);
        if (!rhs_is_new_or_returned) {
            ctx.out << "  call void @_dorothy_retain(ptr " << ptr_val << ")\n";
        }
        ctx.out << "  store ptr " << ptr_val << ", ptr " << ctx.vars[id] << "\n";
        return;
    }

    if (_type == VarType::STRING) {
        string val = _init->llvm_rval(ctx);
        string ptr_val = ctx.fresh("init.str");
        ctx.out << "  " << ptr_val << " = inttoptr i64 " << val << " to ptr\n";
        emit_str_retain(ctx, ptr_val);
        ctx.out << "  store ptr " << ptr_val << ", ptr " << ctx.vars[id] << "\n";
        return;
    }

    if (_type == VarType::ARRAY) {
        // An unannotated literal is typed Array<long>; use its elements' real type.
        auto literal = dynamic_cast<ArrayLiteralExp *>(_init);
        auto &info = ctx.array_var_typeinfo[id];
        if (literal && info.get_element_type().base_type == VarType::LONG) {
            for (auto element : literal->getElements()) {
                if (dynamic_cast<NullExp *>(element)) continue;
                auto type = resolve_expr_type(ctx, element);
                if (type.base_type == VarType::CLASS || type.base_type == VarType::ARRAY ||
                    type.base_type == VarType::STRUCT) info.generic_args = {type};
                break;
            }
            if (info.generic_args.empty() && is_float_type(literal->getElementType().base_type))
                info.generic_args = {TypeInfo{VarType::DOUBLE, "", false, {}}};
        }
        string val = _init->llvm_rval(ctx);
        string ptr_val = ctx.fresh("init.arr");
        ctx.out << "  " << ptr_val << " = inttoptr i64 " << val << " to ptr\n";
        emit_ref_retain(ctx, VarType::ARRAY, ptr_val);
        ctx.out << "  store ptr " << ptr_val << ", ptr " << ctx.vars[id] << "\n";
        return;
    }

    if (_type == VarType::STRUCT) {
        // Both a struct-returning function and a constructor write to the leaves of the
        // variable: call void @func(ptr %leaf..., args...)
        auto emit_call = [&](const string& type, const string& function, const vector<Expression *>& args,
                             const string& callee, const string& location) {
            vector<pair<string, string>> all_args;
            for (auto& leaf : get_leaf_fields(_struct_name))
                all_args.push_back({"ptr", ctx.struct_field_ptrs[id][leaf.path]});
            for (auto& p : prepareCallArgs(ctx, function, args))
                all_args.push_back(p);
            emit_call_site(ctx, callee, location);
            ctx.out << "  call " << type << " @" << function_symbol(ctx, function) << "(";
            for (int i = 0; i < (int)all_args.size(); i++) {
                if (i > 0) ctx.out << ", ";
                ctx.out << all_args[i].first << " " << all_args[i].second;
            }
            ctx.out << ")\n";
        };

        auto cfe = dynamic_cast<CallFuncExp*>(_init);
        if (cfe && ctx.func_return_struct.count(cfe->getId())) {
            bool is_imported = ctx.defined_funcs.find(cfe->getId()) == ctx.defined_funcs.end();
            emit_call(is_imported ? "void (...)" : "void", cfe->getId(), cfe->getArgs(), cfe->getId(), cfe->location);
            return;
        }

        // the same for a method of a class
        if (dynamic_cast<CallMethodExp *>(_init)) {
            if (resolve_expr_type(ctx, _init).type_name != _struct_name)
                throw CompileError(("expected a value of struct '" + _struct_name + "'").c_str());
            for (auto &leaf : get_leaf_fields(_struct_name))
                ctx.struct_result.push_back(ctx.struct_field_ptrs[id][leaf.path]);
            _init->llvm_rval(ctx);
            return;
        }

        // copy of an existing struct: a variable, a field or an array element
        if (!is_new_struct(_init)) {
            auto fields = struct_source_fields(ctx, _init, _struct_name);
            for (auto& leaf : get_leaf_fields(_struct_name))
                copy_struct_leaf(ctx, leaf.type, fields.at(leaf.path), ctx.struct_field_ptrs[id][leaf.path]);
            return;
        }

        auto si = dynamic_cast<StructInit*>(_init);
        if (!si)
            throw CompileError("struct variable must be initialized with struct literal, struct-returning function, or another struct variable");
        const auto& sdef = g_struct_defs[_struct_name];

        emit_field_arguments(ctx, si, id);
        if (!sdef.constructor) return;
        emit_call("void", _struct_name + ".constructor", si->getArgs(), _struct_name, si->location);
        return;
    }

    string val = _init->llvm_rval(ctx);
    pin_if_ref(ctx, _init, val, _type);
    VarType src_canonical = _init->llvm_etype(ctx);
    string tstr = llvm_type_str(_type);
    string store_val = llvm_coerce(ctx, val, src_canonical, _type);
    ctx.out << "  store " << tstr << " " << store_val << ", ptr "
            << ctx.vars[id] << "\n";
}

void DeclVar::llvm_param(LLVMGenCtx& ctx, const string& param_reg) {
    forget_binding(ctx, _id);
    int n = ctx.counter++;
    string tstr = llvm_type_str(_type);
    string ptr = "%" + _id + ".addr." + to_string(n);
    ctx.allocas() << "  " << ptr << " = alloca " << tstr << "\n";
    ctx.out << "  store " << tstr << " " << param_reg << ", ptr " << ptr << "\n";
    ctx.vars[_id] = ptr;
    ctx.var_types[_id] = _type;
    if (_type == VarType::ARRAY) ctx.array_var_typeinfo[_id] = _type_info;
    if (_type == VarType::CLASS) {
        ctx.class_var_types[_id] = _struct_name;
        ctx.class_var_nullable[_id] = _is_nullable;
        ctx.out << "  call void @_dorothy_retain(ptr " << param_reg << ")\n";
        ctx.register_class_var(ptr);
    }
    if (_type == VarType::STRING || _type == VarType::ARRAY) {
        emit_ref_retain(ctx, _type, param_reg);
        ctx.register_owned(ptr, _type);
    }
}

// ===== DeclArrayVar =====

// The size of a value in an array or behind a pointer.
static int byte_size(VarType type) {
    return type == VarType::CHAR ? 1 : type == VarType::INT || type == VarType::FLOAT ? 4 : 8;
}

// Like other variables, the elements without an initial value are 0 or null.
void DeclArrayVar::llvm_emit(LLVMGenCtx& ctx) {
    allocate(ctx);
    clear(ctx);
}

void DeclArrayVar::clear(LLVMGenCtx& ctx) const {
    ctx.out << "  call void @llvm.memset.p0.i64(ptr " << ctx.array_data_ptrs.at(_id) << ", i8 0, i64 "
            << (long long)_num * byte_size(_type) << ", i1 false)\n";
}

void DeclArrayVar::allocate(LLVMGenCtx& ctx) {
    forget_binding(ctx, _id);
    int n = ctx.counter++;
    string tstr = llvm_type_str(_type);
    string data = "%" + _id + ".data." + to_string(n);
    string base = "%" + _id + ".base." + to_string(n);
    string ptr = "%" + _id + ".addr." + to_string(n);
    // Use typed array alloca [N x T] for correct AArch64 ABI handling.
    ctx.allocas() << "  " << data << " = alloca [" << _num << " x " << tstr << "]\n";
    ctx.out << "  " << base << " = ptrtoint ptr " << data << " to i64\n";
    ctx.allocas() << "  " << ptr << " = alloca i64\n";
    ctx.out << "  store i64 " << base << ", ptr " << ptr << "\n";
    ctx.vars[_id] = ptr;
    ctx.var_types[_id] = VarType::LONG;  // pointer (address) is i64
    ctx.array_data_ptrs[_id] = data;     // raw alloca ptr for provenance-safe access
    ctx.array_lengths[_id] = _num;
    ctx.array_elem_types[_id] = _type;   // element type (e.g. i32, i8)
}

// ===== InitializedDeclArrayVar =====

void InitializedDeclArrayVar::llvm_emit(LLVMGenCtx& ctx) {
    declare_initialized(ctx, _id, [&]() {
        allocate(ctx);
        if ((int)_values.size() < _num) clear(ctx);
    }, [&](const string& added) { initialize(ctx, added); });
}

void InitializedDeclArrayVar::initialize(LLVMGenCtx& ctx, const string& id) {
    // Use the raw alloca pointer directly to preserve LLVM pointer provenance.
    string arr_ptr = ctx.array_data_ptrs[id];

    string tstr = llvm_type_str(_type);
    for (int i = 0; i < (int)_values.size(); i++) {
        string val = _values[i]->llvm_rval(ctx);
        string elem = ctx.fresh("elem");
        ctx.out << "  " << elem << " = getelementptr " << tstr << ", ptr " << arr_ptr
                << ", i64 " << i << "\n";
        string store_val = llvm_coerce(ctx, val, _values[i]->llvm_etype(ctx), _type);
        ctx.out << "  store " << tstr << " " << store_val << ", ptr " << elem << "\n";
    }
}

// ===== DeclVarSt =====

void DeclVarSt::llvm_emit(LLVMGenCtx& ctx) {
    RefTempScope temps(ctx);
    _decl->llvm_emit(ctx);
    temps.flush();
}

// ===== Block =====

// Emit a branch or loop body in its own scope even when it has no braces.
static void emit_body(LLVMGenCtx& ctx, Statement* body) {
    if (body && !dynamic_cast<Block *>(body)) Block({body}).llvm_emit(ctx);
    else if (body) body->llvm_emit(ctx);
}

template <typename T>
static void restore_entry(map<string, T>& current, const map<string, T>& saved, const string& id) {
    auto it = saved.find(id);
    if (it == saved.end()) current.erase(id);
    else current[id] = it->second;
}

void Block::llvm_emit(LLVMGenCtx& ctx) {
    // An inner declaration's value is released with the block, so an outer
    // variable it shadows must be visible again afterwards.
    vector<string> shadowed;
    for (auto st : _statements) {
        auto decl = dynamic_cast<DeclVarSt *>(st);
        if (!decl) continue;
        const string &id = decl->getDecl()->getId();
        if (ctx.vars.count(id) || ctx.struct_var_types.count(id)) shadowed.push_back(id);
    }
    if (shadowed.empty()) {
        emit_statements(ctx);
        return;
    }
    const LLVMGenCtx saved = ctx;
    emit_statements(ctx);
    for (const auto &id : shadowed) {
        restore_entry(ctx.vars, saved.vars, id);
        restore_entry(ctx.var_types, saved.var_types, id);
        restore_entry(ctx.struct_field_ptrs, saved.struct_field_ptrs, id);
        restore_entry(ctx.struct_var_types, saved.struct_var_types, id);
        restore_entry(ctx.struct_subfield_types, saved.struct_subfield_types, id);
        restore_entry(ctx.class_var_types, saved.class_var_types, id);
        restore_entry(ctx.class_var_nullable, saved.class_var_nullable, id);
        restore_entry(ctx.array_var_typeinfo, saved.array_var_typeinfo, id);
        restore_entry(ctx.array_data_ptrs, saved.array_data_ptrs, id);
        restore_entry(ctx.array_lengths, saved.array_lengths, id);
        restore_entry(ctx.array_elem_types, saved.array_elem_types, id);
        if (saved.const_vars.count(id)) ctx.const_vars.insert(id);
        else ctx.const_vars.erase(id);
    }
}

void Block::emit_statements(LLVMGenCtx& ctx) {
    ctx.push_scope();
    for (size_t i = 0; i < _statements.size() && !ctx.terminated; ++i) {
        if (i + 1 == _statements.size() || !runs_after_return(_statements[i + 1])) {
            _statements[i]->llvm_emit(ctx);
            continue;
        }
        ctx.constructor_end = ctx.freshLabel("constructor.end");
        ctx.kept_scopes = ctx.scopes.size();
        _statements[i]->llvm_emit(ctx);
        if (!ctx.terminated) ctx.out << "  br label %" << ctx.constructor_end << "\n";
        ctx.startBlock(ctx.constructor_end);
        ctx.constructor_end.clear();
        ctx.kept_scopes = 0;
    }
    if (!ctx.terminated) {
        ctx.pop_scope();
    } else {
        if (!ctx.scopes.empty()) ctx.scopes.pop_back();
    }
}

// ===== IfSt =====

void IfSt::llvm_emit(LLVMGenCtx& ctx) {
    string then_label = ctx.freshLabel("if.then");
    string else_label = _falsest ? ctx.freshLabel("if.else") : "";
    string end_label = ctx.freshLabel("if.end");

    RefTempScope temps(ctx);
    string cond_bool = emit_truth(ctx, _cond);
    temps.flush();
    ctx.out << "  br i1 " << cond_bool << ", label %" << then_label
            << ", label %" << (_falsest ? else_label : end_label) << "\n";

    ctx.startBlock(then_label);
    emit_body(ctx, _truest);
    bool then_terminated = ctx.terminated;
    if (!then_terminated) {
        ctx.out << "  br label %" << end_label << "\n";
        ctx.terminated = true;
    }

    bool else_terminated = false;
    if (_falsest) {
        ctx.startBlock(else_label);
        emit_body(ctx, _falsest);
        else_terminated = ctx.terminated;
        if (!else_terminated) {
            ctx.out << "  br label %" << end_label << "\n";
            ctx.terminated = true;
        }
    }

    if (!_falsest || !then_terminated || !else_terminated) {
        ctx.startBlock(end_label);
    } else {
        ctx.terminated = true;
    }
}

// ===== WhileSt =====

void WhileSt::llvm_emit(LLVMGenCtx& ctx) {
    string cond_label = ctx.freshLabel("while.cond");
    string body_label = ctx.freshLabel("while.body");
    string end_label = ctx.freshLabel("while.end");

    ctx.out << "  br label %" << cond_label << "\n";

    ctx.startBlock(cond_label);
    RefTempScope temps(ctx);
    string cond_bool = emit_truth(ctx, _cond);
    temps.flush();
    ctx.out << "  br i1 " << cond_bool << ", label %" << body_label
            << ", label %" << end_label << "\n";

    ctx.startBlock(body_label);
    emit_body(ctx, _body);
    if (!ctx.terminated) {
        ctx.out << "  br label %" << cond_label << "\n";
    }

    ctx.startBlock(end_label);
}

// Evaluates an expression whose value nobody uses. A new object ends here.
static void emit_unused(LLVMGenCtx& ctx, Expression* expression) {
    RefTempScope temps(ctx);
    string value = expression->llvm_rval(ctx);
    if (is_class_returning_call(ctx, expression)) {
        string object = ctx.fresh(dynamic_cast<CallMethodExp*>(expression) ? "unused.method.ptr" : "unused.class.ptr");
        ctx.out << "  " << object << " = inttoptr i64 " << value << " to ptr\n";
        ctx.out << "  call void @_dorothy_release(ptr " << object << ")\n";
    }
    temps.flush();
}

// ===== ForSt =====

void ForSt::llvm_emit(LLVMGenCtx& ctx) {
    string cond_label = ctx.freshLabel("for.cond");
    string body_label = ctx.freshLabel("for.body");
    string step_label = ctx.freshLabel("for.step");
    string end_label = ctx.freshLabel("for.end");

    emit_unused(ctx, _init);
    ctx.out << "  br label %" << cond_label << "\n";

    ctx.startBlock(cond_label);
    RefTempScope cond_temps(ctx);
    string cond_bool = emit_truth(ctx, _cond);
    cond_temps.flush();
    ctx.out << "  br i1 " << cond_bool << ", label %" << body_label
            << ", label %" << end_label << "\n";

    ctx.startBlock(body_label);
    emit_body(ctx, _body);
    if (!ctx.terminated) {
        ctx.out << "  br label %" << step_label << "\n";
    }

    ctx.startBlock(step_label);
    emit_unused(ctx, _proceed);
    ctx.out << "  br label %" << cond_label << "\n";

    ctx.startBlock(end_label);
}

// ===== ReturnSt =====

void ReturnSt::llvm_emit(LLVMGenCtx& ctx) {
    // Every pending temporary is released right before `ret`; the scope only
    // drops this statement's registrations afterwards.
    RefTempScope temps(ctx);
    // Struct return: copy each field to the caller's sret pointers
    if (!ctx.current_ret_struct.empty()) {
        ctx.push_scope(); // owns a new struct, and is released with the other scopes below
        auto source = struct_value_fields(ctx, _exp, ctx.current_ret_struct);
        auto leaves = get_leaf_fields(ctx.current_ret_struct);
        // The caller's struct gets its own reference to each leaf; the local
        // struct is destroyed with the other locals below.
        for (int fi = 0; fi < (int)leaves.size(); fi++)
            copy_struct_leaf(ctx, leaves[fi].type, source[leaves[fi].path],
                             ctx.sret_field_ptrs[fi]);
        ctx.emit_release_all_scopes();
        ctx.scopes.pop_back();
        release_pending_ref_temps(ctx);
        ctx.out << "  ret void\n";
        ctx.terminated = true;
        return;
    }

    string val = _exp->llvm_rval(ctx);
    if (ctx.in_constructor) { // nobody gets the value
        own_class_temporary(ctx, _exp, val);
        ctx.emit_release_all_scopes(ctx.kept_scopes);
        release_pending_ref_temps(ctx);
        ctx.out << (ctx.constructor_end.empty() ? "  ret void\n" : "  br label %" + ctx.constructor_end + "\n");
        ctx.terminated = true;
        return;
    }
    VarType etype = _exp->llvm_etype(ctx);

    // A string-returning function hands the caller a reference of its own,
    // taken before the locals that may hold the value are released. Any
    // other function that returns a string pins it (see is_string_valued).
    // Same for an array-returning function.
    VarType ret_ref = ctx.current_ret_is_string ? VarType::STRING :
                      (ctx.current_ret_is_array ? VarType::ARRAY : VarType::LONG);
    emit_ref_retain_i64(ctx, ret_ref, val);
    pin_if_ref(ctx, _exp, val, ret_ref);

    if (ctx.current_ret_is_pointer) {
        string pointer = llvm_coerce(ctx, val, etype, VarType::POINTER);
        ctx.emit_release_all_scopes();
        release_pending_ref_temps(ctx);
        ctx.out << "  ret ptr " << pointer << "\n";
        ctx.terminated = true;
        return;
    }

    // If returning a CLASS, retain it before releasing local scopes
    if (ctx.current_ret_is_class) {
        string ret_ptr = ctx.fresh("ret.class.ptr");
        ctx.out << "  " << ret_ptr << " = inttoptr i64 " << val << " to ptr\n";
        // A new or returned instance already carries the caller's reference.
        if (!is_class_returning_call(ctx, _exp))
            ctx.out << "  call void @_dorothy_retain(ptr " << ret_ptr << ")\n";
    }

    if (is_float_type(ctx.current_method_ret_type)) {
        val = llvm_to_canonical(ctx, llvm_coerce(ctx, val, etype, ctx.current_method_ret_type),
                                ctx.current_method_ret_type);
        ctx.emit_release_all_scopes();
        release_pending_ref_temps(ctx);
        ctx.out << "  ret double " << val << "\n";
        ctx.terminated = true;
        return;
    }

    ctx.emit_release_all_scopes();
    release_pending_ref_temps(ctx);

    // Non-floating methods and non-main functions return i64.
    if (is_float_type(etype)) {
        string conv = ctx.fresh("ret.i64");
        ctx.out << "  " << conv << " = fptosi double " << val << " to i64\n";
        val = conv;
    }
    // The result has the size of the declared type, unless it is an address.
    VarType declared = _exp->llvm_declared_type(ctx), result = ctx.current_method_ret_type;
    if ((result == VarType::CHAR || result == VarType::INT) && is_number(declared))
        val = llvm_to_canonical(ctx, llvm_coerce(ctx, val, VarType::LONG, result), result);
    if (ctx.current_function == "main") {
        string trunc_reg = ctx.fresh("ret.i32");
        ctx.out << "  " << trunc_reg << " = trunc i64 " << val << " to i32\n";
        ctx.out << "  ret i32 " << trunc_reg << "\n";
    } else {
        ctx.out << "  ret i64 " << val << "\n";
    }
    ctx.terminated = true;
}

// Returns pairs of (llvm_type_str, reg) after emitting all prep instructions.
// Struct arguments are expanded to individual field values.
static std::vector<std::pair<string, string>>
prepareCallArgs(LLVMGenCtx& ctx, const std::string& id,
                const vector<Expression*>& args) {
    auto pit = ctx.func_param_info.find(id);
    std::vector<std::pair<string, string>> result;
    for (int i = 0; i < (int)args.size(); i++) {
        bool param_is_struct = (pit != ctx.func_param_info.end() &&
                                i < (int)pit->second.size() &&
                                pit->second[i].type == VarType::STRUCT);
        if (param_is_struct) {
            add_struct_argument(ctx, args, i, pit->second[i].struct_name, result);
        } else {
            string val = args[i]->llvm_rval(ctx);
            // Foreign code may keep an instance it was given: never release that one.
            if (ctx.defined_funcs.count(id)) own_class_temporary(ctx, args[i], val);
            hold_argument(ctx, args, i, val);
            VarType src_c = args[i]->llvm_etype(ctx);
            if (pit != ctx.func_param_info.end() && i < (int)pit->second.size()) {
                VarType tgt = pit->second[i].type;
                if (tgt == VarType::CLASS || tgt == VarType::STRING || tgt == VarType::ARRAY || tgt == VarType::POINTER) {
                    pin_if_ref(ctx, args[i], val, tgt);
                    string r = ctx.fresh("arg.ptr");
                    ctx.out << "  " << r << " = inttoptr i64 " << val << " to ptr\n";
                    result.push_back({"ptr", r});
                } else {
                    pin_if_ref(ctx, args[i], val, tgt);
                    val = llvm_coerce(ctx, val, src_c, tgt);
                    result.push_back({llvm_type_str(tgt), val});
                }
            } else {
                result.push_back({src_c == VarType::DOUBLE ? "double" : "i64", val});
            }
        }
    }
    return result;
}

// The LLVM type that a function of the program returns. It is the one of C for main().
static string program_result_type(const LLVMGenCtx& ctx, const string& id) {
    if (id == "main") return "i32";
    return ctx.func_return_pointer.count(id) ? "ptr" : ctx.func_return_float.count(id) ? "double" : "i64";
}

// Call a function that returns no struct, of the program or from `import name;`. Returns
// its result, where the one of main() is widened to an i64.
static string emit_program_call(LLVMGenCtx& ctx, const string& id, const string& return_type,
                                const vector<Expression*>& args, const string& location) {
    // Prepare all args (emit conversions) before the call instruction
    auto prepared = prepareCallArgs(ctx, id, args);
    emit_call_site(ctx, id, location);
    string reg = ctx.fresh("call");
    ctx.out << "  " << reg << " = call " << return_type << (ctx.defined_funcs.count(id) ? " @" : " (...) @")
            << function_symbol(ctx, id) << "(";
    for (int i = 0; i < (int)prepared.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << prepared[i].first << " " << prepared[i].second;
    }
    ctx.out << ")\n";
    return return_type == "i32" ? llvm_to_canonical(ctx, reg, VarType::INT) : reg;
}

// ===== CallFuncSt =====

void CallFuncSt::llvm_emit(LLVMGenCtx& ctx) {
    if (ctx.func_return_struct.count(_id))
        throw CompileError(("struct-returning function result must be assigned to a struct variable: " + _id).c_str());
    RefTempScope temps(ctx);
    // C-imported function: use correct signature with C arg promotions
    if (auto c_function = called_c_function(ctx, _id)) {
        emitCImportedCall(ctx, _id, *c_function, _args, location);
        temps.flush();
        return;
    }
    string return_type = program_result_type(ctx, _id);
    string reg = emit_program_call(ctx, _id, return_type, _args, location);

    if (ctx.func_return_class.count(_id)) {
        string ret_ptr = ctx.fresh("unused.class.ptr");
        ctx.out << "  " << ret_ptr << " = inttoptr i64 " << reg << " to ptr\n";
        ctx.out << "  call void @_dorothy_release(ptr " << ret_ptr << ")\n";
    }
    if (ctx.func_return_string.count(_id) && return_type == "i64") track_str_temp_i64(ctx, reg);
    if (ctx.func_return_array.count(_id) && return_type == "i64") track_temp_i64(ctx, reg, VarType::ARRAY);
    temps.flush();
}

// ===== ExpressionSt =====

void ExpressionSt::llvm_emit(LLVMGenCtx& ctx) {
    emit_unused(ctx, _exp);
}

// ===== Function =====

void Function::llvm_pre_register(LLVMGenCtx& ctx) {
    if (_ret_type == VarType::STRUCT && !_ret_struct_name.empty())
        ctx.func_return_struct[_id] = _ret_struct_name;
    if (_ret_type == VarType::CLASS)
        ctx.func_return_class[_id] = {VarType::CLASS, _ret_struct_name, _is_ret_nullable, {}};
    if (_ret_type == VarType::POINTER)
        ctx.func_return_pointer.insert(_id);
    if (_ret_type == VarType::STRING && !isImport())
        ctx.func_return_string.insert(_id);
    if (_ret_type == VarType::ARRAY && !isImport())
        (ctx.func_return_array[_id] = _return_type_info).base_type = VarType::ARRAY;
    if (_id != "main" && _receiver_struct.empty() && is_float_type(_ret_type))
        ctx.func_return_float.insert(_id);
    vector<ParamInfo> pinfo;
    vector<VarType> flat_types;
    for (auto* arg : _args) {
        pinfo.push_back({arg->getType(), arg->getStructName()});
        if (arg->getType() == VarType::STRUCT) {
            for (auto& leaf : get_leaf_fields(arg->getStructName()))
                flat_types.push_back(leaf.type);
        } else {
            flat_types.push_back(arg->getType());
        }
    }
    ctx.func_param_info[_id] = pinfo;
    ctx.func_param_types[_id] = flat_types;
}

void Function::llvm_emit(LLVMGenCtx& ctx) {
    emit_all_classes(ctx);
    if (_body) _body->collect_strings(ctx);

    ctx.vars.clear();
    ctx.var_types.clear();
    ctx.const_vars.clear();
    clear_array_vars(ctx);
    ctx.struct_field_ptrs.clear();
    ctx.struct_var_types.clear();
    ctx.struct_subfield_types.clear();
    ctx.class_var_types.clear();
    ctx.this_var.clear();
    ctx.this_ptr_reg.clear();
    ctx.this_class.clear();
    ctx.sret_field_ptrs.clear();
    ctx.current_ret_struct = (_ret_type == VarType::STRUCT) ? _ret_struct_name : "";
    ctx.current_ret_is_class = (_ret_type == VarType::CLASS);
    ctx.current_ret_is_pointer = (_ret_type == VarType::POINTER);
    ctx.current_ret_is_string = (_ret_type == VarType::STRING);
    ctx.current_ret_is_array = (_ret_type == VarType::ARRAY);
    // Functions return i64 unless declared float/double (main always returns i32).
    ctx.current_method_ret_type = _id == "main" ? VarType::LONG : _ret_type;
    ctx.terminated = false;
    ctx.current_function = _id;
    ctx.scopes.clear();
    ctx.ref_temps.clear();
    ctx.push_scope();

    bool is_main = (_id == "main");
    bool returns_struct = (_ret_type == VarType::STRUCT && !_ret_struct_name.empty());
    bool is_constructor = !_receiver_struct.empty() && _id == _receiver_struct + ".constructor";

    // Register signatures (also done by pre_register, but ensure consistency)
    llvm_pre_register(ctx);

    string ret_llvm = is_main ? "i32" : (returns_struct || is_constructor ? "void" :
        (ctx.current_ret_is_pointer ? "ptr" :
         (is_float_type(ctx.current_method_ret_type) ? "double" : "i64")));

    // Build LLVM param list: [sret ptrs...] [expanded field params...]
    vector<pair<string, string>> llvm_params;

    if (returns_struct) {
        auto ret_leaves = get_leaf_fields(_ret_struct_name);
        for (int fi = 0; fi < (int)ret_leaves.size(); fi++) {
            string reg = "%sret." + to_string(fi);
            llvm_params.push_back({"ptr", reg});
            ctx.sret_field_ptrs.push_back(reg);
        }
    }

    if (!_receiver_struct.empty()) {
        int receiver_index = 0;
        ctx.this_var = "$this";
        ctx.struct_var_types["$this"] = _receiver_struct;
        register_struct_subfields(ctx, "$this", _receiver_struct);
        for (auto &leaf : get_leaf_fields(_receiver_struct)) {
            string reg = "%receiver." + to_string(receiver_index++);
            llvm_params.push_back({"ptr", reg});
            ctx.struct_field_ptrs["$this"][leaf.path] = reg;
        }
    }

    add_params(_args, llvm_params);

    ctx.out << "define " << ret_llvm << " @" << function_symbol(ctx, _id) << "(";
    for (int i = 0; i < (int)llvm_params.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << llvm_params[i].first << " " << llvm_params[i].second;
    }
    ctx.out << ") {\nentry:\n";
    FunctionBodyBuffer body_buffer(ctx);

    bind_params(ctx, _args);
    ctx.in_constructor = is_constructor;
    _body->llvm_emit(ctx);
    ctx.in_constructor = false;

    if (!ctx.terminated) {
        ctx.pop_scope();
        if (ret_llvm == "void")
            ctx.out << "  ret void\n";
        else
            ctx.out << "  ret " << ret_llvm << (ret_llvm == "ptr" ? " null\n" : (ret_llvm == "double" ? " 0.0\n" : " 0\n"));
    }
    body_buffer.finish();
    ctx.out << "}\n\n";
    emit_struct_boxes(ctx);
}

// The functions that the parts of the runtime declare.
bool is_runtime_c_function(const string& name) { return runtime_c_functions().count(name) > 0; }

// ===== ImportCHeader =====

// The first function that is emitted brings the methods of all classes with it, so
// the headers of every file must be known by then.
void ImportCHeader::llvm_pre_register(LLVMGenCtx& ctx) {
    for (auto& pair : c_header_funcs(_header_path, ctx.target_triple)) {
        const auto& name = pair.first;
        auto& info = pair.second;
        if (ctx.c_imported_funcs.count(name)) continue;
        ctx.c_imported_funcs[name] = info;
        ctx.out << "declare " << info.ret_type << " @" << name << "(";
        for (int i = 0; i < (int)info.param_types.size(); i++) {
            if (i > 0) ctx.out << ", ";
            ctx.out << info.param_types[i];
        }
        if (info.is_variadic) {
            if (!info.param_types.empty()) ctx.out << ", ";
            ctx.out << "...";
        }
        ctx.out << ")\n";
    }
    ctx.out << "\n";
}

void ImportCHeader::llvm_emit(LLVMGenCtx&) {}

// ===== ImportFunction =====

void ImportFunction::llvm_emit(LLVMGenCtx& ctx) {
    // A header or the runtime may declare the function, with its real types.
    emit_all_classes(ctx);
    if (ctx.c_imported_funcs.count(_id) || !ctx.named_imports.insert(_id).second) return;
    ctx.out << "declare i64 @" << _id << "(...)\n\n";
}

// ===== Assign =====

// Store a copy of a struct into an array of `element` through `call`, as in
// emit_array_store. Returns false when neither the array nor the value is a struct.
static bool emit_struct_store(LLVMGenCtx &ctx, const TypeInfo &element, Expression *expr, const string &call) {
    if (element.base_type != VarType::STRUCT) {
        if (resolve_expr_type(ctx, expr).base_type == VarType::STRUCT)
            throw CompileError("cannot store a struct in an array of another type");
        return false;
    }
    string box = box_struct(ctx, expr, element.type_name);
    ctx.out << "  " << call << "i64 " << box << ", i64 " << kElemClass << ")\n";
    emit_ref_release_i64(ctx, VarType::CLASS, box);
    return true;
}

// Convert a number to the element type of a dynamic array. Returns the type it has then.
static VarType emit_element_number(LLVMGenCtx &ctx, VarType element, VarType type, string &val) {
    if (!is_number(element) || !is_number(type)) return type;
    val = llvm_to_canonical(ctx, llvm_coerce(ctx, val, type, element), element);
    return canonical_type(element);
}

// Store `expr` (already evaluated to `val`) into an array element through
// `call` (push or set, whose argument list is completed here). The runtime
// retains the value, and releases it with the array if it owns its elements;
// a class returned at +1 by a call is handed to the array. A number is first
// converted to the element type, also in `val`.
static void emit_array_store(LLVMGenCtx &ctx, Expression *array, Expression *expr,
                             string &val, const string &call) {
    int value_kind = value_ref_kind(ctx, expr);
    int kind = stored_kind(ctx, array, expr);
    bool returned_class = value_kind == kElemClass && is_class_returning_call(ctx, expr);
    VarType et = expr->llvm_etype(ctx);
    if (value_kind == kElemOther)
        et = emit_element_number(ctx, resolve_expr_type(ctx, array).get_element_type().base_type, et, val);
    string val_i64 = val;
    if (et == VarType::DOUBLE || et == VarType::FLOAT) {
        val_i64 = ctx.fresh("elem.bitcast");
        ctx.out << "  " << val_i64 << " = bitcast double " << val << " to i64\n";
    }
    ctx.out << "  " << call << "i64 " << val_i64 << ", i64 " << kind << ")\n";
    if (returned_class && kind == kElemClass) emit_ref_release_i64(ctx, VarType::CLASS, val);
}

// Replace a struct value with a copy of another one.
static void emit_struct_assign(LLVMGenCtx &ctx, Expression *target, Expression *expr, const string &name) {
    vector<string> owners, values, old;
    auto fields = struct_receiver_fields(ctx, target, &owners);
    ctx.push_scope();
    auto source = struct_value_fields(ctx, expr, name);
    auto leaves = get_leaf_fields(name);
    // Releasing an old reference may destroy the source, so that comes last.
    for (auto &leaf : leaves) {
        values.push_back(ctx.fresh("assign.field"));
        ctx.out << "  " << values.back() << " = load " << llvm_type_str(leaf.type) << ", ptr " << source.at(leaf.path) << "\n";
        emit_ref_retain(ctx, leaf.type, values.back());
    }
    for (size_t i = 0; i < leaves.size(); ++i) {
        string type = llvm_type_str(leaves[i].type), ptr = fields.at(leaves[i].path);
        old.push_back(ctx.fresh("old.field"));
        ctx.out << "  " << old.back() << " = load " << type << ", ptr " << ptr << "\n";
        ctx.out << "  store " << type << " " << values[i] << ", ptr " << ptr << "\n";
    }
    for (size_t i = 0; i < leaves.size(); ++i) emit_ref_release(ctx, leaves[i].type, old[i]);
    ctx.pop_scope();
    release_class_owners(ctx, owners);
}

string Assign::llvm_rval(LLVMGenCtx& ctx) {
    const string& varname = _leftside->getVarName();
    if (!varname.empty() && ctx.const_vars.count(varname))
        throw CompileError(("cannot assign to constant: " + varname).c_str());

    auto* ai = dynamic_cast<ArrayIndex*>(_leftside);
    if (ai) {
        const string vname = indexed_variable(ai->getPointer());
        bool array_var = ctx.var_types.count(vname) && ctx.var_types[vname] == VarType::ARRAY;
        if (array_var || (ai->getPointer() && ai->getPointer()->llvm_declared_type(ctx) == VarType::ARRAY)) {
            string arr_ptr;
            if (array_var) {
                arr_ptr = ctx.fresh("arr.load");
                ctx.out << "  " << arr_ptr << " = load ptr, ptr " << ctx.vars[vname] << "\n";
            } else {
                string base = ai->getPointer()->llvm_rval(ctx);
                arr_ptr = ctx.fresh("arr.ptr");
                ctx.out << "  " << arr_ptr << " = inttoptr i64 " << base << " to ptr\n";
            }
            if (may_release(ctx, ai->getIndex()) || may_release(ctx, _expr))
                hold_ref(ctx, arr_ptr, VarType::ARRAY);
            string idx = ai->getIndex()->llvm_rval(ctx);
            string call = "call void @_dorothy_array_set(ptr " + arr_ptr + ", i64 " + idx + ", ";
            if (emit_struct_store(ctx, resolve_expr_type(ctx, ai), _expr, call)) return "0";
            string val = _expr->llvm_rval(ctx);
            emit_array_store(ctx, ai->getPointer(), _expr, val, call);
            return val;
        }
    }

    if (dynamic_cast<Variable *>(_leftside) || dynamic_cast<MemberAccess *>(_leftside)) {
        auto type = resolve_expr_type(ctx, _leftside);
        if (type.base_type == VarType::STRUCT) {
            emit_struct_assign(ctx, _leftside, _expr, type.type_name);
            return "0";
        }
    }

    vector<string> owners;
    string ptr;
    bool weak_field = false;
    auto member = dynamic_cast<MemberAccess *>(_leftside);
    auto receiver = member ? resolve_expr_type(ctx, member->getObject()) : TypeInfo{};
    if (member && receiver.base_type == VarType::STRUCT) {
        auto fields = struct_receiver_fields(ctx, member->getObject(), &owners);
        auto field = fields.find(member->getMember());
        if (field == fields.end()) throw CompileError("unknown assignment field");
        ptr = field->second;
    } else if (member && receiver.base_type == VarType::CLASS && g_class_defs.count(receiver.type_name)) {
        const auto &definition = g_class_defs.at(receiver.type_name);
        int field = definition.fieldIndex(member->getMember());
        if (field < 0) throw CompileError("unknown assignment field");
        weak_field = definition.fields[field].is_weak;
        string value = member->getObject()->llvm_rval(ctx);
        string object = ctx.fresh("assign.owner");
        ctx.out << "  " << object << " = inttoptr i64 " << value << " to ptr\n";
        ctx.out << "  call void @_dorothy_check_null(ptr " << object << ")\n";
        pin_class_owner(ctx, member->getObject(), object, owners);
        ptr = ctx.fresh("assign.field");
        ctx.out << "  " << ptr << " = getelementptr %class." << receiver.type_name
                << ", ptr " << object << ", i32 0, i32 " << (field + kClassFieldBase) << "\n";
    } else ptr = _leftside->llvm_lval(ctx);
    string val = _expr->llvm_rval(ctx);  // in canonical form
    VarType tgt_declared = _leftside->llvm_declared_type(ctx);
    if (tgt_declared == VarType::CLASS) {
        // Only a variable itself (not `v.field`) is checked here; fields are
        // checked by the null-safety pass.
        if (dynamic_cast<NullExp*>(_expr) && dynamic_cast<Variable*>(_leftside)) {
            if (!varname.empty() && ctx.class_var_nullable.count(varname) && !ctx.class_var_nullable[varname]) {
                throw CompileError(("cannot assign null to non-nullable variable: " + varname).c_str());
            }
        }
        string ptr_val = ctx.fresh("assign.ptr");
        ctx.out << "  " << ptr_val << " = inttoptr i64 " << val << " to ptr\n";
        bool rhs_is_new_or_returned = is_class_returning_call(ctx, _expr);
        string old_val = ctx.fresh("old.ptr");
        if (weak_field) {
            // A weak field keeps the memory, not the object, alive. A +1
            // value from a call is released once the field refers to it.
            ctx.out << "  call void @_dorothy_weak_retain(ptr " << ptr_val << ")\n";
            ctx.out << "  " << old_val << " = load ptr, ptr " << ptr << "\n";
            ctx.out << "  store ptr " << ptr_val << ", ptr " << ptr << "\n";
            ctx.out << "  call void @_dorothy_weak_release(ptr " << old_val << ")\n";
            if (rhs_is_new_or_returned)
                ctx.out << "  call void @_dorothy_release(ptr " << ptr_val << ")\n";
            release_class_owners(ctx, owners);
            return val;
        }
        if (!rhs_is_new_or_returned) {
            ctx.out << "  call void @_dorothy_retain(ptr " << ptr_val << ")\n";
        }
        ctx.out << "  " << old_val << " = load ptr, ptr " << ptr << "\n";
        ctx.out << "  store ptr " << ptr_val << ", ptr " << ptr << "\n";
        ctx.out << "  call void @_dorothy_release(ptr " << old_val << ")\n";
        release_class_owners(ctx, owners);
        return val;
    }
    if (tgt_declared == VarType::STRING || tgt_declared == VarType::ARRAY) {
        // Variables, class fields and struct fields own their value, also when
        // they are written through a pointer to that type. Any other slot is
        // untracked, so its value is pinned.
        auto variable = dynamic_cast<Variable *>(_leftside);
        bool owned = (variable && ctx.vars.count(varname) && ctx.var_types.count(varname) &&
                      ctx.var_types[varname] == tgt_declared) ||
                     (member && (receiver.base_type == VarType::CLASS ||
                                 receiver.base_type == VarType::STRUCT)) ||
                     dynamic_cast<Access *>(_leftside) || (ai && ai->getPointee());
        string ptr_val = ctx.fresh(tgt_declared == VarType::STRING ? "assign.str" : "assign.arr");
        ctx.out << "  " << ptr_val << " = inttoptr i64 " << val << " to ptr\n";
        emit_ref_retain(ctx, tgt_declared, ptr_val);
        if (owned) {
            string old_val = ctx.fresh(tgt_declared == VarType::STRING ? "old.str" : "old.arr");
            ctx.out << "  " << old_val << " = load ptr, ptr " << ptr << "\n";
            ctx.out << "  store ptr " << ptr_val << ", ptr " << ptr << "\n";
            emit_ref_release(ctx, tgt_declared, old_val);
        } else {
            ctx.out << "  store ptr " << ptr_val << ", ptr " << ptr << "\n";
        }
        release_class_owners(ctx, owners);
        return val;
    }
    pin_if_ref(ctx, _expr, val, tgt_declared);
    VarType src_canonical = _expr->llvm_etype(ctx);
    string tstr = llvm_type_str(tgt_declared);
    string store_val = llvm_coerce(ctx, val, src_canonical, tgt_declared);
    ctx.out << "  store " << tstr << " " << store_val << ", ptr " << ptr << "\n";
    release_class_owners(ctx, owners);
    if (tgt_declared == VarType::POINTER) return val;
    return llvm_to_canonical(ctx, store_val, tgt_declared);  // the value that the left side has now
}

// ===== Binary arithmetic =====

// The value of an integer literal, also of a negative one (`0 - n`).
static bool integer_literal(const Expression* e, long long& value) {
    if (auto number = dynamic_cast<const IntExp *>(e)) {
        value = number->getValue();
        return true;
    }
    auto difference = dynamic_cast<const SubExp *>(e);
    long long left, right;
    if (!difference || !integer_literal(difference->getLeft(), left) || !integer_literal(difference->getRight(), right)) return false;
    value = left - right;
    return true;
}

// Ends the program with a call of `panic` if the i1 `bad` is true.
static void emit_panic_if(LLVMGenCtx& ctx, const string& bad, const string& panic) {
    string error_label = ctx.freshLabel("check.failed"), ok_label = ctx.freshLabel("check.ok");
    ctx.out << "  br i1 " << bad << ", label %" << error_label << ", label %" << ok_label << "\n";
    ctx.startBlock(error_label);
    ctx.out << "  call void " << panic << "\n  unreachable\n";
    ctx.startBlock(ok_label);
}

// LLVM does not define a division by 0, or of the smallest integer by -1. The
// first ends the program, and the second wraps around as in the VM.
static string emit_division(LLVMGenCtx& ctx, const string& op, const string& l, const string& r, const Expression* divisor) {
    long long value;
    if (integer_literal(divisor, value) && value != 0 && value != -1) {
        string reg = ctx.fresh();
        ctx.out << "  " << reg << " = " << op << " i64 " << l << ", " << r << "\n";
        return reg;
    }
    string zero = ctx.fresh("div.zero"), negate = ctx.fresh("div.negate"), safe = ctx.fresh("div.by"),
           quotient = ctx.fresh("div"), negated = ctx.fresh("div.negated"), reg = ctx.fresh();
    ctx.out << "  " << zero << " = icmp eq i64 " << r << ", 0\n";
    emit_panic_if(ctx, zero, "@_dorothy_panic_division()");
    ctx.out << "  " << negate << " = icmp eq i64 " << r << ", -1\n"
            << "  " << safe << " = select i1 " << negate << ", i64 1, i64 " << r << "\n"
            << "  " << quotient << " = " << op << " i64 " << l << ", " << safe << "\n";
    if (op == "srem") return quotient; // the remainder is 0 for both 1 and -1
    ctx.out << "  " << negated << " = sub i64 0, " << l << "\n"
            << "  " << reg << " = select i1 " << negate << ", i64 " << negated << ", i64 " << quotient << "\n";
    return reg;
}

static string emitBinOp(LLVMGenCtx& ctx, Expression* left, Expression* right,
                        const string& iop, const string& fop) {
    string l = left->llvm_rval(ctx);
    string r = right->llvm_rval(ctx);
    VarType lt = left->llvm_etype(ctx);
    VarType rt = right->llvm_etype(ctx);
    VarType et = promote_canonical(lt, rt);
    if (et == VarType::DOUBLE) {
        if (lt != VarType::DOUBLE) l = llvm_promote_to_double(ctx, l, lt);
        if (rt != VarType::DOUBLE) r = llvm_promote_to_double(ctx, r, rt);
        string reg = ctx.fresh();
        ctx.out << "  " << reg << " = " << fop << " double " << l << ", " << r << "\n";
        return reg;
    }
    if (iop == "sdiv" || iop == "srem") return emit_division(ctx, iop, l, r, right);
    string reg = ctx.fresh();
    ctx.out << "  " << reg << " = " << iop << " i64 " << l << ", " << r << "\n";
    return reg;
}

// Addresses are counted in elements, as in C, and here they are numbers of bytes.
static string emit_pointer_arithmetic(LLVMGenCtx& ctx, const PointerArithmetic& pointers, Expression* left,
                                      Expression* right, const string& op) {
    int size = pointers.bytes ? 1 : byte_size(pointers.element.base_type);
    auto scaled = [&](const string& count) {
        if (size == 1) return count;
        string bytes = ctx.fresh("offset");
        ctx.out << "  " << bytes << " = mul i64 " << count << ", " << size << "\n";
        return bytes;
    };
    string l = left->llvm_rval(ctx), r = right->llvm_rval(ctx);
    if (pointers.kind == PointerArithmetic::LEFT) r = scaled(r);
    if (pointers.kind == PointerArithmetic::RIGHT) l = scaled(l);
    string result = ctx.fresh();
    ctx.out << "  " << result << " = " << op << " i64 " << l << ", " << r << "\n";
    if (pointers.kind != PointerArithmetic::DIFFERENCE || size == 1) return result;
    string count = ctx.fresh("distance");
    ctx.out << "  " << count << " = sdiv i64 " << result << ", " << size << "\n";
    return count;
}

string AddExp::llvm_rval(LLVMGenCtx& ctx) {
    if (pointers.kind != PointerArithmetic::NONE) return emit_pointer_arithmetic(ctx, pointers, _left, _right, "add");
    VarType lt = _left->llvm_etype(ctx);
    VarType rt = _right->llvm_etype(ctx);
    if (lt == VarType::STRING || rt == VarType::STRING) {
        string l = _left->llvm_rval(ctx);
        hold_across(ctx, _left, l, _right);
        string r = _right->llvm_rval(ctx);
        string l_ptr = ctx.fresh("str.l");
        string r_ptr = ctx.fresh("str.r");
        ctx.out << "  " << l_ptr << " = inttoptr i64 " << l << " to ptr\n";
        ctx.out << "  " << r_ptr << " = inttoptr i64 " << r << " to ptr\n";
        string res_ptr = ctx.fresh("str.concat");
        ctx.out << "  " << res_ptr << " = call ptr @_dorothy_str_concat(ptr " << l_ptr << ", ptr " << r_ptr << ")\n";
        track_str_temp(ctx, res_ptr);
        string res_i64 = ctx.fresh("str.concat.i64");
        ctx.out << "  " << res_i64 << " = ptrtoint ptr " << res_ptr << " to i64\n";
        return res_i64;
    }
    return emitBinOp(ctx, _left, _right, "add", "fadd");
}

string SubExp::llvm_rval(LLVMGenCtx& ctx) {
    if (pointers.kind != PointerArithmetic::NONE) return emit_pointer_arithmetic(ctx, pointers, _left, _right, "sub");
    const VarType type = _right->llvm_etype(ctx);
    if (negates && promote_canonical(VarType::LONG, type) == VarType::DOUBLE) {
        string value = _right->llvm_rval(ctx);
        if (type != VarType::DOUBLE) value = llvm_promote_to_double(ctx, value, type);
        string reg = ctx.fresh();
        ctx.out << "  " << reg << " = fneg double " << value << "\n";
        return reg;
    }
    return emitBinOp(ctx, _left, _right, "sub", "fsub");
}

string MulExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitBinOp(ctx, _left, _right, "mul", "fmul");
}

string DivExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitBinOp(ctx, _left, _right, "sdiv", "fdiv");
}

string ModExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitBinOp(ctx, _left, _right, "srem", "frem");
}

// ===== Comparison operators =====

static string emitCmp(LLVMGenCtx& ctx, Expression* left, Expression* right,
                      const string& ipred, const string& fpred) {
    string l = left->llvm_rval(ctx);
    own_class_temporary(ctx, left, l);
    hold_across(ctx, left, l, right);
    string r = right->llvm_rval(ctx);
    own_class_temporary(ctx, right, r);
    VarType lt = left->llvm_etype(ctx);
    VarType rt = right->llvm_etype(ctx);
    VarType et = promote_canonical(lt, rt);
    string cmp = ctx.fresh("cmp");
    string reg = ctx.fresh();
    if (et == VarType::STRING && !dynamic_cast<NullExp *>(left) && !dynamic_cast<NullExp *>(right)) {
        string l_ptr = ctx.fresh("str.cmp.l");
        string r_ptr = ctx.fresh("str.cmp.r");
        ctx.out << "  " << l_ptr << " = inttoptr i64 " << l << " to ptr\n";
        ctx.out << "  " << r_ptr << " = inttoptr i64 " << r << " to ptr\n";
        string diff = ctx.fresh("str.diff");
        ctx.out << "  " << diff << " = call i32 @_dorothy_str_cmp(ptr " << l_ptr << ", ptr " << r_ptr << ")\n";
        ctx.out << "  " << cmp << " = icmp " << ipred << " i32 " << diff << ", 0\n";
    } else if (et == VarType::DOUBLE) {
        if (lt != VarType::DOUBLE) l = llvm_promote_to_double(ctx, l, lt);
        if (rt != VarType::DOUBLE) r = llvm_promote_to_double(ctx, r, rt);
        ctx.out << "  " << cmp << " = fcmp " << fpred << " double " << l << ", " << r << "\n";
    } else {
        ctx.out << "  " << cmp << " = icmp " << ipred << " i64 " << l << ", " << r << "\n";
    }
    ctx.out << "  " << reg << " = zext i1 " << cmp << " to i64\n";
    return reg;
}

string LogicalExp::llvm_rval(LLVMGenCtx& ctx) {
    string left = emit_truth(ctx, _left);
    string result = ctx.fresh("logical");
    if (_op == NOT) {
        string inverted = ctx.fresh("not");
        ctx.out << "  " << inverted << " = xor i1 " << left << ", true\n";
        ctx.out << "  " << result << " = zext i1 " << inverted << " to i64\n";
        return result;
    }
    string slot = ctx.fresh("logical.slot");
    string right_label = ctx.freshLabel("logical.right"), end_label = ctx.freshLabel("logical.end");
    ctx.allocas() << "  " << slot << " = alloca i1\n";
    ctx.out << "  store i1 " << left << ", ptr " << slot << "\n";
    ctx.out << "  br i1 " << left << ", label %" << (_op == AND ? right_label : end_label)
            << ", label %" << (_op == AND ? end_label : right_label) << "\n";
    ctx.startBlock(right_label);
    // The right side may not run, so its temporaries cannot outlive this block.
    RefTempScope temps(ctx);
    string right = emit_truth(ctx, _right);
    ctx.out << "  store i1 " << right << ", ptr " << slot << "\n";
    temps.flush();
    ctx.out << "  br label %" << end_label << "\n";
    ctx.startBlock(end_label);
    string value = ctx.fresh("logical.value");
    ctx.out << "  " << value << " = load i1, ptr " << slot << "\n";
    ctx.out << "  " << result << " = zext i1 " << value << " to i64\n";
    return result;
}

string QuantifierExp::llvm_rval(LLVMGenCtx& ctx) {
    string low = _low->llvm_rval(ctx), high = _high->llvm_rval(ctx);
    string slot = ctx.fresh("quantifier"), result_slot = ctx.fresh("quantifier.slot");
    string cond = ctx.freshLabel("quantifier.cond"), body = ctx.freshLabel("quantifier.body");
    string next = ctx.freshLabel("quantifier.next"), decided = ctx.freshLabel("quantifier.decided");
    string end = ctx.freshLabel("quantifier.end");
    ctx.allocas() << "  " << slot << " = alloca i64\n  " << result_slot << " = alloca i64\n";
    ctx.vars[id] = slot;
    ctx.var_types[id] = VarType::LONG;
    ctx.out << "  store i64 " << low << ", ptr " << slot << "\n"
            << "  store i64 " << all << ", ptr " << result_slot << "\n"
            << "  br label %" << cond << "\n";
    ctx.startBlock(cond);
    string now = ctx.fresh("quantifier.now"), inside = ctx.fresh("quantifier.inside");
    ctx.out << "  " << now << " = load i64, ptr " << slot << "\n"
            << "  " << inside << " = icmp slt i64 " << now << ", " << high << "\n"
            << "  br i1 " << inside << ", label %" << body << ", label %" << end << "\n";
    ctx.startBlock(body);
    RefTempScope temps(ctx);
    string holds = emit_truth(ctx, _body);
    temps.flush();
    ctx.out << "  br i1 " << holds << ", label %" << (all ? next : decided) << ", label %" << (all ? decided : next) << "\n";
    ctx.startBlock(next);
    string more = ctx.fresh("quantifier.more");
    ctx.out << "  " << more << " = add i64 " << now << ", 1\n"
            << "  store i64 " << more << ", ptr " << slot << "\n"
            << "  br label %" << cond << "\n";
    ctx.startBlock(decided);
    ctx.out << "  store i64 " << !all << ", ptr " << result_slot << "\n  br label %" << end << "\n";
    ctx.startBlock(end);
    string result = ctx.fresh("quantifier.value");
    ctx.out << "  " << result << " = load i64, ptr " << result_slot << "\n";
    return result;
}

string EQExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "eq",  "oeq");
}
string NEExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "ne",  "une");
}
string LTExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "slt", "olt");
}
string LEExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "sle", "ole");
}
string GTExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "sgt", "ogt");
}
string GEExp::llvm_rval(LLVMGenCtx& ctx) {
    return emitCmp(ctx, _left, _right, "sge", "oge");
}

// ===== IntExp =====

string IntExp::llvm_rval(LLVMGenCtx& ctx) { return to_string(_int_val); }

// ===== MemberAccess =====

static string resolve_struct_var(LLVMGenCtx& ctx, const string& varname) {
    // "$this" resolves to the actual struct variable name
    return (varname == "$this" && !ctx.this_var.empty()) ? ctx.this_var : varname;
}

static VarType member_field_type(LLVMGenCtx& ctx, const string& varname,
                                  const string& path) {
    string resolved = resolve_struct_var(ctx, varname);
    auto sit = ctx.struct_var_types.find(resolved);
    if (sit == ctx.struct_var_types.end())
        throw CompileError(("not a struct variable: " + resolved).c_str());
    return resolve_path_field_type(sit->second, path);
}

string MemberAccess::llvm_rval(LLVMGenCtx& ctx) {
    if (_member == "length" || _member == "size") {
        auto* var_expr_check = dynamic_cast<Variable*>(_object);
        if (var_expr_check && ctx.var_types.count(var_expr_check->getVarName()) && ctx.var_types[var_expr_check->getVarName()] == VarType::ARRAY) {
            string loaded = ctx.fresh("arr.ptr");
            ctx.out << "  " << loaded << " = load ptr, ptr " << ctx.vars[var_expr_check->getVarName()] << "\n";
            string res = ctx.fresh("arr.len");
            ctx.out << "  " << res << " = call i64 @_dorothy_array_size(ptr " << loaded << ")\n";
            return res;
        } else if (_object->llvm_declared_type(ctx) == VarType::ARRAY) {
            string obj_i64 = _object->llvm_rval(ctx);
            string arr_ptr = ctx.fresh("arr.ptr");
            ctx.out << "  " << arr_ptr << " = inttoptr i64 " << obj_i64 << " to ptr\n";
            string res = ctx.fresh("arr.len");
            ctx.out << "  " << res << " = call i64 @_dorothy_array_size(ptr " << arr_ptr << ")\n";
            return res;
        }
    }

    string cname = resolve_expr_class_name(ctx, _object);
    if (!cname.empty() && g_class_defs.count(cname)) {
        string obj_ptr;
        auto* this_expr = dynamic_cast<ThisExpr*>(_object);
        auto* var_expr = dynamic_cast<Variable*>(_object);
        if (this_expr || (var_expr && (var_expr->getVarName() == "$this" || var_expr->getVarName() == "this"))) {
            obj_ptr = ctx.this_ptr_reg;
        } else if (var_expr && ctx.class_var_types.count(var_expr->getVarName())) {
            const string& varname = var_expr->getVarName();
            string loaded = ctx.fresh("obj.ptr");
            ctx.out << "  " << loaded << " = load ptr, ptr " << ctx.vars[varname] << "\n";
            obj_ptr = loaded;
        } else {
            string obj_i64 = _object->llvm_rval(ctx);
            own_class_temporary(ctx, _object, obj_i64);
            obj_ptr = ctx.fresh("obj.ptr");
            ctx.out << "  " << obj_ptr << " = inttoptr i64 " << obj_i64 << " to ptr\n";
        }
        ctx.out << "  call void @_dorothy_check_null(ptr " << obj_ptr << ")\n";

        const auto& cdef = g_class_defs[cname];
        int fidx = cdef.fieldIndex(_member);
        if (fidx < 0) throw CompileError(("no field '" + _member + "' in class " + cname).c_str());
        VarType ftype = cdef.fields[fidx].type;
        if (cdef.fields[fidx].type == VarType::STRUCT)
            throw CompileError("struct fields must be accessed or assigned field-by-field");
        string fptr = ctx.fresh("field.ptr");
        ctx.out << "  " << fptr << " = getelementptr %class." << cname
                << ", ptr " << obj_ptr << ", i32 0, i32 " << (fidx + kClassFieldBase) << "\n";
        if (ftype == VarType::CLASS || ftype == VarType::STRING || ftype == VarType::ARRAY || ftype == VarType::POINTER) {
            string reg = ctx.fresh("field.ptr");
            ctx.out << "  " << reg << " = load ptr, ptr " << fptr << "\n";
            if (cdef.fields[fidx].is_weak) {
                // A weak field reads null once its object has been destroyed.
                string live = ctx.fresh("field.weak");
                ctx.out << "  " << live << " = call ptr @_dorothy_weak_load(ptr " << reg << ")\n";
                reg = live;
            }
            string r_i64 = ctx.fresh("field.i64");
            ctx.out << "  " << r_i64 << " = ptrtoint ptr " << reg << " to i64\n";
            return r_i64;
        }
        string tstr = llvm_type_str(ftype);
        string reg = ctx.fresh(cname + "_" + _member);
        ctx.out << "  " << reg << " = load " << tstr << ", ptr " << fptr << "\n";
        return llvm_to_canonical(ctx, reg, ftype);
    }

    auto object = resolve_expr_type(ctx, _object);
    if (object.base_type != VarType::STRUCT)
        throw CompileError(("cannot access field '" + _member + "' on a primitive receiver").c_str());
    auto fields = struct_receiver_fields(ctx, _object);
    auto pointer = fields.find(_member);
    if (pointer == fields.end())
        throw CompileError(("struct field '" + _member + "' is a struct type and cannot be used as a primitive value").c_str());
    VarType ftype = resolve_expr_type(ctx, this).base_type;
    string reg = ctx.fresh("struct.field");
    ctx.out << "  " << reg << " = load " << llvm_type_str(ftype) << ", ptr " << pointer->second << "\n";
    if (ftype == VarType::CLASS || ftype == VarType::STRING || ftype == VarType::ARRAY || ftype == VarType::POINTER) {
        string value = ctx.fresh("field.i64");
        ctx.out << "  " << value << " = ptrtoint ptr " << reg << " to i64\n";
        return value;
    }
    return llvm_to_canonical(ctx, reg, ftype);
}

string MemberAccess::llvm_lval(LLVMGenCtx& ctx) {
    string cname = resolve_expr_class_name(ctx, _object);
    if (!cname.empty() && g_class_defs.count(cname)) {
        string obj_ptr;
        auto* this_expr = dynamic_cast<ThisExpr*>(_object);
        auto* var_expr = dynamic_cast<Variable*>(_object);
        if (this_expr || (var_expr && (var_expr->getVarName() == "$this" || var_expr->getVarName() == "this"))) {
            obj_ptr = ctx.this_ptr_reg;
        } else if (var_expr && ctx.class_var_types.count(var_expr->getVarName())) {
            const string& varname = var_expr->getVarName();
            string loaded = ctx.fresh("obj.ptr");
            ctx.out << "  " << loaded << " = load ptr, ptr " << ctx.vars[varname] << "\n";
            obj_ptr = loaded;
        } else {
            string obj_i64 = _object->llvm_rval(ctx);
            own_class_temporary(ctx, _object, obj_i64);
            obj_ptr = ctx.fresh("obj.ptr");
            ctx.out << "  " << obj_ptr << " = inttoptr i64 " << obj_i64 << " to ptr\n";
        }
        ctx.out << "  call void @_dorothy_check_null(ptr " << obj_ptr << ")\n";

        const auto& cdef = g_class_defs[cname];
        int fidx = cdef.fieldIndex(_member);
        if (fidx < 0) throw CompileError(("no field '" + _member + "' in class " + cname).c_str());
        if (cdef.fields[fidx].type == VarType::STRUCT)
            throw CompileError("struct fields must be accessed or assigned field-by-field");
        string fptr = ctx.fresh("field.ptr");
        ctx.out << "  " << fptr << " = getelementptr %class." << cname
                << ", ptr " << obj_ptr << ", i32 0, i32 " << (fidx + kClassFieldBase) << "\n";
        return fptr;
    }

    auto object = resolve_expr_type(ctx, _object);
    if (object.base_type != VarType::STRUCT)
        throw CompileError(("cannot access field '" + _member + "' on a primitive receiver").c_str());
    auto fields = struct_receiver_fields(ctx, _object);
    auto pointer = fields.find(_member);
    if (pointer == fields.end())
        throw CompileError(("struct field '" + _member + "' is a struct type; assign field-by-field").c_str());
    return pointer->second;
}

VarType MemberAccess::llvm_declared_type(LLVMGenCtx& ctx) const {
    return resolve_expr_type(ctx, this).base_type;
}

VarType MemberAccess::llvm_etype(LLVMGenCtx& ctx) const {
    return canonical_type(llvm_declared_type(ctx));
}

// ===== ThisExpr =====

string ThisExpr::llvm_rval(LLVMGenCtx& ctx) {
    if (!ctx.this_ptr_reg.empty()) {
        string r = ctx.fresh("this.i64");
        ctx.out << "  " << r << " = ptrtoint ptr " << ctx.this_ptr_reg << " to i64\n";
        return r;
    }
    throw CompileError("'this' cannot be used as a standalone rvalue in this context");
}

string ThisExpr::llvm_lval(LLVMGenCtx& ctx) {
    throw CompileError("'this' cannot be used as a standalone lvalue");
}

// ===== FloatExp =====

string FloatExp::llvm_rval(LLVMGenCtx& ctx) {
    // Exact IEEE-754 hex literals stay valid even for integral values such as 2.0.
    std::uint64_t bits;
    std::memcpy(&bits, &_float_val, sizeof(bits));
    std::ostringstream literal;
    literal << "0x" << std::uppercase << std::hex << std::setw(16) << std::setfill('0') << bits;
    string reg = ctx.fresh("flit");
    ctx.out << "  " << reg << " = fadd double 0.0, " << literal.str() << "\n";
    return reg;
}

// ===== Variable =====

VarType Variable::llvm_declared_type(LLVMGenCtx& ctx) const {
    if (ctx.class_var_types.count(_id)) return VarType::CLASS;
    auto it = ctx.var_types.find(_id);
    return (it != ctx.var_types.end()) ? it->second : VarType::LONG;
}

string Variable::llvm_rval(LLVMGenCtx& ctx) {
    auto it = ctx.vars.find(_id);
    if (it == ctx.vars.end()) {
        if (ctx.struct_var_types.count(_id))
            throw CompileError(("struct variable cannot be used as a value: " + _id).c_str());
        if (_id == "$this" || _id == "this") {
            if (!ctx.this_ptr_reg.empty()) {
                string r = ctx.fresh("this.i64");
                ctx.out << "  " << r << " = ptrtoint ptr " << ctx.this_ptr_reg << " to i64\n";
                return r;
            }
        }
        throw CompileError(("undefined variable: " + _id).c_str());
    }
    VarType declared = llvm_declared_type(ctx);
    if (declared == VarType::CLASS || declared == VarType::STRING || declared == VarType::ARRAY || declared == VarType::POINTER) {
        string reg = ctx.fresh(_id + ".ptr");
        ctx.out << "  " << reg << " = load ptr, ptr " << it->second << "\n";
        string int_reg = ctx.fresh(_id + ".i64");
        ctx.out << "  " << int_reg << " = ptrtoint ptr " << reg << " to i64\n";
        return int_reg;
    }
    string tstr = llvm_type_str(declared);
    string reg = ctx.fresh(_id);
    ctx.out << "  " << reg << " = load " << tstr << ", ptr " << it->second << "\n";
    return llvm_to_canonical(ctx, reg, declared);
}

string Variable::llvm_lval(LLVMGenCtx& ctx) {
    auto it = ctx.vars.find(_id);
    if (it == ctx.vars.end()) {
        if (ctx.struct_var_types.count(_id))
            throw CompileError(("struct variable cannot be used as a value: " + _id).c_str());
        throw CompileError(("undefined variable: " + _id).c_str());
    }
    return it->second;
}

// ===== ArrayIndex =====

// Ends the program if `value` is not an index of the fixed array `array`.
static void emit_bounds_check(LLVMGenCtx& ctx, const string& array, const Expression* index, const string& value) {
    int length = ctx.array_lengths.at(array);
    long long literal;
    if (integer_literal(index, literal) && literal >= 0 && literal < length) return;
    string bad = ctx.fresh("out.of.bounds");
    ctx.out << "  " << bad << " = icmp uge i64 " << value << ", " << length << "\n"; // unsigned: also below 0
    emit_panic_if(ctx, bad, "@_dorothy_panic_bounds(i64 " + value + ")");
}

VarType ArrayIndex::llvm_declared_type(LLVMGenCtx& ctx) const {
    if (_has_pointee) return _pointee.base_type;
    if (_pointer->llvm_declared_type(ctx) == VarType::POINTER) return VarType::LONG;
    auto indexed = resolve_expr_type(ctx, _pointer);
    if (indexed.base_type == VarType::ARRAY) return indexed.get_element_type().base_type;
    // Indexing a string reads a byte, whatever an array of the same name held.
    if (indexed.base_type == VarType::STRING) return VarType::CHAR;
    auto it = ctx.array_elem_types.find(indexed_variable(_pointer));
    if (it != ctx.array_elem_types.end()) return it->second;
    return VarType::CHAR;
}

VarType ArrayIndex::llvm_etype(LLVMGenCtx& ctx) const {
    return canonical_type(llvm_declared_type(ctx));
}

string ArrayIndex::llvm_rval(LLVMGenCtx& ctx) {
    if (llvm_declared_type(ctx) == VarType::STRUCT)
        throw CompileError("a struct in an array cannot be used as a primitive value");
    const string varname = indexed_variable(_pointer);
    if (ctx.var_types.count(varname) && ctx.var_types[varname] == VarType::ARRAY) {
        string loaded_arr = ctx.fresh("arr.load");
        ctx.out << "  " << loaded_arr << " = load ptr, ptr " << ctx.vars[varname] << "\n";
        if (may_release(ctx, _index)) hold_ref(ctx, loaded_arr, VarType::ARRAY);
        string idx = _index->llvm_rval(ctx);
        string raw_val = ctx.fresh("arr.get");
        ctx.out << "  " << raw_val << " = call i64 @_dorothy_array_get(ptr " << loaded_arr << ", i64 " << idx << ")\n";
        VarType elem_type = llvm_declared_type(ctx);
        if (elem_type == VarType::DOUBLE || elem_type == VarType::FLOAT) {
            string dbl_reg = ctx.fresh("get.dbl");
            ctx.out << "  " << dbl_reg << " = bitcast i64 " << raw_val << " to double\n";
            return dbl_reg;
        }
        return raw_val;
    }
    if (_pointer->llvm_declared_type(ctx) == VarType::ARRAY) {
        string base = _pointer->llvm_rval(ctx);
        hold_across(ctx, _pointer, base, _index);
        string arr_ptr = ctx.fresh("arr.ptr");
        ctx.out << "  " << arr_ptr << " = inttoptr i64 " << base << " to ptr\n";
        string idx = _index->llvm_rval(ctx);
        string raw_val = ctx.fresh("arr.get");
        ctx.out << "  " << raw_val << " = call i64 @_dorothy_array_get(ptr " << arr_ptr << ", i64 " << idx << ")\n";
        VarType elem_type = llvm_declared_type(ctx);
        if (elem_type == VarType::DOUBLE || elem_type == VarType::FLOAT) {
            string dbl_reg = ctx.fresh("get.dbl");
            ctx.out << "  " << dbl_reg << " = bitcast i64 " << raw_val << " to double\n";
            return dbl_reg;
        }
        return raw_val;
    }

    VarType elem_type = llvm_declared_type(ctx);
    string tstr = llvm_type_str(elem_type);
    string arr_ptr;
    auto it = ctx.array_data_ptrs.find(varname);
    if (it != ctx.array_data_ptrs.end()) {
        arr_ptr = it->second;
    } else {
        string base = _pointer->llvm_rval(ctx);
        hold_across(ctx, _pointer, base, _index);
        arr_ptr = ctx.fresh("arr.ptr");
        ctx.out << "  " << arr_ptr << " = inttoptr i64 " << base << " to ptr\n";
    }
    string idx = _index->llvm_rval(ctx);
    if (it != ctx.array_data_ptrs.end()) emit_bounds_check(ctx, varname, _index, idx);
    string elem_ptr = ctx.fresh("elem.ptr");
    ctx.out << "  " << elem_ptr << " = getelementptr " << tstr << ", ptr " << arr_ptr
            << ", i64 " << idx << "\n";
    string loaded = ctx.fresh();
    ctx.out << "  " << loaded << " = load " << tstr << ", ptr " << elem_ptr << "\n";
    // An element of a fixed array is a `char` like a variable; a byte of a string is 0 to 255.
    bool fixed_array = it != ctx.array_data_ptrs.end();
    if (_has_pointee || fixed_array || is_float_type(elem_type)) return llvm_to_canonical(ctx, loaded, elem_type);
    if (elem_type == VarType::CHAR) {
        string reg = ctx.fresh("zext");
        ctx.out << "  " << reg << " = zext i8 " << loaded << " to i64\n";
        return reg;
    }
    if (elem_type != VarType::LONG) {
        string reg = ctx.fresh("sext");
        ctx.out << "  " << reg << " = sext " << tstr << " " << loaded << " to i64\n";
        return reg;
    }
    return loaded;
}

string ArrayIndex::llvm_lval(LLVMGenCtx& ctx) {
    VarType elem_type = llvm_declared_type(ctx);
    if (elem_type == VarType::STRUCT) throw CompileError("cannot take the address of a struct in an array");
    // The null-safety pass reports this with a location. The value of a dynamic
    // array is the address of its header, not of its elements.
    if (!_has_pointee && _pointer->llvm_declared_type(ctx) == VarType::ARRAY)
        throw CompileError("cannot take the address of an element of a dynamic array");
    string tstr = llvm_type_str(elem_type);
    const string varname = indexed_variable(_pointer);
    string arr_ptr;
    auto it = ctx.array_data_ptrs.find(varname);
    if (it != ctx.array_data_ptrs.end()) {
        arr_ptr = it->second;
    } else {
        string base = _pointer->llvm_rval(ctx);
        arr_ptr = ctx.fresh("arr.ptr");
        ctx.out << "  " << arr_ptr << " = inttoptr i64 " << base << " to ptr\n";
    }
    string idx = _index->llvm_rval(ctx);
    if (it != ctx.array_data_ptrs.end()) emit_bounds_check(ctx, varname, _index, idx);
    string elem_ptr = ctx.fresh("elem.ptr");
    ctx.out << "  " << elem_ptr << " = getelementptr " << tstr << ", ptr " << arr_ptr
            << ", i64 " << idx << "\n";
    return elem_ptr;
}

// ===== Address =====

string Address::llvm_rval(LLVMGenCtx& ctx) {
    string ptr = _exp->llvm_lval(ctx);
    string reg = ctx.fresh();
    ctx.out << "  " << reg << " = ptrtoint ptr " << ptr << " to i64\n";
    return reg;
}

// ===== RightSide =====

string RightSide::llvm_rval(LLVMGenCtx& ctx) { return "0"; }

// ===== Access =====

string Access::llvm_rval(LLVMGenCtx& ctx) {
    string addr = _rightside->llvm_rval(ctx);
    string ptr = ctx.fresh("ptr");
    string reg = ctx.fresh();
    ctx.out << "  " << ptr << " = inttoptr i64 " << addr << " to ptr\n";
    ctx.out << "  " << reg << " = load " << llvm_type_str(_pointee.base_type) << ", ptr " << ptr << "\n";
    return llvm_to_canonical(ctx, reg, _pointee.base_type);
}

string Access::llvm_lval(LLVMGenCtx& ctx) {
    string addr = _rightside->llvm_rval(ctx);
    string ptr = ctx.fresh("ptr");
    ctx.out << "  " << ptr << " = inttoptr i64 " << addr << " to ptr\n";
    return ptr;
}

// ===== CallFuncExp =====

string CallFuncExp::llvm_rval(LLVMGenCtx& ctx) {
    if (ctx.func_return_struct.count(_id))
        throw CompileError(("struct-returning function result must be assigned to a struct variable: " + _id).c_str());
    // C-imported function: use correct signature with C arg promotions
    if (auto c_function = called_c_function(ctx, _id))
        return emitCImportedCall(ctx, _id, *c_function, _args, location);
    string return_type = program_result_type(ctx, _id);
    string reg = emit_program_call(ctx, _id, return_type, _args, location);
    if (return_type == "ptr") return llvm_to_canonical(ctx, reg, VarType::POINTER);
    if (ctx.func_return_string.count(_id)) track_str_temp_i64(ctx, reg);
    if (ctx.func_return_array.count(_id)) track_temp_i64(ctx, reg, VarType::ARRAY);
    return reg;
}

// ===== ClassInit =====

string ClassInit::llvm_rval(LLVMGenCtx& ctx) {
    if (!g_class_defs.count(_class_name))
        throw CompileError(("undefined class: " + _class_name).c_str());
    const auto& cdef = g_class_defs[_class_name];

    // Allocate memory via malloc
    string size_ptr = ctx.fresh("size.ptr");
    ctx.out << "  " << size_ptr << " = getelementptr %class." << _class_name << ", ptr null, i32 1\n";
    string size_i64 = ctx.fresh("size.i64");
    ctx.out << "  " << size_i64 << " = ptrtoint ptr " << size_ptr << " to i64\n";
    string raw_mem = ctx.fresh("raw.inst");
    ctx.out << "  " << raw_mem << " = call ptr @malloc(i64 " << size_i64 << ")\n";

    // Store vtable pointer into slot 0
    string vtable_gep = ctx.fresh("vtable.slot");
    ctx.out << "  " << vtable_gep << " = getelementptr %class." << _class_name
            << ", ptr " << raw_mem << ", i32 0, i32 0\n";
    ctx.out << "  store ptr @vtable." << _class_name << ", ptr " << vtable_gep << "\n";

    // Store initial reference count = 1 into slot 1
    string ref_slot = ctx.fresh("ref.slot");
    ctx.out << "  " << ref_slot << " = getelementptr %class." << _class_name
            << ", ptr " << raw_mem << ", i32 0, i32 1\n";
    ctx.out << "  store i64 1, ptr " << ref_slot << "\n";

    // Weak reference count = 1 into slot 2 (held by the strong references)
    string weak_slot = ctx.fresh("weak.slot");
    ctx.out << "  " << weak_slot << " = getelementptr %class." << _class_name
            << ", ptr " << raw_mem << ", i32 0, i32 2\n";
    ctx.out << "  store i64 1, ptr " << weak_slot << "\n";

    // Initialize fields to 0 (starting at slot kClassFieldBase)
    for (int fi = 0; fi < (int)cdef.fields.size(); fi++) {
        string fptr = ctx.fresh("init.fptr");
        string tstr = llvm_type_str(cdef.fields[fi].type);
        ctx.out << "  " << fptr << " = getelementptr %class." << _class_name
                << ", ptr " << raw_mem << ", i32 0, i32 " << (fi + kClassFieldBase) << "\n";
        if (cdef.fields[fi].type == VarType::STRUCT) {
            const string &name = cdef.fields[fi].struct_name;
            string layout = struct_storage_type(name);
            string end = ctx.fresh("struct.end");
            string size = ctx.fresh("struct.size");
            string storage = ctx.fresh("struct.storage");
            ctx.out << "  " << end << " = getelementptr " << layout << ", ptr null, i32 1\n";
            ctx.out << "  " << size << " = ptrtoint ptr " << end << " to i64\n";
            ctx.out << "  " << storage << " = call ptr @malloc(i64 " << size << ")\n";
            ctx.out << "  store ptr " << storage << ", ptr " << fptr << "\n";
            auto leaves = get_leaf_fields(name);
            for (size_t i = 0; i < leaves.size(); ++i) {
                string pointer = ctx.fresh("struct.init.field");
                string type = llvm_type_str(leaves[i].type);
                ctx.out << "  " << pointer << " = getelementptr " << layout << ", ptr " << storage
                        << ", i32 0, i32 " << i << "\n";
                string zero = is_float_type(leaves[i].type) ? "0.0" : type == "ptr" ? "null" : "0";
                ctx.out << "  store " << type << " " << zero << ", ptr " << pointer << "\n";
            }
        } else if (is_float_type(cdef.fields[fi].type)) {
            ctx.out << "  store " << tstr << " 0.0, ptr " << fptr << "\n";
        } else if (cdef.fields[fi].type == VarType::CLASS || cdef.fields[fi].type == VarType::STRING || cdef.fields[fi].type == VarType::ARRAY || cdef.fields[fi].type == VarType::POINTER) {
            ctx.out << "  store ptr null, ptr " << fptr << "\n";
        } else {
            ctx.out << "  store " << tstr << " 0, ptr " << fptr << "\n";
        }
    }

    // Call constructor if exists
    if (cdef.constructor) {
        vector<pair<string, string>> ctor_args;
        ctor_args.push_back({"ptr", raw_mem});
        for (int i = 0; i < (int)_args.size(); i++) {
            if (i < (int)cdef.constructor->params.size() && cdef.constructor->params[i].second == VarType::STRUCT) {
                add_struct_argument(ctx, _args, i, cdef.constructor->param_decls.at(i)->getStructName(), ctor_args);
                continue;
            }
            string aval = _args[i]->llvm_rval(ctx);
            own_class_temporary(ctx, _args[i], aval);
            hold_argument(ctx, _args, i, aval);
            VarType ac = _args[i]->llvm_etype(ctx);
            if (i < (int)cdef.constructor->params.size()) {
                VarType pt = cdef.constructor->params[i].second;
                pin_if_ref(ctx, _args[i], aval, pt);
                if (pt == VarType::CLASS || pt == VarType::STRING || pt == VarType::ARRAY || pt == VarType::POINTER) {
                    string r = ctx.fresh("ctor.ptr");
                    ctx.out << "  " << r << " = inttoptr i64 " << aval << " to ptr\n";
                    ctor_args.push_back({"ptr", r});
                } else {
                    aval = llvm_coerce(ctx, aval, ac, pt);
                    ctor_args.push_back({llvm_type_str(pt), aval});
                }
            } else {
                ctor_args.push_back({"i64", aval});
            }
        }
        emit_call_site(ctx, _class_name, location);
        ctx.out << "  call void @" << _class_name << ".constructor(";
        for (int i = 0; i < (int)ctor_args.size(); i++) {
            if (i > 0) ctx.out << ", ";
            ctx.out << ctor_args[i].first << " " << ctor_args[i].second;
        }
        ctx.out << ")\n";
    }

    // Return instance pointer as i64 (canonical)
    string ret_i64 = ctx.fresh("inst.i64");
    ctx.out << "  " << ret_i64 << " = ptrtoint ptr " << raw_mem << " to i64\n";
    return ret_i64;
}

// ===== ArrayLiteralExp =====

string ArrayLiteralExp::llvm_rval(LLVMGenCtx& ctx) {
    int count = (int)_elements.size();
    int cap = count == 0 || count > 4 ? count : 4;
    // The literal owns elements of the kind its elements have.
    int kind = kElemOther;
    for (auto element : _elements) {
        int found = stored_kind(ctx, element, kind);
        if (found != kElemOther) kind = found;
        if (is_owned_ref_type(type_of_elem_kind(kind))) break;
    }
    string arr_reg = ctx.fresh("arr.inst");
    ctx.out << "  " << arr_reg << " = call ptr @_dorothy_array_new(i64 " << cap << ", i64 " << kind << ")\n";
    // All elements of a literal that has a struct are that struct.
    TypeInfo element_type;
    for (auto element : _elements) {
        auto type = resolve_expr_type(ctx, element);
        if (type.base_type == VarType::STRUCT) { element_type = type; break; }
    }
    for (int i = 0; i < count; i++) {
        if (emit_struct_store(ctx, element_type, _elements[i], "call void @_dorothy_array_push(ptr " + arr_reg + ", "))
            continue;
        string elem_rval = _elements[i]->llvm_rval(ctx);
        int value_kind = value_ref_kind(ctx, _elements[i]);
        VarType et = _elements[i]->llvm_etype(ctx);
        if (value_kind == kElemOther) et = emit_element_number(ctx, _element_type.base_type, et, elem_rval);
        bool returned_class = value_kind == kElemClass && is_class_returning_call(ctx, _elements[i]);
        string val_i64 = elem_rval;
        if (et == VarType::DOUBLE || et == VarType::FLOAT) {
            val_i64 = ctx.fresh("elem.bitcast");
            ctx.out << "  " << val_i64 << " = bitcast double " << elem_rval << " to i64\n";
        }
        ctx.out << "  call void @_dorothy_array_push(ptr " << arr_reg << ", i64 " << val_i64
                << ", i64 " << stored_kind(ctx, _elements[i], kind) << ")\n";
        if (returned_class) emit_ref_release_i64(ctx, VarType::CLASS, elem_rval);
    }
    // The new array belongs to the statement until something stores it.
    track_temp(ctx, arr_reg, VarType::ARRAY);
    string ret_i64 = ctx.fresh("arr.i64");
    ctx.out << "  " << ret_i64 << " = ptrtoint ptr " << arr_reg << " to i64\n";
    return ret_i64;
}

// ===== AsExp =====

string AsExp::llvm_rval(LLVMGenCtx& ctx) {
    string value = _value->llvm_rval(ctx);
    // The result is borrowed: a new or returned instance stays with the statement.
    own_class_temporary(ctx, _value, value);
    // Each class has one vtable, so its address identifies the class.
    string object = ctx.fresh("as.obj");
    string is_null = ctx.fresh("as.null");
    string check = ctx.freshLabel("as.check"), done = ctx.freshLabel("as.done");
    string slot = ctx.fresh("as.slot");
    ctx.allocas() << "  " << slot << " = alloca i64\n";
    ctx.out << "  " << object << " = inttoptr i64 " << value << " to ptr\n";
    ctx.out << "  store i64 0, ptr " << slot << "\n";
    ctx.out << "  " << is_null << " = icmp eq ptr " << object << ", null\n";
    ctx.out << "  br i1 " << is_null << ", label %" << done << ", label %" << check << "\n";
    ctx.startBlock(check);
    string vtable = ctx.fresh("as.vtable"), same = ctx.fresh("as.same"), result = ctx.fresh("as.value");
    ctx.out << "  " << vtable << " = load ptr, ptr " << object << "\n";
    ctx.out << "  " << same << " = icmp eq ptr " << vtable << ", @vtable." << _class_name << "\n";
    ctx.out << "  " << result << " = select i1 " << same << ", i64 " << value << ", i64 0\n";
    ctx.out << "  store i64 " << result << ", ptr " << slot << "\n";
    ctx.out << "  br label %" << done << "\n";
    ctx.startBlock(done);
    string loaded = ctx.fresh("as.result");
    ctx.out << "  " << loaded << " = load i64, ptr " << slot << "\n";
    return loaded;
}

// ===== CallMethodExp =====

string CallMethodExp::llvm_rval(LLVMGenCtx& ctx) {
    vector<string> struct_result;
    struct_result.swap(ctx.struct_result);
    auto receiver = resolve_expr_type(ctx, _object);
    if (receiver.base_type == VarType::STRUCT && g_struct_defs.count(receiver.type_name)) {
        const auto &def = g_struct_defs.at(receiver.type_name);
        auto method = def.methods.find(_method_name);
        if (method == def.methods.end()) throw CompileError(("unknown struct method: " + _method_name).c_str());
        if (_args.size() != method->second->params.size()) throw CompileError("incorrect struct method argument count");
        vector<pair<string, string>> args;
        vector<string> owners;
        auto fields = struct_receiver_fields(ctx, _object, &owners);
        for (auto &leaf : get_leaf_fields(def.name))
            args.push_back({"ptr", fields.at(leaf.path)});
        auto user_args = prepareCallArgs(ctx, def.name + "." + _method_name, _args);
        args.insert(args.end(), user_args.begin(), user_args.end());
        emit_call_site(ctx, _method_name, location);
        string result = ctx.fresh("struct.method");
        string ret_llvm = method->second->ret_type == VarType::POINTER ? "ptr" :
            (is_float_type(method->second->ret_type) ? "double" : "i64");
        ctx.out << "  " << result << " = call " << ret_llvm << " @" << def.name << "." << callee() << "(";
        for (size_t i = 0; i < args.size(); ++i) {
            if (i) ctx.out << ", ";
            ctx.out << args[i].first << " " << args[i].second;
        }
        ctx.out << ")\n";
        release_class_owners(ctx, owners);
        if (ret_llvm == "ptr") return llvm_to_canonical(ctx, result, VarType::POINTER);
        if (method->second->ret_type == VarType::STRING) track_str_temp_i64(ctx, result);
        if (method->second->ret_type == VarType::ARRAY) track_temp_i64(ctx, result, VarType::ARRAY);
        return result;
    }

    auto* var_expr_check = dynamic_cast<Variable*>(_object);
    bool is_arr = false;
    if (var_expr_check && ctx.var_types.count(var_expr_check->getVarName()) && ctx.var_types[var_expr_check->getVarName()] == VarType::ARRAY) {
        is_arr = true;
    }
    if (_object->llvm_declared_type(ctx) == VarType::ARRAY) {
        is_arr = true;
    }

    if (is_arr) {
        string obj_ptr;
        if (var_expr_check && ctx.vars.count(var_expr_check->getVarName())) {
            string loaded_ptr = ctx.fresh("arr.obj");
            ctx.out << "  " << loaded_ptr << " = load ptr, ptr " << ctx.vars[var_expr_check->getVarName()] << "\n";
            obj_ptr = loaded_ptr;
        } else {
            string obj_i64 = _object->llvm_rval(ctx);
            obj_ptr = ctx.fresh("arr.obj");
            ctx.out << "  " << obj_ptr << " = inttoptr i64 " << obj_i64 << " to ptr\n";
        }
        ctx.out << "  call void @_dorothy_check_null(ptr " << obj_ptr << ")\n";
        for (auto arg : _args) {
            if (!may_release(ctx, arg)) continue;
            hold_ref(ctx, obj_ptr, VarType::ARRAY);
            break;
        }

        if (_method_name == "push") {
            if (_args.empty()) throw CompileError("arr.push() requires an argument");
            string call = "call void @_dorothy_array_push(ptr " + obj_ptr + ", ";
            if (emit_struct_store(ctx, resolve_expr_type(ctx, _object).get_element_type(), _args[0], call)) return "0";
            string val = _args[0]->llvm_rval(ctx);
            emit_array_store(ctx, _object, _args[0], val, call);
            return "0";
        }
        if (_method_name == "remove") {
            // The runtime releases the array's reference to the removed element.
            if (_args.empty()) throw CompileError("arr.remove() requires an argument");
            if (resolve_expr_type(ctx, _object).get_element_type().base_type == VarType::STRUCT)
                throw CompileError("arr.remove() cannot compare structs");
            string val = _args[0]->llvm_rval(ctx);
            own_class_temporary(ctx, _args[0], val);
            VarType et = emit_element_number(ctx, resolve_expr_type(ctx, _object).get_element_type().base_type,
                                             _args[0]->llvm_etype(ctx), val);
            string val_i64 = val;
            if (et == VarType::DOUBLE || et == VarType::FLOAT) {
                val_i64 = ctx.fresh("remove.bitcast");
                ctx.out << "  " << val_i64 << " = bitcast double " << val << " to i64\n";
            }
            string res = ctx.fresh("arr.rm_res");
            ctx.out << "  " << res << " = call i64 @_dorothy_array_remove(ptr " << obj_ptr << ", i64 " << val_i64
                    << ", i64 " << stored_kind(ctx, _object, _args[0]) << ")\n";
            return res;
        }
        if (_method_name == "size" || _method_name == "length") {
            string res = ctx.fresh("arr.len");
            ctx.out << "  " << res << " = call i64 @_dorothy_array_size(ptr " << obj_ptr << ")\n";
            return res;
        }
        throw CompileError(("unknown array method: " + _method_name).c_str());
    }

    string obj_ptr;
    string cname = resolve_expr_class_name(ctx, _object);

    auto* this_expr = dynamic_cast<ThisExpr*>(_object);
    auto* var_expr = dynamic_cast<Variable*>(_object);
    if (this_expr || (var_expr && (var_expr->getVarName() == "$this" || var_expr->getVarName() == "this"))) {
        obj_ptr = ctx.this_ptr_reg;
    } else if (var_expr && ctx.class_var_types.count(var_expr->getVarName())) {
        const string& varname = var_expr->getVarName();
        string loaded_ptr = ctx.fresh("obj.ptr");
        ctx.out << "  " << loaded_ptr << " = load ptr, ptr " << ctx.vars[varname] << "\n";
        obj_ptr = loaded_ptr;
    } else {
        string obj_i64 = _object->llvm_rval(ctx);
        obj_ptr = ctx.fresh("obj.ptr");
        ctx.out << "  " << obj_ptr << " = inttoptr i64 " << obj_i64 << " to ptr\n";
    }
    ctx.out << "  call void @_dorothy_check_null(ptr " << obj_ptr << ")\n";

    if (cname.empty() || !g_class_defs.count(cname)) {
        throw CompileError(("cannot resolve class for method call: " + _method_name).c_str());
    }

    const auto& cdef = g_class_defs[cname];
    int vtable_idx = cdef.getMethodVtableIndex(_method_name);
    if (vtable_idx < 0) {
        throw CompileError(("no method '" + _method_name + "' in class " + cname).c_str());
    }
    auto* minfo = cdef.getMethod(_method_name);

    string fn_ptr;
    if (!target.empty()) {
        fn_ptr = "@" + minfo->class_name + "." + target;
    } else {
        // Load vtable pointer from %obj_ptr (index 0)
        string vtable_addr = ctx.fresh("vtable.addr");
        ctx.out << "  " << vtable_addr << " = getelementptr ptr, ptr " << obj_ptr << ", i32 0\n";
        string vtable_ptr = ctx.fresh("vtable.ptr");
        ctx.out << "  " << vtable_ptr << " = load ptr, ptr " << vtable_addr << "\n";

        // Load function pointer from vtable at vtable_idx + 1 (slot 0 is destructor)
        string fn_addr = ctx.fresh("fn.addr");
        ctx.out << "  " << fn_addr << " = getelementptr ptr, ptr " << vtable_ptr << ", i32 " << (vtable_idx + 1) << "\n";
        fn_ptr = ctx.fresh("fn.ptr");
        ctx.out << "  " << fn_ptr << " = load ptr, ptr " << fn_addr << "\n";

    }

    vector<string> owners;
    pin_class_owner(ctx, _object, obj_ptr, owners);

    // Build signature and call
    string ret_str = (minfo->ret_type == VarType::STRUCT) ? "void" :
                     (minfo->ret_type == VarType::POINTER ? "ptr" :
                      (is_float_type(minfo->ret_type) ? "double" : "i64"));
    vector<pair<string, string>> call_args, params;
    call_args.push_back({"ptr", obj_ptr});
    ctx.push_scope();
    if (minfo->ret_type == VarType::STRUCT) {
        if (struct_result.empty()) { // the result is not used
            string id = "$unused." + to_string(ctx.counter++);
            DeclVar(id, VarType::STRUCT, false, minfo->ret_type_name).llvm_emit(ctx);
            for (auto &leaf : get_leaf_fields(minfo->ret_type_name))
                struct_result.push_back(ctx.struct_field_ptrs[id][leaf.path]);
            forget_binding(ctx, id);
        }
        for (auto &ptr : struct_result) call_args.push_back({"ptr", ptr});
    }
    string fn_sig = ret_str + " (ptr";
    for (size_t i = 1; i < call_args.size(); ++i) fn_sig += ", ptr";
    add_params(minfo->params, params);
    for (auto &param : params) fn_sig += ", " + param.first;
    fn_sig += ")";

    for (int i = 0; i < (int)_args.size(); i++) {
        if (i < (int)minfo->params.size() && minfo->params[i]->getType() == VarType::STRUCT) {
            add_struct_argument(ctx, _args, i, minfo->params[i]->getStructName(), call_args);
            continue;
        }
        string aval = _args[i]->llvm_rval(ctx);
        own_class_temporary(ctx, _args[i], aval);
        hold_argument(ctx, _args, i, aval);
        VarType ac = _args[i]->llvm_etype(ctx);
        if (i < (int)minfo->params.size()) {
            VarType pt = minfo->params[i]->getType();
            pin_if_ref(ctx, _args[i], aval, pt);
            if (pt == VarType::CLASS || pt == VarType::STRING || pt == VarType::ARRAY || pt == VarType::POINTER) {
                string r = ctx.fresh("arg.ptr");
                ctx.out << "  " << r << " = inttoptr i64 " << aval << " to ptr\n";
                call_args.push_back({"ptr", r});
            } else {
                aval = llvm_coerce(ctx, aval, ac, pt);
                call_args.push_back({llvm_type_str(pt), aval});
            }
        } else {
            call_args.push_back({"i64", aval});
        }
    }

    emit_call_site(ctx, _method_name, location);
    string call_res = (ret_str != "void") ? ctx.fresh("call.res") : "";
    ctx.out << "  ";
    if (ret_str != "void") ctx.out << call_res << " = ";
    ctx.out << "call " << fn_sig << " " << fn_ptr << "(";
    for (int i = 0; i < (int)call_args.size(); i++) {
        if (i > 0) ctx.out << ", ";
        ctx.out << call_args[i].first << " " << call_args[i].second;
    }
    ctx.out << ")\n";

    release_class_owners(ctx, owners);
    ctx.pop_scope();
    if (ret_str == "void") return "0";
    if (ret_str == "ptr") return llvm_to_canonical(ctx, call_res, VarType::POINTER);
    if (minfo->ret_type == VarType::STRING) track_str_temp_i64(ctx, call_res);
    if (minfo->ret_type == VarType::ARRAY) track_temp_i64(ctx, call_res, VarType::ARRAY);
    return call_res;
}

VarType CallMethodExp::llvm_declared_type(LLVMGenCtx &ctx) const {
    return resolve_expr_type(ctx, this).base_type;
}

// ===== CallMethodSt =====

void CallMethodSt::llvm_emit(LLVMGenCtx& ctx) {
    emit_unused(ctx, _call);
}

// ===== ClassDef =====

void ClassDef::llvm_emit(LLVMGenCtx& ctx) {
    emit_all_classes(ctx);
}

// ===== NullExp =====

string NullExp::llvm_rval(LLVMGenCtx&) {
    return "0";
}

// ===== StringExp =====

void StringExp::collect_strings(LLVMGenCtx& ctx) {
    emit_string_runtime(ctx);
    if (!ctx.str_literal_map.count(_str_val)) {
        string name = "@.str." + to_string(ctx.str_lit_counter++);
        ctx.str_literal_map[_str_val] = name;
        int len = (int)_str_val.length() + 1;
        string esc = llvm_escape_string(_str_val);
        ctx.out << name << " = private unnamed_addr constant [" << len << " x i8] c\"" << esc << "\\00\", align 1\n\n";
    }
}

string StringExp::llvm_rval(LLVMGenCtx& ctx) {
    collect_strings(ctx);
    string global_name = ctx.str_literal_map[_str_val];
    int len = (int)_str_val.length() + 1;
    string reg = ctx.fresh("str.ptr");
    ctx.out << "  " << reg << " = getelementptr [" << len << " x i8], ptr " << global_name << ", i64 0, i64 0\n";
    string r_i64 = ctx.fresh("str.i64");
    ctx.out << "  " << r_i64 << " = ptrtoint ptr " << reg << " to i64\n";
    return r_i64;
}

// ===== collect_strings implementations =====

void InitializedDeclVar::collect_strings(LLVMGenCtx& ctx) {
    if (_init) _init->collect_strings(ctx);
}

void InitializedDeclArrayVar::collect_strings(LLVMGenCtx& ctx) {
    for (auto* v : _values) if (v) v->collect_strings(ctx);
}

void DeclVarSt::collect_strings(LLVMGenCtx& ctx) {
    if (_decl) _decl->collect_strings(ctx);
}

void IfSt::collect_strings(LLVMGenCtx& ctx) {
    if (_cond) _cond->collect_strings(ctx);
    if (_truest) _truest->collect_strings(ctx);
    if (_falsest) _falsest->collect_strings(ctx);
}

void WhileSt::collect_strings(LLVMGenCtx& ctx) {
    if (_cond) _cond->collect_strings(ctx);
    if (_body) _body->collect_strings(ctx);
}

void ForSt::collect_strings(LLVMGenCtx& ctx) {
    if (_init) _init->collect_strings(ctx);
    if (_cond) _cond->collect_strings(ctx);
    if (_proceed) _proceed->collect_strings(ctx);
    if (_body) _body->collect_strings(ctx);
}

void CallFuncSt::collect_strings(LLVMGenCtx& ctx) {
    for (auto* a : _args) if (a) a->collect_strings(ctx);
}

void ReturnSt::collect_strings(LLVMGenCtx& ctx) {
    if (_exp) _exp->collect_strings(ctx);
}

void Block::collect_strings(LLVMGenCtx& ctx) {
    for (auto* s : _statements) if (s) s->collect_strings(ctx);
}

void ExpressionSt::collect_strings(LLVMGenCtx& ctx) {
    if (_exp) _exp->collect_strings(ctx);
}

void Assign::collect_strings(LLVMGenCtx& ctx) {
    if (_leftside) _leftside->collect_strings(ctx);
    if (_expr) _expr->collect_strings(ctx);
}

void AddExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void SubExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void MulExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void DivExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void ModExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void EQExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void NEExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void LTExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void LEExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void GTExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void GEExp::collect_strings(LLVMGenCtx& ctx) {
    if (_left) _left->collect_strings(ctx);
    if (_right) _right->collect_strings(ctx);
}

void ArrayIndex::collect_strings(LLVMGenCtx& ctx) {
    if (_pointer) _pointer->collect_strings(ctx);
    if (_index) _index->collect_strings(ctx);
}

void Address::collect_strings(LLVMGenCtx& ctx) {
    if (_exp) _exp->collect_strings(ctx);
}

void Access::collect_strings(LLVMGenCtx& ctx) {
    if (_rightside) _rightside->collect_strings(ctx);
}

void CallFuncExp::collect_strings(LLVMGenCtx& ctx) {
    collect_call_site(ctx, _id, location);
    for (auto* a : _args) if (a) a->collect_strings(ctx);
}

void StructInit::collect_strings(LLVMGenCtx& ctx) {
    collect_call_site(ctx, _struct_name, location);
    for (auto* a : _args) if (a) a->collect_strings(ctx);
}

void MemberAccess::collect_strings(LLVMGenCtx& ctx) {
    if (_object) _object->collect_strings(ctx);
}

void ClassInit::collect_strings(LLVMGenCtx& ctx) {
    collect_call_site(ctx, _class_name, location);
    for (auto* a : _args) if (a) a->collect_strings(ctx);
}

void CallMethodExp::collect_strings(LLVMGenCtx& ctx) {
    collect_call_site(ctx, _method_name, location);
    if (_object) _object->collect_strings(ctx);
    for (auto* a : _args) if (a) a->collect_strings(ctx);
}

void CallMethodSt::collect_strings(LLVMGenCtx& ctx) {
    if (_call) _call->collect_strings(ctx);
}



VarType CallFuncExp::llvm_declared_type(LLVMGenCtx &ctx) const {
    auto c_function = called_c_function(ctx, _id);
    if (c_function && is_real_llvm_type(c_function->ret_type)) return VarType::DOUBLE;
    if (ctx.func_return_pointer.count(_id)) return VarType::POINTER;
    if (ctx.func_return_float.count(_id)) return VarType::DOUBLE;
    if (ctx.func_return_array.count(_id)) return VarType::ARRAY;
    return VarType::LONG;
}

// `+` and the comparisons use this type, so a string is joined and compared by its text. The
// declared type stays LONG: a variadic C function still receives the address as an i64.
VarType CallFuncExp::llvm_etype(LLVMGenCtx &ctx) const {
    if (!called_c_function(ctx, _id) && ctx.func_return_string.count(_id)) return VarType::STRING;
    return llvm_declared_type(ctx) == VarType::DOUBLE ? VarType::DOUBLE : VarType::LONG;
}
