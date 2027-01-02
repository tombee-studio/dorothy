#include "../include/contract.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/typechecker.hpp"
#include <climits>
#include <set>

vector<Expression *> parts_of(const Expression *e) {
    if (auto member = dynamic_cast<const MemberAccess *>(e)) return {member->getObject()};
    if (auto call = dynamic_cast<const CallFuncExp *>(e)) return call->getArgs();
    if (auto call = dynamic_cast<const CallMethodExp *>(e)) {
        auto parts = call->getArgs();
        parts.insert(parts.begin(), call->getObject());
        return parts;
    }
    if (auto init = dynamic_cast<const ClassInit *>(e)) return init->getArgs();
    if (auto init = dynamic_cast<const StructInit *>(e)) return init->getValues();
    if (auto literal = dynamic_cast<const ArrayLiteralExp *>(e)) return literal->getElements();
    if (auto index = dynamic_cast<const ArrayIndex *>(e)) return {index->getPointer(), index->getIndex()};
    return e->children();
}

namespace {
bool reference(VarType t) {
    return t == VarType::CLASS || t == VarType::ARRAY || t == VarType::STRING || t == VarType::POINTER;
}
TypeInfo type(VarType t, string name = "", bool nullable = false) {
    return TypeInfo{t, name, nullable || t == VarType::POINTER, {}};
}
TypeInfo declared(const DeclVar *d) {
    auto t = d->getTypeInfo();
    t.base_type = d->getType();
    if (t.type_name.empty()) t.type_name = d->getStructName();
    t.is_nullable = d->isNullable();
    return t;
}
TypeInfo field_type(const FieldInfo &f) {
    auto t = f.type_info;
    t.base_type = f.type;
    if (t.type_name.empty()) t.type_name = f.struct_name;
    t.is_nullable = f.is_nullable;
    return t;
}
struct Value {
    TypeInfo type;
    bool nonnull = true;
    bool null_literal = false;
    std::set<string> c_calls; // C functions that make the number real if their result is (see settle)
    string untyped; // "let n" when it is the array of a variable declared without a type
    // The C functions whose results a `long` may hold, as it can be an address. "" for one that is not known.
    std::set<string> c_values;
};
struct Binding {
    TypeInfo type; // of an element when the variable is a fixed-size array
    bool nonnull;
    bool fixed_array = false;
    string untyped; // as in Value
    std::set<string> c_values; // as in Value
};
struct Flow {
    map<string, Binding> vars;
    std::set<string> fields; // stable field paths proven non-null since last mutation/call
    std::set<string> initialized;
    bool live = true;
};

class NullChecker {
    map<string, Function *> functions;
    vector<string> c_headers;
    map<DeclVar *, TypeInfo> inferred;
    std::set<DeclVar *> untyped_arrays; // their element type is found again each time a loop is followed
    string context, owner;
    string location; // of the statement or method being checked
    TypeInfo result;
    bool constructor = false, struct_constructor = false;
    bool reached = true; // false for code that never runs, where a null is not a mistake
    Flow at_returns; // what is known at each `return` of a constructor so far
    CodeRecord *record_ = nullptr;
    std::set<CodeFact> *facts = nullptr;
    string unit; // the method or function being checked, or "" when it is not part of the program
    std::set<string> required;

    [[noreturn]] void error(const string &message) const {
        throw CompileError((position() + "null safety in " + context + ": " + message).c_str());
    }
    [[noreturn]] void type_error(const string &code, const string &message) const {
        throw CompileError((position() + "error[" + code + "]: " + message + " (in " + context + ")").c_str());
    }
    string position() const { return location.empty() ? "" : location + ": "; }
    static bool is_any(const TypeInfo &t) {
        return t.base_type == VarType::CLASS && is_trait_name(t.type_name);
    }
    static string text(const TypeInfo &t) { return (is_any(t) ? "any " : "") + t.type_name; }
    static bool implements(const TypeInfo &t, const string &trait) {
        auto it = g_class_defs.find(t.type_name);
        return it != g_class_defs.end() && it->second.traits.count(trait);
    }
    // The conversions between classes and `any Trait`.
    void check_any(const Value &v, const TypeInfo &target, const string &where) const {
        if (v.null_literal) return;
        if (is_any(target)) {
            if (v.type.base_type == VarType::STRUCT)
                type_error("any.struct", "struct " + v.type.type_name + " cannot be converted to '" + text(target) + "' in " + where);
            if (v.type.base_type == VarType::CLASS && v.type.type_name != target.type_name &&
                !implements(v.type, target.type_name))
                type_error("any.not_implemented", "'" + text(v.type) + "' cannot be converted to '" + text(target) +
                           "' in " + where + "; write 'impl " + target.type_name + " for ...' for the class");
        } else if (is_any(v.type) && target.base_type == VarType::CLASS) {
            type_error("any.not_implemented", "'" + text(v.type) + "' cannot be converted to '" + text(target) +
                       "' in " + where + "; use 'as " + target.type_name + "'");
        }
    }
    static TypeInfo return_type(const MethodInfo *m) {
        auto t = type(m->ret_type, m->ret_type_name, m->is_ret_nullable);
        t.generic_args = m->ret_type_info.generic_args;
        return t;
    }
    void demand(const Value &v, const string &where) const {
        if (!reached) return;
        if (v.null_literal || (reference(v.type.base_type) && !v.nonnull))
            error("possibly null " + where + "; check against null first");
    }
    void collect_required(const vector<FieldInfo> &fields, const string &prefix = "",
                          std::set<string> visiting = {}) {
        for (const auto &field : fields) {
            string name = prefix + field.name;
            if (reference(field.type) && !field.is_nullable) required.insert(name);
            if (field.type == VarType::STRUCT && g_struct_defs.count(field.struct_name)) {
                if (!visiting.insert(field.struct_name).second)
                    error("recursive value-type field layout");
                collect_required(g_struct_defs.at(field.struct_name).fields, name + ".", visiting);
                visiting.erase(field.struct_name);
            }
        }
    }
    void initialized(const Flow &f) const {
        if (!reached) return;
        for (auto &name : required)
            if (!f.initialized.count(name)) error("non-null field '" + name + "' is not initialized");
    }
    void record(CodeFact::Kind kind, const string &type, const string &name = "", bool on_this = false,
                bool nested = false, const string &callee = "") {
        if (facts && !unit.empty()) facts->insert({kind, owner, unit, type, name, on_this, nested, location, callee});
    }
    void use(const TypeInfo &t) {
        if (t.base_type == VarType::CLASS || t.base_type == VarType::STRUCT) record(CodeFact::USE_TYPE, t.type_name);
        for (auto &argument : t.generic_args) use(argument);
    }
    static bool is_this(const Expression *e) {
        return dynamic_cast<const ThisExpr *>(e);
    }
    // A change to what the expression refers to is a write to the field that
    // holds it: the field itself, or an array or struct value in it. With a
    // callee, this is a method call on the struct value instead.
    void record_write(const Expression *target, Flow f, bool nested = false, const string &callee = "") {
        if (!facts) return;
        if (auto index = dynamic_cast<const ArrayIndex *>(target)) return record_write(index->getPointer(), f, nested, callee);
        auto m = dynamic_cast<const MemberAccess *>(target);
        if (!m) return;
        TypeInfo object;
        if (constructor && is_this(m->getObject())) object = type(struct_constructor ? VarType::STRUCT : VarType::CLASS, owner);
        else if (auto parent = dynamic_cast<MemberAccess *>(m->getObject())) object = member(parent, f, true).type;
        else object = expr(m->getObject(), f).type;
        bool in_field = object.base_type == VarType::STRUCT && !is_this(m->getObject()) &&
                        !dynamic_cast<const Variable *>(m->getObject());
        record(callee.empty() ? CodeFact::WRITE_FIELD : CodeFact::FIELD_CALL, object.type_name, m->getMember(),
               is_this(m->getObject()), in_field, callee);
        if (in_field) record_write(m->getObject(), f, false, callee);
    }
    static string path(const Expression *e) {
        if (dynamic_cast<const ThisExpr *>(e)) return "this";
        if (auto v = dynamic_cast<const Variable *>(e)) return v->getVarName();
        if (auto m = dynamic_cast<const MemberAccess *>(e)) {
            string p = path(m->getObject());
            if (!p.empty()) return p + "." + m->getMember();
        }
        return "";
    }
    void invalidate(Flow &f) { f.fields.clear(); }
    // True for an array element, for a field inside one, and for an assignment to either.
    static bool in_element(const Expression *e) {
        if (auto m = dynamic_cast<const MemberAccess *>(e)) return in_element(m->getObject());
        if (auto a = dynamic_cast<const Assign *>(e)) return in_element(a->getLeftSide());
        return dynamic_cast<const ArrayIndex *>(e);
    }
    // A struct is copied, or one of its fields is used. It cannot be the operand of anything else.
    void not_struct(const Expression *e, const Value &v, const string &where) const {
        if (v.type.base_type != VarType::STRUCT) return;
        if (in_element(e))
            type_error("struct.element", "struct " + v.type.type_name + " in an array cannot be used as " + where +
                       "; copy it to a variable, or use its fields");
        type_error("struct.type", "struct " + v.type.type_name + " cannot be used as " + where);
    }
    // An expression whose value nothing uses: a statement, or a part of `for`.
    void unused(const Expression *e, Flow &f) {
        auto v = expr(e, f);
        if (!dynamic_cast<const Assign *>(e) && !dynamic_cast<const CallMethodExp *>(e)) not_struct(e, v, "a statement");
    }
    void copied(const Expression *e, const Value &v, const string &where) const {
        if (dynamic_cast<const Assign *>(e)) not_struct(e, v, where);
    }
    // The fields and methods of a struct belong to a variable, a field or an array element.
    void stored_struct(const Expression *e, const Value &v) const {
        if (v.type.base_type == VarType::STRUCT &&
            (dynamic_cast<const CallFuncExp *>(e) || dynamic_cast<const CallMethodExp *>(e) ||
             dynamic_cast<const StructInit *>(e) || dynamic_cast<const Assign *>(e)))
            type_error("struct.type", "this value of struct " + v.type.type_name +
                       " is not stored; copy it to a variable to use its fields and methods");
    }
    typedef __int128 Wide; // for a product of two `long` values
    static bool in_long(Wide value) { return value >= LLONG_MIN && value <= LLONG_MAX; }
    // Whether `e` is made of integer literals only. Then `value` is its exact value.
    static bool constant(const Expression *e, Wide &value) {
        if (auto literal = dynamic_cast<const IntExp *>(e)) {
            value = literal->getValue();
            return true;
        }
        Wide a, b;
        if (!arithmetic(e) || !constant(e->children()[0], a) || !constant(e->children()[1], b)) return false;
        const bool add = dynamic_cast<const AddExp *>(e), subtract = dynamic_cast<const SubExp *>(e);
        // Adding and subtracting can bring a number back into a `long`, which the program
        // does as well. Anything else made from a number that does not fit is wrong.
        if (!in_long(a) || !in_long(b)) {
            value = in_long(a) ? b : a;
            if (add) return !__builtin_add_overflow(a, b, &value);
            if (subtract) return !__builtin_sub_overflow(a, b, &value);
            return true;
        }
        if (add) value = a + b;
        else if (subtract) value = a - b;
        else if (dynamic_cast<const MulExp *>(e)) value = a * b;
        else if (b == 0) return false; // an error when the program runs
        else value = dynamic_cast<const DivExp *>(e) ? a / b : a % b;
        return true;
    }
    static string digits(Wide value) {
        string result;
        for (Wide rest = value; rest || result.empty(); rest /= 10) result.insert(result.begin(), (char)('0' + (int)(rest < 0 ? -(rest % 10) : rest % 10)));
        return (value < 0 ? "-" : "") + result;
    }
    // A number that is known here must not lose its upper bits when it is stored as `target`.
    // `untyped` is the receiver of an element, as in Value.
    void in_range(const Expression *e, const TypeInfo &target, const string &where, const string &untyped = "") const {
        Wide value, low, high;
        switch (target.base_type) {
            case VarType::CHAR: low = -128; high = 127; break;
            case VarType::INT: low = INT_MIN; high = INT_MAX; break;
            case VarType::LONG: low = LLONG_MIN; high = LLONG_MAX; break;
            default: return;
        }
        if (!constant(e, value) || (value >= low && value <= high)) return;
        const string name = target.base_type == VarType::CHAR ? "char" : target.base_type == VarType::INT ? "int" : "long";
        type_error("integer.range", digits(value) + " cannot be used as " + where + ", because " + (name == "int" ? "an " : "a ") + name +
                   " holds numbers from " + digits(low) + " to " + digits(high) +
                   (untyped.empty() || !in_long(value) ? "" : "; declare the type of the variable, as in '" + untyped + ": long[] = ...'"));
    }
    void stored(const Expression *e, const Value &v, const TypeInfo &element, const string &where, const string &untyped = "") const {
        compatible(v, element, where);
        in_range(e, element, where, untyped);
        if (element.base_type == VarType::STRUCT && dynamic_cast<const Assign *>(e))
            type_error("struct.element", "this struct value cannot be stored in an array; copy it to a variable first");
    }
    // `brackets` has a "[]" for each array around `target`.
    void compatible(const Value &v, const TypeInfo &target, const string &where, const string &brackets = "") const {
        check_any(v, target, where);
        if (v.type.base_type == VarType::STRUCT && !v.null_literal && !reference(target.base_type) &&
            (target.base_type != VarType::STRUCT || v.type.type_name != target.type_name))
            type_error("struct.type", "struct " + v.type.type_name + " cannot be used as " + where +
                       (target.base_type == VarType::STRUCT ? ", which is struct " + target.type_name : ""));
        // The fields of one class would be read as those of the other. check_any covers the traits.
        if (v.type.base_type == VarType::CLASS && target.base_type == VarType::CLASS && !v.null_literal &&
            !is_any(v.type) && !is_any(target) && v.type.type_name != target.type_name)
            type_error("class.type", "class " + v.type.type_name + " cannot be used as " + where + ", which is class " + target.type_name);
        if (!reference(target.base_type)) {
            if (v.type.base_type == VarType::ARRAY && !v.null_literal)
                type_error("array.type", "a dynamic array cannot be used as " + where + ", which is a number");
            // Only a `long` has room for an address.
            if (is_number(target.base_type) && target.base_type != VarType::LONG) not_number(v, where);
            if (v.null_literal) error("null cannot be used as " + where);
            if (target.base_type == VarType::STRUCT && v.type.base_type != VarType::STRUCT)
                type_error("struct.type", "expected struct " + target.type_name + " as " + where);
            if (reference(v.type.base_type)) demand(v, where);
            return;
        }
        if (!v.null_literal && v.type.base_type != target.base_type) {
            const string advice = target.base_type == VarType::STRING ? to_string_advice(v) : "";
            if (reference(v.type.base_type)) error("reference types differ in " + where + advice);
            error("non-reference value cannot be used as " + where + (advice.empty() ? "; use null for nullable references" : advice));
        }
        if (!target.is_nullable) demand(v, where);
        if (target.base_type == VarType::ARRAY && v.type.base_type == VarType::ARRAY &&
            !target.generic_args.empty() && !v.type.generic_args.empty()) {
            // Arrays are mutable: element nullability must be invariant in both directions.
            auto a = target.get_element_type(), b = v.type.get_element_type();
            if (reference(a.base_type) != reference(b.base_type))
                error("array reference element types differ in " + where);
            if (reached && reference(a.base_type) && a.is_nullable != b.is_nullable)
                error("array element nullability differs in " + where);
            // The array could receive an instance of another class through the new type.
            if ((is_any(a) || is_any(b)) && a.type_name != b.type_name)
                type_error("any.not_implemented", "'Array<" + text(b) + ">' cannot be converted to 'Array<" + text(a) + ">' in " + where);
            // The bits of an integer are not those of the same real number.
            if (is_number(a.base_type) && is_number(b.base_type) && is_float(a.base_type) != is_float(b.base_type))
                type_error("array.type", "an array of integers and an array of real numbers cannot be converted into each other in " + where);
            // Otherwise, an array of `int` could receive numbers that do not fit.
            auto name = [](VarType t) { return string(t == VarType::CHAR ? "char" : t == VarType::INT ? "int" : "long"); };
            if (is_number(a.base_type) && is_number(b.base_type) && !is_float(a.base_type) && a.base_type != b.base_type)
                type_error("array.type", "an array of " + name(b.base_type) + " cannot be converted to an array of " + name(a.base_type) + " in " + where +
                           (v.untyped.empty() ? "; declare both with the same type of elements"
                                              : "; declare the type of the variable, as in '" + v.untyped + ": " + name(a.base_type) + brackets + "[] = ...'"));
            compatible(Value{b, !b.is_nullable, false, {}, v.untyped}, a, where + " array element", brackets + "[]");
        }
    }
    const FieldInfo *field(const TypeInfo &t, const string &name) const {
        const vector<FieldInfo> *fields = nullptr;
        if (t.base_type == VarType::CLASS && g_class_defs.count(t.type_name))
            fields = &g_class_defs.at(t.type_name).fields;
        if (t.base_type == VarType::STRUCT && g_struct_defs.count(t.type_name))
            fields = &g_struct_defs.at(t.type_name).fields;
        if (fields) for (auto &f : *fields) if (f.name == name) return &f;
        return nullptr;
    }
    // Only these are stored somewhere, so they can be assigned and have an address.
    static bool has_place(const Expression *e) {
        return dynamic_cast<const Variable *>(e) || dynamic_cast<const MemberAccess *>(e) ||
               dynamic_cast<const ArrayIndex *>(e) || dynamic_cast<const Access *>(e);
    }
    Value member(const MemberAccess *m, Flow &f, bool writing) {
        Value obj;
        if (constructor && dynamic_cast<ThisExpr *>(m->getObject()))
            obj = {type(struct_constructor ? VarType::STRUCT : VarType::CLASS, owner), true};
        else if (auto parent = dynamic_cast<MemberAccess *>(m->getObject())) obj = member(parent, f, false);
        else obj = expr(m->getObject(), f);
        demand(obj, "receiver of ." + m->getMember());
        stored_struct(m->getObject(), obj);
        if (obj.type.base_type == VarType::ARRAY && m->getMember() == "length") {
            if (writing) type_error("assign.target", "the length of an array cannot be assigned, and has no address; 'push' and 'remove' change it");
            return {type(VarType::LONG)};
        }
        auto info = field(obj.type, m->getMember());
        if (!info) {
            if (obj.type.base_type == VarType::CLASS || obj.type.base_type == VarType::STRUCT)
                error("unknown field '" + m->getMember() + "' in " + obj.type.type_name);
            error("field receiver is not a struct or class value");
        }
        use(type(obj.type.base_type, obj.type.type_name));
        record(CodeFact::ACCESS_FIELD, obj.type.type_name, m->getMember());
        TypeInfo t = field_type(*info);
        string key = path(m);
        string leaf = key.compare(0, 5, "this.") == 0 ? key.substr(5) : "";
        if (reached && !writing && constructor && required.count(leaf) && !f.initialized.count(leaf))
            error("field '" + leaf + "' is read before initialization");
        return {t, !t.is_nullable || (!key.empty() && f.fields.count(key))};
    }
    void arguments(const vector<Expression *> &args, const vector<DeclVar *> &params,
                   Flow &f, const string &callee) {
        if (args.size() != params.size()) error("incorrect argument count for " + callee);
        for (size_t i = 0; i < args.size(); ++i) {
            if (i < params.size()) {
                auto t = declared(params[i]);
                auto v = expr(args[i], f, &t);
                string where = "argument '" + params[i]->getId() + "' to " + callee;
                compatible(v, t, where);
                in_range(args[i], t, where);
                copied(args[i], v, where);
            } else expr(args[i], f);
        }
    }
    void c_argument_count(const CallFuncExp *call, const CImportedFunc &callee) {
        // A header can leave out the parameters, as in `int f();`.
        const size_t known = callee.param_types.size(), given = call->getArgs().size();
        if (!known || given == known || (given > known && callee.is_variadic)) return;
        if (!call->location.empty()) location = call->location;
        type_error("argument.count", "the C function '" + call->getId() + "' takes " + (callee.is_variadic ? "at least " : "") +
                   std::to_string(known) + (known == 1 ? " argument, not " : " arguments, not ") + std::to_string(given));
    }
    // The argument `i` of a C function. C would read an address as a number, and a number as an address.
    void c_argument(const CallFuncExp *call, const CImportedFunc &callee, size_t i, Value v) {
        const string statement = location;
        if (!call->location.empty()) location = call->location;
        const string where = "argument " + std::to_string(i + 1) + " of the C function '" + call->getId() + "'";
        const string &wanted = callee.param_types[i];
        const bool address = wanted == "ptr", real = !address && wanted[0] != 'i';
        if (address || real) settle(v);
        const auto t = v.type.base_type;
        if (real && (t == VarType::POINTER || v.null_literal)) {
            type_error("operand.type", where + " is a real number, not an address");
        } else if (v.null_literal) {
        } else if (address) {
            if (is_float(t)) type_error("operand.type", where + " is an address, not a real number");
            // Only for a text, as other parameters take numbers too, such as an offset in OpenGL or -1 for a handle.
            Wide value = 0;
            const bool fixed = constant(call->getArgs()[i], value);
            if (callee.texts.count(i) && (fixed ? value != 0 : t == VarType::INT || t == VarType::CHAR))
                type_error("operand.type", where + " is the address of a text, not " + (t == VarType::CHAR ? "one character"
                           "; write the character to a 'char[2]', with a 0 after it" : fixed ? "an integer" :
                           "an 'int'; keep an address in a 'pointer' or a 'long', which have room for it"));
        } else if (t != VarType::POINTER && reference(t)) {
            compatible(v, type(real ? VarType::DOUBLE : VarType::INT), where);
        }
        location = statement;
    }
    // The name of a method of a dynamic array, and the number of its arguments.
    void array_method(const CallMethodExp *call) {
        const string &name = call->getMethodName();
        const bool takes_element = name == "push" || name == "remove";
        const size_t wanted = takes_element ? 1 : 0, given = call->getArgs().size();
        string message;
        if (!takes_element && name != "size" && name != "length")
            message = "an array has no method '" + name + "'; it has 'push', 'remove' and 'size'";
        else if (given != wanted)
            message = "'" + name + "' of an array takes " + (wanted ? "1 argument" : "no arguments") + ", not " + std::to_string(given);
        if (message.empty()) return;
        if (!call->location.empty()) location = call->location;
        type_error("array.method", message);
    }
    void ctor_arguments(const vector<Expression *> &args, ConstructorInfo *ctor,
                        Flow &f, const string &callee) {
        if (ctor) arguments(args, ctor->param_decls, f, callee);
        else for (auto arg : args) expr(arg, f);
    }
    // `P(x=1)` sets fields of a struct without a constructor. The others are 0 or null.
    void field_arguments(const StructInit *init, Flow &f) {
        const string &name = init->getStructName();
        std::set<string> given;
        for (auto &arg : init->getFieldArgs()) {
            // Only the code of the type may set what an invariant uses.
            if (g_struct_defs.at(name).constructor)
                type_error("struct.field", "struct " + name + " has an invariant; give it a constructor to set its fields");
            if (arg.first.empty())
                type_error("struct.field", "struct " + name + " has no constructor; write its values as 'field=value'");
            auto info = field(type(VarType::STRUCT, name), arg.first);
            if (!info) type_error("struct.field", "struct " + name + " has no field '" + arg.first + "'");
            if (!given.insert(arg.first).second)
                type_error("struct.field", "field '" + arg.first + "' of struct " + name + " is given twice");
            record(CodeFact::ACCESS_FIELD, name, arg.first);
            auto t = field_type(*info);
            auto v = expr(arg.second, f, &t);
            string where = "field '" + arg.first + "' of " + name;
            compatible(v, t, where);
            in_range(arg.second, t, where);
            copied(arg.second, v, where);
        }
    }
    static const Binding *binding(const Expression *e, const Flow &f) {
        auto variable = dynamic_cast<const Variable *>(e);
        auto it = variable ? f.vars.find(variable->getVarName()) : f.vars.end();
        return it == f.vars.end() ? nullptr : &it->second;
    }
    static string description(const TypeInfo &t) {
        switch (t.base_type) {
            case VarType::ARRAY: return "a dynamic array";
            case VarType::STRING: return "a string";
            case VarType::CLASS: return (is_any(t) ? "'" : "an instance of class '") + text(t) + "'";
            case VarType::POINTER: return "a pointer to something other than 'char'";
            default: return is_float(t.base_type) ? "a real number" : "an integer";
        }
    }
    // The value of a dynamic array, a string or an object is the address of data
    // of the runtime, such as the header of the array. It must not become an
    // address for the program.
    static bool managed(const TypeInfo &t) {
        return t.base_type == VarType::ARRAY || t.base_type == VarType::STRING || t.base_type == VarType::CLASS;
    }
    // `[ ]` needs an array, a string or an address.
    void indexed(const Expression *e, Value &v, const Flow &f) const {
        auto variable = binding(e, f);
        if (variable && variable->fixed_array) return;
        settle(v);
        if (v.type.base_type == VarType::CLASS || is_float(v.type.base_type))
            type_error("array.receiver", description(v.type) + " has no elements to use with '[ ]'");
    }
    // The type of a C result is read from the headers only where it matters,
    // because that runs clang.
    void settle(Value &v) const {
        for (auto &name : v.c_calls)
            if (c_function_result(c_headers, name) == CResult::REAL) v.type = type(VarType::DOUBLE);
        v.c_calls.clear();
    }
    // A string or an object is not a number. Its address would be stored instead.
    void not_number(const Value &v, const string &where) const {
        if (v.null_literal || (v.type.base_type != VarType::STRING && v.type.base_type != VarType::CLASS)) return;
        type_error("operand.type", description(v.type) + " cannot be used as " + where + ", which is a number" +
                   (v.type.base_type == VarType::STRING ? "; use a byte of it, such as 's[0]', or read the number in it with 'atoi' or 'atof'" : ""));
    }
    // Whether `v` may be the address of anything, as a plain `pointer` is. C functions return addresses as integers.
    bool is_address(const Value &v) const {
        if (v.type.base_type == VarType::POINTER) return v.type.generic_args.empty();
        if (v.type.base_type == VarType::LONG)
            for (auto &name : v.c_values) {
                auto result = c_function_result(c_headers, name);
                if (result == CResult::ADDRESS || result == CResult::UNKNOWN) return true;
            }
        return false;
    }
    // Whether `v` can be used like a string: as the address of characters that end with a 0.
    bool is_text(const Value &v) const {
        return v.type.base_type == VarType::STRING || is_address(v) ||
               (v.type.base_type == VarType::POINTER && v.type.get_element_type().base_type == VarType::CHAR);
    }
    // How to make a string from `v`, which is not one.
    string to_string_advice(const Value &v) const {
        if (is_text(v)) return "; to copy the text at an address, write '\"\" + buffer'";
        if (!is_number(v.type.base_type)) return "";
        return string("; write the ") + (v.type.base_type == VarType::CHAR ? "character to a 'char[2]', with a 0 after it" : "number to a 'char[32]' with 'snprintf'") +
               ", and add that to a string, as in '\"\" + buffer'";
    }
    // The operands of arithmetic (`sum` is for `+`) or a comparison, if one of them is a string. Anything
    // but text would be read as the address of one.
    void string_operands(const Expression *e, Value left, Value right, bool sum) const {
        if (left.type.base_type != VarType::STRING && right.type.base_type != VarType::STRING) return;
        if (arithmetic(e) && !sum)
            type_error("operand.type", "a string cannot be used in arithmetic; only '+' can join it with another string");
        if (left.null_literal || right.null_literal || (is_text(left) && is_text(right))) return;
        auto &other = is_text(left) ? right : left;
        settle(other);
        const auto t = other.type.base_type;
        string advice;
        if (sum) advice = to_string_advice(other);
        else if (is_number(t) && !is_float(t)) advice = "; to compare one byte of the string, use an index, such as 's[0]'";
        Wide ignored;
        if (t == VarType::LONG && other.c_values.empty() && !constant(e->children()[&other == &right], ignored))
            advice += ". If it is the address of a text from C, declare it as 'pointer<char>'";
        type_error("operand.type", description(other.type) + " cannot be " + (sum ? "added to" : "compared with") + " a string" + advice);
    }
    static bool is_object(const Value &v) {
        return !v.null_literal && (v.type.base_type == VarType::ARRAY || v.type.base_type == VarType::CLASS);
    }
    // Whether a value of type `a` can be the same object as one of type `b`. `check_any` checks `any Trait`.
    static bool same_kind(const TypeInfo &a, const TypeInfo &b) {
        if (a.base_type != b.base_type) return false;
        if (a.base_type == VarType::ARRAY)
            return a.generic_args.empty() || b.generic_args.empty() || same_kind(a.get_element_type(), b.get_element_type());
        return a.base_type != VarType::CLASS || a.type_name == b.type_name || is_any(a) || is_any(b);
    }
    // The operands of a comparison (`order` is for all but `==` and `!=`) without a string. Arrays and
    // objects are compared by their addresses, which says nothing about their order, or about another value.
    void comparable(const Expression *e, Value left, Value right, bool order) const {
        if (order && !left.null_literal && !right.null_literal && (is_object(left) || is_object(right))) {
            auto &type = is_object(left) ? left.type : right.type;
            type_error("operand.type", description(type) + " has no order; only '==' and '!=' can compare it. Compare " +
                       (type.base_type == VarType::ARRAY ? "its length or its elements" : is_any(type) ? "the results of its methods" : "its fields") +
                       " instead");
        }
        equality(left, right, e->children()[0], e->children()[1]);
    }
    // `first` and `second` are the expressions of the values, or null for an element of an array.
    void equality(Value left, Value right, const Expression *first, const Expression *second) const {
        if (left.null_literal || right.null_literal) {
            auto &other = left.null_literal ? right : left;
            settle(other);
            if (is_float(other.type.base_type)) type_error("operand.type", "a real number cannot be compared with null");
            return;
        }
        if (is_object(left)) return same_object(left, right, second);
        if (is_object(right)) return same_object(right, left, first);
        if (left.type.base_type != VarType::POINTER && right.type.base_type != VarType::POINTER) return;
        settle(left); settle(right);
        if (is_float(left.type.base_type) || is_float(right.type.base_type))
            type_error("operand.type", "a pointer cannot be compared with a real number");
    }
    // `source` is the expression of the other value, as above.
    void same_object(const Value &object, Value other, const Expression *source) const {
        const bool array = object.type.base_type == VarType::ARRAY;
        if (same_kind(object.type, other.type) || is_address(other)) return;
        // Any `long` can keep the address of an object, but not the one of an array.
        if (!array && other.type.base_type == VarType::LONG && other.c_values.empty() &&
            (!source || has_place(source) || dynamic_cast<const CallFuncExp *>(source) || dynamic_cast<const CallMethodExp *>(source))) return;
        settle(other);
        if (array && other.type.base_type == VarType::ARRAY)
            type_error("operand.type", "two arrays with different types of elements cannot be compared; they are never the same array");
        Wide ignored;
        type_error("operand.type", description(object.type) + " cannot be compared with " +
                   (other.type.base_type == VarType::POINTER ? "a pointer to something else" : description(other.type)) +
                   (array && other.type.base_type == VarType::LONG && !(source && constant(source, ignored)) ?
                    "; use its length or an element. If it is an address from C, declare it as 'pointer'" : ""));
    }
    // A string would be true whenever it is not null, also when it is empty.
    void condition(const Expression *e, Flow &f) {
        auto v = expr(e, f);
        not_struct(e, v, "a condition");
        if (v.type.base_type == VarType::STRING)
            type_error("operand.type", "a string cannot be used as a condition; compare it, as in 's != \"\"' or 's != null'");
    }
    void index(const Expression *e, Flow &f) {
        auto v = expr(e, f);
        settle(v);
        not_struct(e, v, "an index");
        if (managed(v.type) || is_float(v.type.base_type))
            type_error("array.index", description(v.type) + " cannot be used as an index; it must be an integer");
    }
    // What the address `v` points to. An address that does
    // not say so (`pointer`, a C result, a number) is used as one of a `long`.
    TypeInfo pointee(Value v) const {
        auto result = type(VarType::LONG);
        settle(v);
        if (v.type.base_type == VarType::POINTER) result = v.type.get_element_type();
        if (managed(v.type) || is_float(v.type.base_type))
            type_error("pointer.dereference", description(v.type) + " cannot be dereferenced with '*'" +
                       (v.type.base_type == VarType::ARRAY || v.type.base_type == VarType::STRING ? "; use an index, such as 'a[0]'" :
                        v.type.base_type == VarType::CLASS ? "; use its fields" : ""));
        if (result.base_type == VarType::STRUCT)
            error("a pointer to struct " + result.type_name + " cannot be dereferenced; point to one of its fields");
        return result;
    }
    // A struct has no address, as its fields are stored apart from each other.
    TypeInfo field_address(const Expression *target, const TypeInfo &t) const {
        not_struct(target, {t}, in_element(target) ? "the operand of '&'" : "the operand of '&'; use the address of one of its fields");
        return t;
    }
    // The type of the storage whose address is `&target`.
    TypeInfo addressed(const Expression *target, Flow &f) {
        if (!has_place(target))
            type_error("address.target", "'&' needs a variable, a field, an element or '*p'; this value is not stored");
        if (auto m = dynamic_cast<const MemberAccess *>(target)) return field_address(target, member(m, f, true).type);
        if (auto variable = binding(target, f))
            return variable->fixed_array ? type(VarType::LONG) : field_address(target, variable->type);
        if (dynamic_cast<const Variable *>(target)) return type(VarType::LONG);
        auto value = expr(target, f);
        not_struct(target, value, "the operand of '&'");
        if (auto index = dynamic_cast<const ArrayIndex *>(target)) {
            Flow copy = f;
            if (expr(index->getPointer(), copy).type.base_type == VarType::ARRAY)
                type_error("array.address", "the address of an element of a dynamic array cannot be taken, because the "
                           "elements move when the array grows; copy the element to a variable, or use a fixed-size array");
        }
        return value.type;
    }
    static TypeInfo address_of(const TypeInfo &element) {
        auto t = type(VarType::POINTER);
        t.generic_args.push_back(element);
        return t;
    }
    // `+` or `-` with at least one address.
    Value pointer_arithmetic(const Expression *e, const Value &left, const Value &right) const {
        auto add = dynamic_cast<const AddExp *>(e);
        auto subtract = dynamic_cast<const SubExp *>(e);
        bool l = left.type.base_type == VarType::POINTER, r = right.type.base_type == VarType::POINTER;
        auto integer = [](const Value &v) { return is_number(v.type.base_type) && !is_float(v.type.base_type); };
        PointerArithmetic result;
        if (l && integer(right) && (add || subtract)) result.kind = PointerArithmetic::LEFT;
        else if (r && integer(left) && add) result.kind = PointerArithmetic::RIGHT;
        else if (l && r && subtract) result.kind = PointerArithmetic::DIFFERENCE;
        else type_error("pointer.arithmetic", "only an integer can be added to or subtracted from a pointer, "
                        "and a pointer can be subtracted from a pointer");
        const TypeInfo &address = l ? left.type : right.type;
        result.bytes = address.generic_args.empty();
        result.element = address.get_element_type();
        result.position = position();
        if (result.element.base_type == VarType::STRUCT)
            type_error("pointer.arithmetic", "a pointer to struct " + result.element.type_name + " has no next element");
        if (result.kind == PointerArithmetic::DIFFERENCE &&
            (result.bytes != right.type.generic_args.empty() || result.element.base_type != right.type.get_element_type().base_type))
            type_error("pointer.arithmetic", "pointers to different types cannot be subtracted");
        if (add) const_cast<AddExp *>(add)->pointers = result;
        else const_cast<SubExp *>(subtract)->pointers = result;
        if (result.kind == PointerArithmetic::DIFFERENCE) return {type(VarType::LONG)};
        return {address};
    }
    // A value read through a pointer. Memory is not tracked, so a pointer found
    // there counts as checked.
    static Value loaded(const TypeInfo &t) {
        return {t, !t.is_nullable || t.base_type == VarType::POINTER};
    }
    static bool arithmetic(const Expression *e) {
        return dynamic_cast<const AddExp *>(e) || dynamic_cast<const SubExp *>(e) || dynamic_cast<const MulExp *>(e) ||
               dynamic_cast<const DivExp *>(e) || dynamic_cast<const ModExp *>(e);
    }
    static bool empty_literal(const Expression *e) {
        auto literal = dynamic_cast<const ArrayLiteralExp *>(e);
        return literal && literal->getElements().empty();
    }
    // The type that the integer `e` of type `t` gives to an array without a declared
    // type: `int` if it always fits. A calculation is made with 64 bits, so it may not.
    static VarType integer_element(const Expression *e, VarType t) {
        Wide value;
        if (constant(e, value)) return value >= INT_MIN && value <= INT_MAX ? VarType::INT : VarType::LONG;
        bool truth = dynamic_cast<const EQExp *>(e) || dynamic_cast<const NEExp *>(e) || dynamic_cast<const LTExp *>(e) ||
                     dynamic_cast<const LEExp *>(e) || dynamic_cast<const GTExp *>(e) || dynamic_cast<const GEExp *>(e) ||
                     dynamic_cast<const LogicalExp *>(e);
        return truth || t == VarType::INT || t == VarType::CHAR ? VarType::INT : VarType::LONG;
    }
    // The type of the elements `a` and `b` of an array without a declared type.
    TypeInfo common(TypeInfo a, const TypeInfo &b) const {
        if (a.base_type == b.base_type && is_number(a.base_type) && !is_float(a.base_type)) return a;
        if (is_number(a.base_type) && is_number(b.base_type))
            return type(is_float(a.base_type) || is_float(b.base_type) ? VarType::DOUBLE : VarType::LONG);
        if (a.base_type != b.base_type ||
            (a.base_type == VarType::CLASS && !is_any(a) && !is_any(b) && a.type_name != b.type_name))
            type_error("array.element", "array elements have different types; declare the array type");
        if (a.base_type == VarType::ARRAY) {
            auto x = a.get_element_type(), y = b.get_element_type();
            bool nullable = x.is_nullable;
            a.generic_args = {common(x, y)};
            a.generic_args[0].is_nullable = nullable;
        }
        return a;
    }
    Value expr(const Expression *e, Flow &f, const TypeInfo *expected = nullptr) {
        if (!e) return {type(VarType::LONG)};
        if (auto n = dynamic_cast<const NullExp *>(e)) return {type(n->getNullType(), "", true), false, true};
        if (auto address = dynamic_cast<const Address *>(e)) {
            record(CodeFact::IMPURE, "", "uses a pointer");
            return {address_of(addressed(address->children().front(), f))};
        }
        if (auto access = dynamic_cast<const Access *>(e)) {
            record(CodeFact::IMPURE, "", "uses a pointer");
            auto address = access->children().front();
            auto value = expr(address, f);
            if (value.null_literal) error("null is only valid as a nullable reference or in a null comparison");
            if (reference(value.type.base_type)) demand(value, "operand");
            auto t = pointee(value);
            const_cast<Access *>(access)->setPointee(t);
            return loaded(t);
        }
        if (dynamic_cast<const ThisExpr *>(e)) {
            if (constructor) {
                initialized(f);
                if (reached && !struct_constructor) error("constructors cannot expose this or call virtual methods");
            }
            return {type(struct_constructor ? VarType::STRUCT : VarType::CLASS, owner)};
        }
        if (auto v = dynamic_cast<const Variable *>(e)) {
            const auto &variable = f.vars.at(v->getVarName()); // check_names rejects the other names
            if (!variable.fixed_array) return {variable.type, variable.nonnull, false, {}, variable.untyped, variable.c_values};
            // As in C, the value of a fixed-size array is the address of its first element.
            return {address_of(variable.type)};
        }
        if (auto cast = dynamic_cast<const AsExp *>(e)) {
            auto value = expr(cast->getValue(), f);
            if (value.null_literal || !is_any(value.type))
                type_error("as.source", "the left side of 'as' must be an 'any' value");
            TypeInfo target = type(VarType::CLASS, cast->getClassName(), true);
            use(target);
            if (!implements(target, value.type.type_name))
                type_error("as.target", "class " + target.type_name + " does not implement " + value.type.type_name);
            return {target, false};
        }
        if (auto m = dynamic_cast<const MemberAccess *>(e)) {
            auto value = member(m, f, false);
            string prefix = path(m);
            if (reached && constructor && value.type.base_type == VarType::STRUCT && prefix.compare(0, 5, "this.") == 0) {
                prefix = prefix.substr(5) + ".";
                for (auto &name : required)
                    if (name.compare(0, prefix.size(), prefix) == 0 && !f.initialized.count(name))
                        error("struct field is copied before initialization");
            }
            return value;
        }
        if (auto a = dynamic_cast<const Assign *>(e)) {
            auto lhs = a->getLeftSide();
            if (!has_place(lhs))
                type_error("assign.target", "only a variable, a field, an element or '*p' can be assigned; use '==' to compare");
            TypeInfo target;
            string untyped;
            bool byte = false; // of a string
            if (auto m = dynamic_cast<MemberAccess *>(lhs)) target = member(m, f, true).type;
            else if (auto index = dynamic_cast<ArrayIndex *>(lhs)) {
                auto arr = expr(index->getPointer(), f);
                indexed(index->getPointer(), arr, f);
                demand(arr, "array receiver"); this->index(index->getIndex(), f);
                auto variable = binding(index->getPointer(), f);
                target = arr.type.get_element_type();
                untyped = arr.untyped;
                byte = arr.type.base_type == VarType::STRING;
                if (arr.type.base_type == VarType::POINTER && !(variable && variable->fixed_array)) {
                    target = pointee(arr);
                    index->setPointee(target);
                }
            } else if (auto var = dynamic_cast<Variable *>(lhs)) {
                auto it = f.vars.find(var->getVarName());
                if (it != f.vars.end()) target = it->second.type;
                // The checks of its indices need the array it was declared with.
                if (it != f.vars.end() && it->second.fixed_array)
                    type_error("array.assign", "the fixed-size array '" + var->getVarName() + "' cannot be assigned; assign its elements");
            } else {
                auto slot = expr(lhs, f);
                if (dynamic_cast<Access *>(lhs)) target = slot.type;
            }
            record_write(lhs, f);
            if (!dynamic_cast<const Variable *>(lhs)) record(CodeFact::IMPURE, "", "changes a field or an array");
            auto value = expr(a->getExpr(), f, &target);
            if (byte) not_number(value, "a byte of a string");
            if (dynamic_cast<ArrayIndex *>(lhs)) stored(a->getExpr(), value, target, "array element", untyped);
            else {
                compatible(value, target, "assignment target");
                in_range(a->getExpr(), target, "assignment target");
                copied(a->getExpr(), value, "the value of another assignment");
            }
            invalidate(f); // includes aliases of mutable field paths
            if (auto var = dynamic_cast<Variable *>(lhs)) {
                auto it = f.vars.find(var->getVarName());
                if (it != f.vars.end()) {
                    it->second.nonnull = value.nonnull && !value.null_literal;
                    it->second.c_values = value.c_values;
                }
            } else if (auto m = dynamic_cast<MemberAccess *>(lhs)) {
                string key = path(m);
                if (constructor && key.compare(0, 5, "this.") == 0) {
                    string name = key.substr(5);
                    f.initialized.insert(name);
                    if (target.base_type == VarType::STRUCT)
                        for (auto &required_name : required)
                            if (required_name.compare(0, name.size() + 1, name + ".") == 0)
                                f.initialized.insert(required_name);
                }
                if (value.nonnull && !value.null_literal && !path(m).empty()) f.fields.insert(path(m));
            }
            if (is_number(target.base_type)) { // the value of the left side
                value.type = target;
                value.c_calls.clear();
            }
            return value;
        }
        if (auto c = dynamic_cast<const ClassInit *>(e)) {
            use(type(VarType::CLASS, c->getClassName()));
            record(CodeFact::IMPURE, "", "creates an object");
            auto it = g_class_defs.find(c->getClassName());
            if (it != g_class_defs.end() && !it->second.constructor && !c->getArgs().empty())
                error("default constructor takes no arguments");
            ctor_arguments(c->getArgs(), it == g_class_defs.end() ? nullptr : it->second.constructor, f, c->getClassName());
            invalidate(f);
            return {type(VarType::CLASS, c->getClassName())};
        }
        if (auto c = dynamic_cast<const StructInit *>(e)) {
            use(type(VarType::STRUCT, c->getStructName()));
            record(CodeFact::IMPURE, "", "creates an object");
            auto it = g_struct_defs.find(c->getStructName());
            auto constructor = it == g_struct_defs.end() ? nullptr : it->second.constructor;
            if (constructor && !constructor->implicit) ctor_arguments(c->getArgs(), constructor, f, c->getStructName());
            else field_arguments(c, f);
            invalidate(f);
            return {type(VarType::STRUCT, c->getStructName())};
        }
        if (auto c = dynamic_cast<const CallFuncExp *>(e)) {
            record(CodeFact::USE_FUNCTION, "", c->getId());
            auto it = functions.find(c->getId());
            if (it != functions.end() && !it->second->isImport()) {
                arguments(c->getArgs(), it->second->getArgs(), f, c->getId());
                invalidate(f);
                auto fn = it->second;
                TypeInfo t = fn->getReturnTypeInfo();
                t.base_type = fn->getRetType(); t.type_name = fn->getRetStructName(); t.is_nullable = fn->isRetNullable();
                if (c->getId() == "main") t = type(VarType::LONG); // it returns an `int` to C, also if it is written with a real type
                return {t, !t.is_nullable};
            }
            auto callee = c_function(c_headers, c->getId());
            if (callee) c_argument_count(c, *callee);
            for (size_t i = 0; i < c->getArgs().size(); ++i) {
                auto arg = c->getArgs()[i];
                auto v = expr(arg, f);
                not_struct(arg, v, "argument to external function " + c->getId());
                if (is_any(v.type))
                    type_error("any.c_argument", "'" + text(v.type) + "' cannot be passed to external function " + c->getId());
                if (!v.null_literal && reference(v.type.base_type) && v.type.base_type != VarType::POINTER)
                    demand(v, "argument to external function " + c->getId());
                if (callee && i < callee->param_types.size()) c_argument(c, *callee, i, v);
            }
            invalidate(f);
            Value result{type(VarType::LONG), true, false, {c->getId()}, "", {c->getId()}};
            if (expected && expected->base_type == VarType::POINTER) {
                settle(result);
                if (!is_float(result.type.base_type)) return {type(VarType::POINTER), false}; // it may be a null address
            }
            return result;
        }
        if (auto c = dynamic_cast<const CallMethodExp *>(e)) {
            auto obj = expr(c->getObject(), f);
            demand(obj, "receiver of method " + c->getMethodName());
            stored_struct(c->getObject(), obj);
            if (obj.type.base_type != VarType::ARRAY)
                record(CodeFact::CALL_METHOD, obj.type.type_name, c->getMethodName(), is_this(c->getObject()));
            if (obj.type.base_type == VarType::STRUCT)
                record_write(c->getObject(), f, false, obj.type.type_name + "." + c->getMethodName());
            if (record_ && reached && !unit.empty() && is_this(c->getObject()))
                record_->self_calls.push_back({owner, const_cast<CallMethodExp *>(c)});
            if (obj.type.base_type == VarType::ARRAY) {
                array_method(c);
                auto element = obj.type.get_element_type();
                if (c->getMethodName() == "push" || c->getMethodName() == "remove") {
                    record_write(c->getObject(), f);
                    record(CodeFact::IMPURE, "", "changes a field or an array");
                }
                if (c->getMethodName() == "remove" && element.base_type == VarType::STRUCT)
                    type_error("struct.element", "'remove' cannot compare structs; build a new array without the element");
                for (auto arg : c->getArgs()) {
                    auto v = expr(arg, f, c->getMethodName() == "push" ? &element : nullptr);
                    if (c->getMethodName() == "push") stored(arg, v, element, "array element", obj.untyped);
                    else {
                        not_struct(arg, v, "argument to " + c->getMethodName());
                        if (v.type.base_type == VarType::STRING || element.base_type == VarType::STRING) {
                            auto wanted = element;
                            wanted.is_nullable = true;
                            compatible(v, wanted, "argument to " + c->getMethodName());
                        } else {
                            // It is compared with the elements, as by `==`.
                            if (is_any(v.type)) check_any({element}, v.type, "comparison");
                            else if (is_any(element)) check_any(v, element, "comparison");
                            equality({element}, v, nullptr, arg);
                        }
                        in_range(arg, element, "argument to " + c->getMethodName(), obj.untyped);
                    }
                }
                invalidate(f);
                return {type(VarType::LONG)};
            }
            if (obj.type.base_type == VarType::STRUCT && g_struct_defs.count(obj.type.type_name)) {
                const auto &def = g_struct_defs.at(obj.type.type_name);
                auto method = def.methods.find(c->getMethodName());
                if (method == def.methods.end()) error("unknown struct method: " + c->getMethodName());
                arguments(c->getArgs(), method->second->params, f, c->getMethodName());
                invalidate(f);
                return {return_type(method->second), !method->second->is_ret_nullable};
            }
            if (g_class_defs.count(obj.type.type_name)) {
                auto method = g_class_defs.at(obj.type.type_name).getMethod(c->getMethodName());
                if (method) {
                    arguments(c->getArgs(), method->params, f, c->getMethodName());
                    invalidate(f);
                    return {return_type(method), !method->is_ret_nullable};
                }
            }
            if (obj.type.base_type != VarType::CLASS)
                error("method receiver is not a struct, class, or array value");
            error("unknown method '" + c->getMethodName() + "' in " + obj.type.type_name);
        }
        if (auto a = dynamic_cast<const ArrayLiteralExp *>(e)) {
            TypeInfo t = expected && expected->base_type == VarType::ARRAY ? *expected : type(VarType::ARRAY, "Array");
            t.is_nullable = false;
            if (!t.generic_args.empty()) {
                for (auto item : a->getElements()) {
                    auto elem = t.get_element_type();
                    stored(item, expr(item, f, &elem), elem, "array literal element");
                }
            } else {
                bool nullable = false, known = false;
                TypeInfo element = type(VarType::LONG);
                for (auto item : a->getElements()) {
                    auto v = expr(item, f);
                    settle(v);
                    if (is_number(v.type.base_type) && !is_float(v.type.base_type))
                        v.type.base_type = integer_element(item, v.type.base_type);
                    nullable = nullable || !v.nonnull || v.null_literal;
                    if (!known && empty_literal(item)) element = v.type;
                    if (v.null_literal || empty_literal(item)) continue;
                    if (v.type.base_type == VarType::STRUCT || (known && element.base_type == VarType::STRUCT))
                        stored(item, v, known ? element : v.type, "array literal element");
                    if (known && (is_any(v.type) || is_any(element)) && v.type.type_name != element.type_name)
                        type_error("any.missing", "array elements have different types; declare the array type");
                    element = known ? common(element, v.type) : v.type;
                    known = true;
                }
                if (is_float(element.base_type)) element.base_type = VarType::DOUBLE;
                element.is_nullable = element.is_nullable || nullable;
                // An inner literal stores its elements as the type that all of them have in common.
                if (element.base_type == VarType::ARRAY)
                    for (auto item : a->getElements()) {
                        auto v = expr(item, f, &element);
                        compatible(v, element, "array literal element");
                    }
                t.generic_args = {element};
            }
            const_cast<ArrayLiteralExp *>(a)->setElementType(t.generic_args[0]);
            return {t};
        }
        if (auto a = dynamic_cast<const ArrayIndex *>(e)) {
            auto array = expr(a->getPointer(), f);
            indexed(a->getPointer(), array, f);
            demand(array, "array receiver"); index(a->getIndex(), f);
            auto variable = binding(a->getPointer(), f);
            bool fixed = variable && variable->fixed_array;
            if (array.type.base_type == VarType::POINTER && !fixed) {
                auto t = pointee(array);
                const_cast<ArrayIndex *>(a)->setPointee(t);
                return loaded(t);
            }
            auto t = array.type.base_type == VarType::ARRAY || fixed ? array.type.get_element_type() : type(VarType::CHAR);
            return {t, !t.is_nullable};
        }
        if (auto logical = dynamic_cast<const LogicalExp *>(e)) {
            auto operand = [&](const Expression *child, Flow &flow) {
                auto value = expr(child, flow);
                if (value.null_literal || reference(value.type.base_type) || value.type.base_type == VarType::STRUCT)
                    error("operands of logical operators must be numbers; compare references with null");
            };
            operand(logical->getLeft(), f);
            if (logical->getRight()) {
                Flow right = f;
                refine(logical->getLeft(), logical->getOp() == LogicalExp::AND, right);
                operand(logical->getRight(), right);
                f = join(f, right); // the right side may not run
            }
            return {type(VarType::LONG)};
        }
        if (auto quantifier = dynamic_cast<const QuantifierExp *>(e)) {
            for (auto end : {quantifier->getLow(), quantifier->getHigh()}) {
                auto value = expr(end, f);
                settle(value);
                if (value.null_literal || reference(value.type.base_type) || value.type.base_type == VarType::STRUCT || is_float(value.type.base_type))
                    type_error("contract.type", "the range of '" + quantifier->name + "' must be given by integers");
            }
            Flow inner = f; // nothing that the body proves is known afterwards
            inner.vars[quantifier->id] = {type(VarType::LONG), true};
            auto value = expr(quantifier->getBody(), inner);
            if (value.null_literal || reference(value.type.base_type) || value.type.base_type == VarType::STRUCT || floating(quantifier->getBody(), inner))
                type_error("contract.type", "the condition for '" + quantifier->name + "' must be an integer, where 0 means that it does not hold");
            f = join(f, inner);
            return {type(VarType::LONG)};
        }
        auto children = e->children();
        bool comparison = dynamic_cast<const EQExp *>(e) || dynamic_cast<const NEExp *>(e);
        bool order = dynamic_cast<const LTExp *>(e) || dynamic_cast<const LEExp *>(e) ||
                     dynamic_cast<const GTExp *>(e) || dynamic_cast<const GEExp *>(e);
        Value left{type(VarType::LONG)}, right = left;
        bool real = false;
        for (size_t i = 0; i < children.size(); ++i) {
            auto value = expr(children[i], f);
            not_struct(children[i], value, "an operand");
            if (comparison && i && is_any(value.type)) check_any(left, value.type, "comparison");
            else if (comparison && i && is_any(left.type)) check_any(value, left.type, "comparison");
            if (!comparison && reference(value.type.base_type) && !(order && is_object(value))) demand(value, "operand");
            if (arithmetic(e) && (value.type.base_type == VarType::ARRAY || value.type.base_type == VarType::CLASS))
                type_error("operand.type", description(value.type) + " cannot be used in arithmetic");
            if (!comparison && value.null_literal) error("null is only valid as a nullable reference or in a null comparison");
            real = real || is_float(value.type.base_type);
            (i ? right : left) = value;
        }
        if (children.size() == 2) string_operands(e, left, right, dynamic_cast<const AddExp *>(e));
        if (comparison || order) comparable(e, left, right, order);
        if (dynamic_cast<const StringExp *>(e) || (dynamic_cast<const AddExp *>(e) &&
            (left.type.base_type == VarType::STRING || right.type.base_type == VarType::STRING))) return {type(VarType::STRING)};
        if (arithmetic(e) && (left.type.base_type == VarType::POINTER || right.type.base_type == VarType::POINTER)) {
            settle(left); settle(right);
            return pointer_arithmetic(e, left, right);
        }
        if (dynamic_cast<const FloatExp *>(e) || (real && arithmetic(e))) return {type(VarType::DOUBLE)};
        if (arithmetic(e)) {
            left.c_calls.insert(right.c_calls.begin(), right.c_calls.end());
            left.c_values.insert(right.c_values.begin(), right.c_values.end());
            return {type(VarType::LONG), true, false, left.c_calls, "", left.c_values};
        }
        return {type(VarType::LONG)};
    }
    static bool is_float(VarType t) { return t == VarType::FLOAT || t == VarType::DOUBLE; }
    bool floating(const Expression *e, Flow &f) {
        if (arithmetic(e)) {
            for (auto child : e->children()) if (floating(child, f)) return true;
            return false;
        }
        auto value = expr(e, f);
        settle(value);
        return is_float(value.type.base_type);
    }
    // The variables and fields in a clause that can be read safely before it
    // is evaluated.
    void collect_values(Expression *e, const Flow &f, const ContractSt *check) {
        if (!e) return;
        for (auto child : parts_of(e)) collect_values(child, f, check);
        string name = path(e);
        if (name.empty() || dynamic_cast<ThisExpr *>(e) || QuantifierExp::binds(name)) return;
        Flow copy = f;
        Value value;
        try {
            value = expr(e, copy);
        } catch (const CompileError &) {
            return; // it needs what an earlier part of the clause proves
        }
        VarType t = value.type.base_type;
        if (t == VarType::STRING ? !value.nonnull : reference(t) || t == VarType::STRUCT) return;
        size_t root = std::min(name.find('.'), name.size());
        auto shown = check->shown.find(name.substr(0, root));
        if (shown != check->shown.end()) name = shown->second + name.substr(root);
        for (auto &other : check->values) if (other.text == name) return;
        check->values.push_back({name, e, t == VarType::STRING ? t : is_float(t) ? VarType::DOUBLE : VarType::LONG});
    }
    // Code made for contracts is not part of what the program does.
    struct InContract {
        NullChecker &c;
        std::set<CodeFact> *facts; string unit; bool constructor;
        explicit InContract(NullChecker &c) : c(c), facts(c.facts), unit(c.unit), constructor(c.constructor) {
            c.facts = c.record_ ? &c.record_->contracts : nullptr;
            c.unit = "contract"; c.constructor = false;
        }
        ~InContract() { c.facts = facts; c.unit = unit; c.constructor = constructor; }
    };
    void check_clause(const ContractSt *check, Flow &f) {
        auto run = [&]() {
            Flow before = f, again = f;
            auto v = expr(check->getCond(), f);
            if (v.null_literal || reference(v.type.base_type) || v.type.base_type == VarType::STRUCT ||
                floating(check->getCond(), again))
                type_error("contract.type", "a condition must be an integer, where 0 means that it does not hold");
            auto saved = facts;
            facts = nullptr;
            check->values.clear();
            collect_values(check->getCond(), before, check);
            // When a `forall` does not hold, its variable still has the number for which it does not.
            auto all = dynamic_cast<const QuantifierExp *>(check->getCond());
            for (; all && all->all; all = dynamic_cast<const QuantifierExp *>(all->getBody()))
                check->values.push_back({all->name, new Variable(all->id), VarType::LONG});
            facts = saved;
        };
        if (check->getKind() == ContractSt::EXPECT) run();
        else {
            if (constructor && check->getKind() != ContractSt::REQUIRES) initialized(f);
            InContract scope(*this);
            run();
        }
        refine(check->getCond(), true, f);
    }
    // What evaluating an expression can change: 1 for fields, 2 also for variables.
    static int effects(const Expression *e) {
        if (!e) return 0;
        if (dynamic_cast<const Assign *>(e)) return 2;
        int result = dynamic_cast<const CallFuncExp *>(e) || dynamic_cast<const CallMethodExp *>(e) ||
                     dynamic_cast<const ClassInit *>(e) || dynamic_cast<const StructInit *>(e);
        for (auto part : parts_of(e)) result = std::max(result, effects(part));
        return result;
    }
    void refine_logical(const LogicalExp *condition, bool truth, Flow &f) {
        auto left = condition->getLeft(), right = condition->getRight();
        if (!right) return refine(left, !truth, f);
        // The right side ran after the left one, and may have undone what it proved.
        int changed = effects(right);
        auto left_was = [&](bool value, Flow &flow) {
            if (changed == 2) return;
            auto fields = flow.fields;
            refine(left, value, flow);
            if (changed) flow.fields = fields;
        };
        bool deciding = condition->getOp() == LogicalExp::OR; // the left value that skips the right side
        if (truth != deciding) { // both sides were evaluated and have this value
            left_was(truth, f);
            refine(right, truth, f);
            return;
        }
        Flow skipped = f, evaluated = f;
        refine(left, deciding, skipped);
        left_was(!deciding, evaluated);
        refine(right, truth, evaluated);
        f = join(skipped, evaluated);
    }
    void refine(const Expression *condition, bool truth, Flow &f) {
        if (auto logical = dynamic_cast<const LogicalExp *>(condition)) return refine_logical(logical, truth, f);
        const Expression *a = nullptr, *b = nullptr;
        bool nonnull = truth;
        if (auto c = dynamic_cast<const NEExp *>(condition)) { a = c->getLeft(); b = c->getRight(); }
        if (auto c = dynamic_cast<const EQExp *>(condition)) { a = c->getLeft(); b = c->getRight(); nonnull = !truth; }
        if (!a) return;
        if (dynamic_cast<const NullExp *>(a)) std::swap(a, b);
        if (!dynamic_cast<const NullExp *>(b)) return;
        string key = path(a);
        if (key.empty()) return;
        auto it = f.vars.find(key);
        if (it != f.vars.end()) it->second.nonnull = nonnull;
        else if (nonnull) f.fields.insert(key);
        else f.fields.erase(key);
    }
    static Flow join(const Flow &a, const Flow &b) {
        if (!a.live) return b;
        if (!b.live) return a;
        Flow result = a;
        for (auto &entry : result.vars) {
            auto it = b.vars.find(entry.first);
            entry.second.nonnull = entry.second.nonnull && it != b.vars.end() && it->second.nonnull;
            if (it != b.vars.end()) entry.second.c_values.insert(it->second.c_values.begin(), it->second.c_values.end());
        }
        for (auto it = result.fields.begin(); it != result.fields.end();)
            if (!b.fields.count(*it)) it = result.fields.erase(it); else ++it;
        for (auto it = result.initialized.begin(); it != result.initialized.end();)
            if (!b.initialized.count(*it)) it = result.initialized.erase(it); else ++it;
        return result;
    }
    static bool same(const Flow &a, const Flow &b) {
        if (a.fields != b.fields || a.initialized != b.initialized || a.vars.size() != b.vars.size()) return false;
        for (auto &v : a.vars) {
            auto it = b.vars.find(v.first);
            if (it == b.vars.end() || v.second.nonnull != it->second.nonnull || v.second.c_values != it->second.c_values) return false;
        }
        return true;
    }
    // Code is generated for the last part of a `for` also when the body always returns.
    void unreached(const Expression *step, Flow f) {
        auto saved = facts;
        facts = nullptr; // it does nothing in the program
        reached = false;
        unused(step, f);
        reached = true;
        facts = saved;
    }
    Flow loop(const Expression *cond, const Statement *body, const Expression *step, Flow entry) {
        Flow head = entry;
        const string start = location;
        for (;;) {
            Flow iteration = head;
            location = start;
            condition(cond, iteration);
            Flow exit = iteration;
            refine(cond, false, exit);
            refine(cond, true, iteration);
            iteration = stmt(body, iteration);
            location = start;
            if (step && iteration.live) unused(step, iteration);
            else if (step) unreached(step, iteration);
            Flow next = join(entry, iteration);
            if (same(head, next)) return exit;
            head = next;
        }
    }
    Flow stmt(const Statement *s, Flow f) {
        if (!s || !f.live) return f;
        if (!s->location.empty() && !dynamic_cast<const Block *>(s)) location = s->location;
        if (auto check = dynamic_cast<const ContractSt *>(s)) {
            check_clause(check, f);
            return f;
        }
        if (auto checks = dynamic_cast<const ContractBlock *>(s)) {
            Flow inner = f;
            for (auto check : checks->getStatements()) inner = stmt(check, inner);
            return f;
        }
        if (auto d = dynamic_cast<const DeclVarSt *>(s)) {
            string name = d->getDecl()->getId();
            if (name.compare(0, 4, "old$") == 0 && facts != (record_ ? &record_->contracts : nullptr)) {
                InContract scope(*this);
                f = stmt(s, f);
                auto t = f.vars.at(name).type.base_type;
                if (t != VarType::STRING && (reference(t) || t == VarType::STRUCT))
                    type_error("contract.old", "'old' can only save a number or a string");
                return f;
            }
        }
        if (auto b = dynamic_cast<const Block *>(s)) {
            map<string, Binding> shadowed;
            std::set<string> declarations;
            for (auto child : b->getStatements()) {
                if (runs_after_return(child)) f = join(f, at_returns);
                if (!f.live) break;
                if (auto d = dynamic_cast<DeclVarSt *>(child)) {
                    string name = d->getDecl()->getId();
                    if (!declarations.count(name) && f.vars.count(name)) shadowed[name] = f.vars.at(name);
                    declarations.insert(name);
                }
                f = stmt(child, f);
            }
            for (auto &name : declarations) {
                if (shadowed.count(name)) f.vars[name] = shadowed.at(name);
                else f.vars.erase(name);
            }
            // Field proofs involving shadowed names cannot escape their lexical scope.
            for (auto it = f.fields.begin(); it != f.fields.end();) {
                string root = it->substr(0, it->find('.'));
                if (declarations.count(root)) it = f.fields.erase(it); else ++it;
            }
        } else if (auto d = dynamic_cast<const DeclVarSt *>(s)) {
            auto decl = d->getDecl();
            auto t = declared(decl);
            use(t);
            if (auto array = dynamic_cast<const DeclArrayVar *>(decl)) {
                if (array->getLength() < 1)
                    type_error("array.length", "the length of array '" + decl->getId() + "' must be at least 1");
                // Nothing would retain and release the elements.
                if (t.base_type == VarType::STRING)
                    type_error("array.reference", "the fixed-size array '" + decl->getId() +
                               "' cannot hold strings; use 'Array<string>'");
                t.is_nullable = t.base_type == VarType::POINTER;
            }
            if (untyped_arrays.count(decl)) t.generic_args.clear();
            bool nonnull = !reference(t.base_type);
            std::set<string> c_values;
            if (auto init = dynamic_cast<InitializedDeclVar *>(decl)) {
                auto v = expr(init->getInit(), f, t.base_type == VarType::INFERRED ? nullptr : &t);
                if (t.base_type == VarType::INFERRED) {
                    settle(v);
                    if (v.null_literal && v.type.base_type != VarType::POINTER)
                        error("cannot infer a type from null; declare an explicit nullable type");
                    t = v.type;
                    // The variable is as wide as the value computed for it.
                    if (!reference(t.base_type) && t.base_type != VarType::STRUCT) t.base_type = canonical_type(t.base_type);
                    t.is_nullable = !v.nonnull;
                    auto previous = inferred.find(decl);
                    if (previous != inferred.end()) t.is_nullable = t.is_nullable || previous->second.is_nullable;
                    inferred[decl] = t;
                }
                compatible(v, t, "variable '" + decl->getId() + "'");
                in_range(init->getInit(), t, "variable '" + decl->getId() + "'");
                // An array declared without a type takes the type of its elements.
                if (t.base_type == VarType::ARRAY && t.generic_args.empty()) {
                    t.generic_args = {v.type.get_element_type()};
                    untyped_arrays.insert(decl);
                    decl->setTypeInfo(t);
                }
                copied(init->getInit(), v, "the value of variable '" + decl->getId() + "'");
                nonnull = v.nonnull && !v.null_literal;
                c_values = v.c_values;
            } else if (auto array = dynamic_cast<InitializedDeclArrayVar *>(decl)) {
                size_t length = array->getLength(), count = array->getValues().size();
                if (count > length)
                    type_error("array.initializer", "array '" + decl->getId() + "' has " + std::to_string(length) +
                               (length == 1 ? " element, but " : " elements, but ") + std::to_string(count) + " initial values");
                for (auto value : array->getValues()) {
                    compatible(expr(value, f), t, "fixed array element");
                    in_range(value, t, "fixed array element");
                }
            } else if (reference(t.base_type) && !t.is_nullable) {
                error("non-null variable '" + decl->getId() + "' requires an initializer");
            }
            for (auto it = f.fields.begin(); it != f.fields.end();)
                if (it->substr(0, it->find('.')) == decl->getId()) it = f.fields.erase(it); else ++it;
            auto start = dynamic_cast<InitializedDeclVar *>(decl);
            bool untyped = start && dynamic_cast<ArrayLiteralExp *>(start->getInit()) && (inferred.count(decl) || untyped_arrays.count(decl));
            f.vars[decl->getId()] = {t, nonnull, dynamic_cast<DeclArrayVar *>(decl) != nullptr,
                                     untyped ? (decl->isConst() ? "let " : "var ") + decl->getId() : "", c_values};
        } else if (auto i = dynamic_cast<const IfSt *>(s)) {
            condition(i->getCond(), f);
            auto yes = f, no = f;
            refine(i->getCond(), true, yes); refine(i->getCond(), false, no);
            // In the order of the program, so that the first mistake is the one that is reported.
            yes = stmt(i->getTrueSt(), yes);
            no = stmt(i->getFalseSt(), no);
            f = join(yes, no);
        } else if (auto w = dynamic_cast<const WhileSt *>(s)) {
            f = loop(w->getCond(), w->getBody(), nullptr, f);
        } else if (auto l = dynamic_cast<const ForSt *>(s)) {
            unused(l->getInit(), f);
            f = loop(l->getCond(), l->getBody(), l->getProceed(), f);
        } else if (auto r = dynamic_cast<const ReturnSt *>(s)) {
            auto v = expr(r->getExpr(), f, &result);
            if (constructor) {
                // Nothing uses the value, so it can have any type but a struct, which needs a place.
                if (v.type.base_type == VarType::STRUCT) compatible(v, type(VarType::LONG), "return value");
                initialized(f);
                at_returns = join(at_returns, f);
            } else {
                compatible(v, result, "return value");
                in_range(r->getExpr(), result, "return value");
                copied(r->getExpr(), v, "a return value");
            }
            f.live = false;
        } else if (auto e = dynamic_cast<const ExpressionSt *>(s)) {
            unused(e->getExpr(), f);
        }
        else if (auto c = dynamic_cast<const CallMethodSt *>(s)) expr(c->getCall(), f);
        else if (auto c = dynamic_cast<const CallFuncSt *>(s)) {
            CallFuncExp call(c->getId(), c->getArgs());
            not_struct(&call, expr(&call, f), "a statement; store the result in a variable");
        }
        return f;
    }
    Flow params(const vector<DeclVar *> &parameters) {
        Flow f;
        for (auto p : parameters) {
            auto t = declared(p); use(t); f.vars[p->getId()] = {t, !t.is_nullable};
        }
        return f;
    }
    void body(const Statement *body, const vector<DeclVar *> &parameters) {
        if (!constructor) use(result);
        at_returns.live = false;
        Flow f = stmt(body, params(parameters));
        if (constructor && f.live) initialized(f);
        if (!constructor && reference(result.base_type) && !result.is_nullable && f.live)
            error("non-null return value is not provided on every path");
    }
    void use_fields(const vector<FieldInfo> &fields) {
        unit = "constructor";
        for (auto &field : fields) use(field_type(field));
    }
public:
    explicit NullChecker(CodeRecord *record) : record_(record), facts(record ? &record->code : nullptr) {}
    // `name$body` is what the user wrote as `name`.
    static string source_name(const string &name) { return name.substr(0, name.find('$')); }
    void check(const vector<Function *> &program) {
        for (auto f : program) {
            functions[f->getName()] = f;
            if (auto header = dynamic_cast<ImportCHeader *>(f)) c_headers.push_back(header->getHeaderPath());
        }
        for (auto &entry : g_class_defs) {
            const auto &c = entry.second;
            owner = c.name; context = owner + ".constructor"; location = c.location;
            constructor = true; struct_constructor = false; required.clear();
            use_fields(c.fields);
            collect_required(c.fields);
            if (c.constructor) body(c.constructor->body, c.constructor->param_decls);
            else if (!required.empty()) error("a constructor must initialize non-null reference fields");
            constructor = false; required.clear();
            for (auto &m : c.methods) {
                auto method = m.second;
                if (method->class_name != owner) continue;
                location = method->location;
                unit = method->generated ? "" : source_name(method->name);
                if (!method->body) continue;
                context = owner + "." + source_name(method->name);
                result = return_type(method);
                body(method->body, method->params);
            }
            unit.clear();
            for (auto method : c.trait_defaults) {
                context = owner + "." + method->name; location = method->location;
                result = return_type(method);
                body(method->body, method->params);
            }
        }
        for (auto &entry : g_struct_defs) {
            const auto &s = entry.second;
            owner = s.name; context = owner + ".constructor"; location = s.location;
            constructor = struct_constructor = true; required.clear();
            use_fields(s.fields);
            collect_required(s.fields);
            if (s.constructor) body(s.constructor->body, s.constructor->param_decls);
            else if (!required.empty()) error("a constructor must initialize non-null reference fields");
        }
        owner.clear(); constructor = struct_constructor = false; required.clear();
        for (auto f : program) {
            if (f->isImport()) continue;
            context = f->label.empty() ? source_name(f->getName()) : "example \"" + f->label + "\""; location = f->location;
            owner = f->getReceiverStruct();
            unit = f->generated ? "" : owner.empty() ? context : context.substr(owner.size() + 1);
            struct_constructor = !owner.empty(); // value-type this, without constructor restrictions
            result = f->getReturnTypeInfo();
            result.base_type = f->getRetType(); result.type_name = f->getRetStructName(); result.is_nullable = f->isRetNullable();
            body(f->getBody(), f->getArgs());
        }
        for (auto &entry : inferred) {
            auto t = entry.second;
            if (reference(t.base_type) || t.base_type == VarType::STRUCT) {
                string name = t.type_name;
                if (t.base_type == VarType::ARRAY) {
                    auto element = t.get_element_type();
                    string element_name = element.type_name;
                    if (element.base_type == VarType::POINTER) element_name = "pointer";
                    if (element_name.empty()) element_name = element.base_type == VarType::STRING ? "string" :
                                                                  element.base_type == VarType::INT ? "int" : "long";
                    name = "Array<" + element_name + ">";
                }
                entry.first->resolveReferenceType(t, name);
            }
        }
    }
};
} // namespace

void check_null_safety(const vector<Function *> &program, CodeRecord *record) {
    NullChecker(record).check(program);
}
