/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
#include "../include/syntax_dump.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <typeinfo>

#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "../include/typechecker.hpp"

namespace fs = std::filesystem;

namespace {

// Every byte that is not printable ASCII, and '"' and '\', as '\' and two hexadecimal
// digits: the same rule as for a string in LLVM IR.
string quoted(const string &text) {
    string out = "\"";
    for (unsigned char c : text) {
        char escaped[4];
        snprintf(escaped, sizeof(escaped), "\\%02X", c);
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') out += (char)c;
        else out += escaped;
    }
    return out + "\"";
}

string number(double value) {
    char text[40];
    snprintf(text, sizeof(text), "%.17g", value);
    return text;
}

string token_text(const Token &token) {
    switch ((int)token.type) {
        case Token::TK_EOF: return "EOF";
        case Token::TK_INT: return "INT " + to_string(token.int_val);
        case Token::TK_FLOAT: return "FLOAT " + number(token.float_val);
        case Token::TK_RAWSTRING: return "STRING " + quoted(token.id);
        case Token::TK_ID: return "ID " + token.id;
        case Token::TK_EQ: return "==";
        case Token::TK_NE: return "!=";
        case Token::TK_LE: return "<=";
        case Token::TK_GE: return ">=";
        case Token::TK_AND: return "&&";
        case Token::TK_OR: return "||";
        case Token::TK_IMPLIES: return "==>";
        case Token::TK_ARROW: return "->";
        case Token::TK_RANGE: return "..";
        case Token::KW_INT: return "int";
        case Token::KW_CHAR: return "char";
        case Token::KW_LONG: return "long";
        case Token::KW_FLOAT: return "float";
        case Token::KW_DOUBLE: return "double";
        case Token::KW_STRING: return "string";
        case Token::KW_POINTER: return "pointer";
        case Token::KW_IF: return "if";
        case Token::KW_ELSE: return "else";
        case Token::KW_WHILE: return "while";
        case Token::KW_FOR: return "for";
        case Token::KW_RETURN: return "return";
        case Token::KW_FUNC: return "func";
        case Token::KW_IMPORT: return "import";
        case Token::KW_VAR: return "var";
        case Token::KW_LET: return "let";
        case Token::KW_WEAK: return "weak";
        case Token::KW_STRUCT: return "struct";
        case Token::KW_CLASS: return "class";
        case Token::KW_TRAIT: return "trait";
        case Token::KW_IMPL: return "impl";
        case Token::KW_CONSTRUCTOR: return "constructor";
        case Token::KW_THIS: return "this";
        case Token::KW_NULL: return "null";
        case Token::KW_ABSTRACT: return "abstract";
        case Token::KW_OVERRIDE: return "override";
        case Token::KW_SUPER: return "super";
        default: return string(1, (char)token.type); // an operator is its character
    }
}

string type_name(const TypeInfo &type) {
    string name = type.type_name;
    if (!type.flow.empty()) {
        name = type.flow;
    } else if (is_trait_name(name)) {
        name = "any " + name;
    } else if (name.empty()) {
        switch (type.base_type) {
            case VarType::CHAR: name = "char"; break;
            case VarType::INT: name = "int"; break;
            case VarType::FLOAT: name = "float"; break;
            case VarType::DOUBLE: name = "double"; break;
            case VarType::STRING: name = "string"; break;
            case VarType::POINTER: name = "pointer"; break;
            case VarType::INFERRED: name = "auto"; break;
            default: name = "long";
        }
    }
    for (size_t i = 0; i < type.generic_args.size(); i++)
        name += (i ? ", " : "<") + type_name(type.generic_args[i]);
    if (!type.generic_args.empty()) name += ">";
    return name + (type.is_nullable && type.base_type != VarType::POINTER ? "?" : "");
}

// The declared type, or what the parser can tell from the initial value.
string type_name(const DeclVar *decl) {
    if (auto array = dynamic_cast<const DeclArrayVar *>(decl))
        return type_name(TypeInfo{decl->getType(), "", false, {}, ""}) + "[" + to_string(array->getLength()) + "]";
    TypeInfo type = decl->getTypeInfo();
    type.base_type = decl->getType();
    if (type.type_name.empty()) type.type_name = decl->getStructName();
    return type_name(type);
}

// "line:column" of a "file:line:column", or "-" when the tree has no position.
string position(const string &location) {
    if (location.empty()) return "-";
    size_t column = location.rfind(':');
    size_t line = column ? location.rfind(':', column - 1) : string::npos;
    return line == string::npos ? location : location.substr(line + 1);
}

class TreeWriter {
    ostream &_out;
    int _depth = 0;

    // One line, and one level deeper what `children` writes.
    void node(const string &text, const std::function<void()> &children = [] {}) {
        _out << string(_depth * 2, ' ') << text << "\n";
        _depth++;
        children();
        _depth--;
    }

    void expressions(const vector<Expression *> &list) { for (auto e : list) expression(e); }

    void expression(const Expression *e) {
        if (auto x = dynamic_cast<const FlowStateExp *>(e)) // before IntExp, its base
            return node("state " + position(x->at.location()) + " " + x->flow + "." + x->name);
        if (auto x = dynamic_cast<const IntExp *>(e)) return node("int - " + to_string(x->getValue()));
        if (auto x = dynamic_cast<const FloatExp *>(e)) return node("float - " + number(x->getValue()));
        if (auto x = dynamic_cast<const StringExp *>(e)) return node("string - " + quoted(x->getString()));
        if (auto x = dynamic_cast<const NullExp *>(e))
            return node(x->getNullType() == VarType::POINTER ? "pointer.null -" : "null -");
        if (dynamic_cast<const ThisExpr *>(e)) return node("this -");
        if (auto x = dynamic_cast<const Variable *>(e)) return node("name " + position(x->location) + " " + x->getVarName());
        if (auto x = dynamic_cast<const Assign *>(e))
            return node("assign -", [&] { expressions({x->getLeftSide(), x->getExpr()}); });
        if (auto x = dynamic_cast<const StructInit *>(e)) // parts_of leaves out the names of the fields
            return node("new-struct " + position(x->location) + " " + x->getStructName(), [&] { expressions(x->getArgs()); });
        node(operation(e), [&] { expressions(parts_of(e)); });
    }

    // The line of an expression that contains only those of parts_of.
    string operation(const Expression *e) {
        if (auto x = dynamic_cast<const CallFuncExp *>(e)) return "call " + position(x->location) + " " + x->getId();
        if (auto x = dynamic_cast<const CallMethodExp *>(e)) return "call-method " + position(x->location) + " " + x->getMethodName();
        if (auto x = dynamic_cast<const ClassInit *>(e)) return "new-class " + position(x->location) + " " + x->getClassName();
        if (auto x = dynamic_cast<const MemberAccess *>(e)) return "member - " + x->getMember();
        if (auto x = dynamic_cast<const ArrayIndex *>(e)) return "index " + position(x->location);
        if (auto x = dynamic_cast<const AsExp *>(e)) return "as - " + x->getClassName();
        if (auto x = dynamic_cast<const AddExp *>(e)) return "add " + position(x->location);
        if (auto x = dynamic_cast<const SubExp *>(e)) return "sub " + position(x->location);
        if (auto x = dynamic_cast<const MulExp *>(e)) return "mul " + position(x->location);
        if (auto x = dynamic_cast<const DivExp *>(e)) return "div " + position(x->location);
        if (auto x = dynamic_cast<const ModExp *>(e)) return "mod " + position(x->location);
        if (auto x = dynamic_cast<const LogicalExp *>(e))
            return x->getOp() == LogicalExp::NOT ? "not -" : x->getOp() == LogicalExp::AND ? "and -" : x->implication ? "implies -" : "or -";
        if (dynamic_cast<const EQExp *>(e)) return "eq -";
        if (dynamic_cast<const NEExp *>(e)) return "ne -";
        if (dynamic_cast<const LTExp *>(e)) return "lt -";
        if (dynamic_cast<const LEExp *>(e)) return "le -";
        if (dynamic_cast<const GTExp *>(e)) return "gt -";
        if (dynamic_cast<const GEExp *>(e)) return "ge -";
        if (dynamic_cast<const Address *>(e)) return "address -";
        if (dynamic_cast<const Access *>(e)) return "deref -";
        if (dynamic_cast<const ArrayLiteralExp *>(e)) return "array -";
        unknown(e);
    }

    void statement(const Statement *s) {
        const string at = position(s->location);
        if (auto x = dynamic_cast<const Block *>(s))
            return node("block " + at, [&] { for (auto inner : x->getStatements()) statement(inner); });
        if (auto x = dynamic_cast<const DeclVarSt *>(s)) return declaration(x->getDecl(), at);
        if (auto x = dynamic_cast<const ExpressionSt *>(s)) return node("expr " + at, [&] { expression(x->getExpr()); });
        if (auto x = dynamic_cast<const CallMethodSt *>(s)) return node("expr " + at, [&] { expression(x->getCall()); });
        if (auto x = dynamic_cast<const ReturnSt *>(s)) return node("return " + at, [&] { expression(x->getExpr()); });
        if (auto x = dynamic_cast<const IfSt *>(s))
            return node("if " + at, [&] {
                expression(x->getCond());
                statement(x->getTrueSt());
                if (x->getFalseSt()) statement(x->getFalseSt());
            });
        if (auto x = dynamic_cast<const WhileSt *>(s))
            return node("while " + at, [&] {
                expression(x->getCond());
                statement(x->getBody());
            });
        if (auto x = dynamic_cast<const ForSt *>(s))
            return node("for " + at, [&] {
                expressions({x->getInit(), x->getCond(), x->getProceed()});
                statement(x->getBody());
            });
        unknown(s);
    }

    void declaration(const DeclVar *decl, const string &at) {
        node((decl->isConst() ? "let " : "var ") + at + " " + decl->getId() + " " + type_name(decl), [&] {
            if (auto array = dynamic_cast<const InitializedDeclArrayVar *>(decl))
                node("values -", [&] { expressions(array->getValues()); });
            if (auto variable = dynamic_cast<const InitializedDeclVar *>(decl)) expression(variable->getInit());
        });
    }

    void body(const vector<DeclVar *> &params, const Statement *code) {
        for (auto param : params)
            node(string(param->isConst() ? "let-param" : "param") + " - " + param->getId() + " " + type_name(param));
        if (code) statement(code);
    }

    void method(const string &kind, const MethodInfo &method) {
        node(kind + " " + method.location + " " + method.name + " " + (method.trait.empty() ? "-" : method.trait) + " " +
                 (method.has_ret_type ? type_name(method.ret_type_info) : "-"),
             [&] { body(method.params, method.body); });
    }

    // What structs and classes have in common.
    template <typename Info>
    void members(const Info &info) {
        for (auto &implemented : info.traits) node("impl " + implemented.second + " " + implemented.first);
        for (auto &field : info.fields)
            node(string(field.is_weak ? "weak-field" : "field") + " - " + field.name + " " + type_name(field.type_info));
        if (info.constructor) node("constructor -", [&] { body(info.constructor->param_decls, info.constructor->body); });
    }

    [[noreturn]] void unknown(const Node *node) {
        throw std::logic_error(string("the syntax tree has an unknown node: ") + typeid(*node).name());
    }

 public:
    explicit TreeWriter(ostream &out) : _out(out) {}

    // A type without a location is only known from its spec.
    void type(const StructDefInfo &info) {
        if (info.location.empty()) return;
        node("struct " + info.location + " " + info.name, [&] {
            members(info);
            for (auto &entry : info.methods) method("method", *entry.second);
        });
    }

    void type(const ClassDefInfo &info) {
        if (info.location.empty()) return;
        node((info.is_trait ? "trait " : "class ") + info.location + " " + info.name, [&] {
            members(info);
            for (auto entry : info.vtable_methods) {
                if (entry->name.empty()) node("no-method -"); // the slot of a trait that the class does not implement
                else method("method", *entry);
            }
            for (auto entry : info.trait_defaults) method("default", *entry);
        });
    }

    void function(const Function *function) {
        if (auto header = dynamic_cast<const ImportCHeader *>(function))
            return node("include - " + quoted(header->getHeaderPath()));
        if (function->isImport()) return node("import " + function->location + " " + function->getName());
        // Its parameters and its body are in the struct.
        if (!function->getReceiverStruct().empty())
            return node("struct-method " + function->location + " " + function->getName());
        node("func " + function->location + " " + function->getName() + " " +
                 (function->hasExplicitRetType() ? type_name(function->getReturnTypeInfo()) : "-"),
             [&] { body(function->getArgs(), function->getBody()); });
    }
};

} // namespace

void print_tokens(const string &filepath, ostream &out) {
    if (!fs::exists(filepath)) throw runtime_error("file not found: " + filepath);
    const string path = fs::weakly_canonical(filepath).string();
    ifstream file(path);
    if (!file.is_open()) throw runtime_error("cannot open file: " + filepath);
    const string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    for (auto &token : Lexer().lex(source, display_path(path)))
        out << token.line << ":" << token.column << " " << token_text(token) << "\n";
}

void print_syntax_tree(const string &filepath, ostream &out) {
    Parser parser;
    TreeWriter writer(out);
    auto &functions = parser.parse_syntax(filepath);
    for (auto &entry : parser.getStructDefs()) writer.type(entry.second);
    for (auto &entry : parser.getClassDefs()) writer.type(entry.second);
    for (auto function : functions) writer.function(function);
}
