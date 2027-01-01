/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
// The rules read the tokens of one file instead of its syntax tree: the tree has
// no positions for names, and it holds the imported files and the methods that
// the compiler adds as well. The parser has accepted the program before, so the
// code here can rely on the syntax.
#include "../include/lint.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

#include "../include/lexer.hpp"
#include "../include/parser.hpp"
#include "../include/settings.hpp"

namespace fs = std::filesystem;

const LintRules &default_lint_rules() {
    static const LintRules rules = {
        {"naming", {"warning"}},
        {"unused_variable", {"warning"}},
        {"unused_parameter", {"warning"}},
        {"unused_import", {"warning"}},
        {"unreachable", {"warning"}},
        {"empty_block", {"warning"}},
        {"prefer_let", {"warning"}},
        {"max_function_lines", {"warning", 60}},
        {"max_parameters", {"warning", 6}},
        {"max_depth", {"warning", 4}},
    };
    return rules;
}

// {"lint": {"rules": {"<rule>": "<severity>" or {"severity": "<severity>", "max": <number>}}}}
LintRules lint_rules_for(const string &file) {
    LintRules rules = default_lint_rules();
    SettingsFinder finder;
    auto settings = finder.find(file);
    auto lint = settings ? settings->root.get("lint", JsonValue::OBJECT, "lint") : nullptr;
    if (!lint) return rules;
    lint->allow_only({"rules"}, "lint");
    auto given = lint->get("rules", JsonValue::OBJECT, "lint.rules");
    if (!given) return rules;
    vector<string> names;
    for (auto &rule : rules) names.push_back(rule.first);
    given->allow_only(names, "lint.rules");
    for (auto &item : given->items) {
        LintRule &rule = rules.at(item.key);
        string path = "lint.rules." + item.key;
        auto severity = &item;
        if (item.kind == JsonValue::OBJECT) {
            item.allow_only(rule.max ? vector<string>{"severity", "max"} : vector<string>{"severity"}, path);
            severity = item.get("severity", JsonValue::STRING, path + ".severity");
            if (auto max = item.get("max", JsonValue::NUMBER, path + ".max")) {
                if (max->number < 1 || max->number > 1000000 || max->number != (int)max->number)
                    settings_error(max->location, "'" + path + ".max' must be a whole number from 1 to 1000000");
                rule.max = (int)max->number;
            }
        }
        if (!severity) continue;
        if (severity->kind != JsonValue::STRING ||
            (severity->text != "off" && severity->text != "warning" && severity->text != "error"))
            settings_error(severity->location, "the severity of '" + path + "' must be \"off\", \"warning\" or \"error\"");
        rule.severity = severity->text;
    }
    return rules;
}

namespace {

typedef std::pair<int, int> Place; // line and column

string read_source(const string &path) {
    std::ifstream file(path);
    if (!file.is_open()) throw std::runtime_error("cannot open file: " + path);
    return string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

bool ends_with(const string &text, const string &end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

bool is_dorothy_file(const string &path) { return ends_with(path, ".dorothy"); }
bool is_spec_file(const string &path) { return ends_with(path, ".spec.dorothy"); }

struct Comment {
    Place at;
    string text; // after the slashes
};

// The lexer drops comments.
vector<Comment> find_comments(const string &source) {
    vector<Comment> comments;
    int line = 1;
    size_t line_start = 0;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\n') {
            line++;
            line_start = i + 1;
        } else if (source[i] == '\'') {
            i += 2;
        } else if (source[i] == '"') {
            for (++i; i < source.size() && source[i] != '"'; ++i) {
                if (source[i] == '\\') ++i;
                if (i < source.size() && source[i] == '\n') {
                    line++;
                    line_start = i + 1;
                }
            }
        } else if (source.compare(i, 2, "//") == 0) {
            size_t end = std::min(source.find('\n', i), source.size());
            comments.push_back({{line, (int)(i - line_start) + 1}, source.substr(i + 2, end - i - 2)});
            i = end - 1;
        }
    }
    return comments;
}

string trim(const string &text) {
    size_t begin = text.find_first_not_of(" \t\r"), end = text.find_last_not_of(" \t\r");
    return begin == string::npos ? "" : text.substr(begin, end - begin + 1);
}

// What a file and everything it imports declare.
struct Declarations {
    std::set<string> names, headers;
};

void collect_declarations(const string &path, std::set<string> &visited, Declarations &found) {
    string canonical = fs::weakly_canonical(fs::path(path)).string();
    if (!visited.insert(canonical).second) return;
    auto tokens = Lexer().lex(read_source(canonical), canonical);
    string folder = fs::path(canonical).parent_path().string();
    int depth = 0;
    for (size_t i = 0; i + 1 < tokens.size(); ++i) {
        auto type = tokens[i].type;
        const Token &next = tokens[i + 1];
        if (type == (Token::Type)'{') depth++;
        if (type == (Token::Type)'}') depth--;
        if (depth != 0) continue;
        if (type == Token::KW_IMPORT && next.type == Token::TK_RAWSTRING) {
            if (is_dorothy_file(next.id)) collect_declarations(Parser::resolve_path(next.id, folder), visited, found);
            else found.headers.insert(next.id);
        } else if (next.type == Token::TK_ID &&
                   (type == Token::KW_CLASS || type == Token::KW_STRUCT || type == Token::KW_TRAIT || type == Token::KW_IMPL ||
                    type == Token::KW_FUNC || type == Token::KW_FOR || type == Token::KW_IMPORT ||
                    (type == Token::TK_ID && tokens[i].id == "stereotype"))) {
            found.names.insert(next.id);
        }
    }
}

class Linter {
public:
    Linter(const string &path, const LintRules &rules)
        : _path(fs::weakly_canonical(fs::path(path)).string()), _rules(rules) {
        string source = read_source(_path);
        _tokens = Lexer().lex(source, display_path(_path));
        // So that looking a few tokens ahead needs no check.
        for (int i = 0; i < 3; ++i) _tokens.push_back(_tokens.back());
        _comments = find_comments(source);
        read_ignore_comments();
    }

    vector<Diagnostic> run() {
        while (!at(Token::TK_EOF)) top_level();
        check_imports();
        std::stable_sort(_found.begin(), _found.end(),
                         [](const Finding &a, const Finding &b) { return a.at < b.at; });
        vector<Diagnostic> diagnostics;
        for (auto &finding : _found) diagnostics.push_back(finding.diagnostic);
        return diagnostics;
    }

    // The specs that the file imports.
    vector<string> spec_files() const {
        vector<string> files;
        for (auto &import : _imports) if (import.is_file && is_spec_file(import.name)) files.push_back(resolve(import));
        return files;
    }

private:
    struct Finding {
        Place at;
        Diagnostic diagnostic;
    };
    struct Variable {
        Token name;
        bool is_parameter;
        bool can_be_let; // declared with `var` and a value
        bool fixed_array; // declared as `T[n]`
        bool read = false, written = false;
    };
    // The function being read.
    struct Body {
        string target;
        vector<Variable> variables;
        vector<map<string, size_t>> scopes;
        // By name only, for what the scopes here do not decide: the compiler
        // treats some things alike in the whole function.
        std::set<string> reassigned, unresolved;
        int depth = 0;
        bool too_deep = false;
    };
    struct Import {
        Token at;
        string name; // a function or a file
        bool is_file;
    };

    string _path;
    LintRules _rules;
    vector<Token> _tokens;
    vector<Comment> _comments;
    map<int, std::set<string>> _ignored; // by line
    std::set<string> _ignored_in_file;
    vector<Finding> _found;
    vector<Import> _imports;
    std::set<string> _headers;
    Body _body;
    int _pos = 0;

    // ===== Findings =====

    void add(const string &code, const string &severity, const Token &at, const string &target, const string &message) {
        Diagnostic d;
        d.code = "lint." + code;
        d.severity = severity;
        d.target = target;
        d.message = message;
        d.location = at.location();
        _found.push_back({{at.line, at.column}, d});
    }

    void report(const string &rule, const Token &at, const string &target, const string &message) {
        const string &severity = _rules.at(rule).severity;
        if (severity == "off" || _ignored_in_file.count(rule)) return;
        auto line = _ignored.find(at.line);
        if (line != _ignored.end() && line->second.count(rule)) return;
        add(rule, severity, at, target, message);
    }

    // lint:ignore <rule>, ...[: reason]       this line, or the next one with code
    // lint:ignore-file <rule>, ...[: reason]  the whole file
    void read_ignore_comments() {
        std::set<int> lines;
        for (auto &token : _tokens) if (token.type != Token::TK_EOF) lines.insert(token.line);
        for (auto &comment : _comments) {
            string text = trim(comment.text);
            size_t space = text.find_first_of(" \t");
            string word = text.substr(0, space);
            if (word.size() <= 5 || word.compare(0, 5, "lint:") != 0) continue;
            Token at;
            at.line = comment.at.first;
            at.column = comment.at.second;
            at.file = _tokens.back().file;
            auto reject = [&](const string &message) { add("invalid_ignore", "warning", at, "", message); };
            if (word != "lint:ignore" && word != "lint:ignore-file") {
                reject("unknown comment '" + word + "'; write 'lint:ignore' or 'lint:ignore-file'");
                continue;
            }
            auto *ignored = &_ignored_in_file;
            if (word == "lint:ignore") {
                auto line = lines.lower_bound(at.line);
                ignored = &_ignored[line == lines.end() ? at.line : *line];
            }
            string names = space == string::npos ? "" : text.substr(space);
            names = names.substr(0, names.find(':')) + ",";
            for (size_t begin = 0, comma; (comma = names.find(',', begin)) != string::npos; begin = comma + 1) {
                string name = trim(names.substr(begin, comma - begin));
                if (name.empty()) reject("'" + word + "' needs the name of a rule");
                else if (!_rules.count(name)) reject("there is no rule '" + name + "'");
                else ignored->insert(name);
            }
        }
    }

    // ===== Tokens =====

    bool is(int i, int type) const { return _tokens[i].type == (Token::Type)type; }
    bool at(int type) const { return is(_pos, type); }
    bool at_word(const char *word) const { return at(Token::TK_ID) && _tokens[_pos].id == word; }
    bool take(int type) {
        if (!at(type)) return false;
        _pos++;
        return true;
    }

    // The position of `type` from `i` on, outside of any brackets opened there.
    int find(int i, int type) const {
        for (int depth = 0; !is(i, Token::TK_EOF); ++i) {
            if (depth == 0 && is(i, type)) return i;
            if (is(i, '(') || is(i, '[') || is(i, '{')) depth++;
            if (is(i, ')') || is(i, ']') || is(i, '}')) depth--;
        }
        return i;
    }

    // ===== Declarations =====

    void top_level() {
        if (at(Token::KW_IMPORT)) {
            Token keyword = _tokens[_pos++];
            Token name = _tokens[_pos++];
            take(';');
            if (name.type == Token::TK_RAWSTRING && !is_dorothy_file(name.id)) _headers.insert(name.id);
            else _imports.push_back({keyword, name.id, name.type == Token::TK_RAWSTRING});
        } else if (take(Token::KW_CLASS) || take(Token::KW_STRUCT)) {
            type_body(type_name());
        } else if (take(Token::KW_TRAIT)) {
            string name = type_name();
            methods(name, true, true);
        } else if (take(Token::KW_IMPL)) {
            string name = _tokens[_pos++].id;
            bool of_trait = take(Token::KW_FOR);
            if (of_trait) name = _tokens[_pos++].id;
            methods(name, !of_trait, of_trait);
        } else if (at(Token::KW_FUNC)) {
            function("", true, false);
        } else if (at_word("spec") || at_word("stereotype")) {
            spec();
        } else if (at_word("example")) {
            example();
        } else {
            _pos++;
        }
    }

    void check_name(const Token &name, const char *what, bool upper, const string &owner) {
        bool first = upper ? isupper(name.id[0]) : islower(name.id[0]);
        if (first && name.id.find('_') == string::npos) return;
        report("naming", name, owner.empty() ? name.id : owner + "." + name.id,
               string(what) + " '" + name.id + "' is not in " + (upper ? "UpperCamelCase" : "lowerCamelCase"));
    }

    string type_name() {
        Token name = _tokens[_pos++];
        check_name(name, "type", true, "");
        return name.id;
    }

    void type_body(const string &type) {
        take('{');
        while (!take('}') && !at(Token::TK_EOF)) {
            if (at(Token::KW_CONSTRUCTOR)) {
                Token keyword = _tokens[_pos++];
                callable(keyword, type + ".constructor", false);
                continue;
            }
            take(Token::KW_WEAK);
            take(Token::KW_VAR);
            check_name(_tokens[_pos], "property", false, type);
            _pos = find(_pos, ';') + 1;
        }
    }

    // `own_names`: the names are chosen here. `fixed`: the parameters have to be
    // there even if the body does not need them.
    void methods(const string &type, bool own_names, bool fixed) {
        take('{');
        while (!take('}') && !at(Token::TK_EOF)) function(type, own_names, fixed);
    }

    void function(const string &type, bool own_name, bool fixed) {
        Token keyword = _tokens[_pos++];
        Token name = _tokens[_pos++];
        if (own_name) check_name(name, type.empty() ? "function" : "method", false, type);
        // The limit on parameters is reported where they are chosen.
        callable(name, type.empty() ? name.id : type + "." + name.id, fixed, own_name, keyword.line);
    }

    // (name: type, ...)
    vector<Token> parameters(const string &target) {
        vector<Token> names;
        int close = find(_pos + 1, ')');
        for (int i = _pos + 1; i < close; ++i)
            if (is(i, Token::TK_ID) && is(i + 1, ':')) {
                check_name(_tokens[i], "parameter", false, target);
                names.push_back(_tokens[i]);
            }
        _pos = close + 1;
        return names;
    }

    // From '(' to the end of the body.
    void callable(const Token &name, const string &target, bool fixed, bool own_signature = true, int first_line = 0) {
        _body = Body();
        _body.target = target;
        _body.scopes.push_back({});
        auto names = parameters(target);
        for (auto &parameter : names) declare(parameter, true, false);
        int max = _rules.at("max_parameters").max;
        if (own_signature && (int)names.size() > max)
            report("max_parameters", name, target, "'" + target + "' has " + std::to_string(names.size()) +
                                                       " parameters; the limit is " + std::to_string(max));
        while (!at('{') && !at(';')) _pos++; // the return type
        if (take(';')) return;
        block(true);
        int lines = _tokens[_pos - 1].line - (first_line ? first_line : name.line) + 1;
        max = _rules.at("max_function_lines").max;
        if (lines > max)
            report("max_function_lines", name, target, "'" + target + "' has " + std::to_string(lines) +
                                                           " lines; the limit is " + std::to_string(max));
        check_variables(fixed);
    }

    void example() {
        _body = Body();
        _body.target = "example \"" + _tokens[_pos + 1].id + "\"";
        _pos += 2;
        block(true);
        check_variables(false);
    }

    // Only names and examples: the implementation is where the rest is checked.
    void spec() {
        bool stereotype = at_word("stereotype"), of_trait = false;
        string type;
        _pos++;
        if (stereotype || take(Token::KW_CLASS) || take(Token::KW_STRUCT) || take(Token::KW_TRAIT)) {
            type = type_name();
        } else if (take(Token::KW_IMPL)) {
            of_trait = true;
            type = _tokens[_pos + 2].id;
        }
        for (int depth = 0; !at(Token::TK_EOF);) {
            if (at(Token::KW_FUNC) && is(_pos + 1, Token::TK_ID) && is(_pos + 2, '(')) {
                Token name = _tokens[_pos + 1];
                if (!of_trait) check_name(name, type.empty() ? "function" : "method", false, type);
                _pos += 2;
                parameters(type.empty() ? name.id : type + "." + name.id);
            } else if (at(Token::KW_CONSTRUCTOR) && is(_pos + 1, '(')) {
                _pos++;
                parameters(type + ".constructor");
            } else if (at(Token::KW_VAR) && is(_pos + 1, Token::TK_ID)) {
                check_name(_tokens[_pos + 1], "property", false, type);
                _pos += 2;
            } else if (at_word("example") && is(_pos + 1, Token::TK_RAWSTRING) && is(_pos + 2, '{')) {
                example();
            } else {
                if (at('{')) depth++;
                if (at('}')) depth--;
                bool end = depth == 0 && (at('}') || at(';'));
                _pos++;
                if (end) return;
            }
        }
    }

    // ===== Statements =====

    // These return whether the code after them cannot be reached.

    bool block(bool is_body = false) {
        Token open = _tokens[_pos++];
        if (!is_body && at('}') && !has_comment(open, _tokens[_pos]))
            report("empty_block", open, _body.target, "this block is empty; remove it, or write a comment in it that says why");
        _body.scopes.push_back({});
        bool ended = false, reported = false;
        while (!at('}') && !at(Token::TK_EOF)) {
            if (ended && !reported) {
                report("unreachable", _tokens[_pos], _body.target, "this code never runs");
                reported = true;
            }
            if (statement()) ended = true;
        }
        take('}');
        _body.scopes.pop_back();
        return ended;
    }

    bool has_comment(const Token &open, const Token &close) const {
        Place from(open.line, open.column), to(close.line, close.column);
        for (auto &comment : _comments) if (from < comment.at && comment.at < to) return true;
        return false;
    }

    bool statement() {
        if (at('{')) return block();
        if (at(Token::KW_IF)) {
            enter(_tokens[_pos]);
            bool ended = if_statement();
            _body.depth--;
            return ended;
        }
        if (at(Token::KW_WHILE) || at(Token::KW_FOR)) {
            enter(_tokens[_pos]);
            bool is_for = at(Token::KW_FOR);
            _pos++;
            int close = find(_pos + 1, ')');
            if (is_for) {
                int first = find(_pos + 1, ';'), second = find(first + 1, ';');
                expression(_pos + 1, first, true);
                expression(first + 1, second, false);
                expression(second + 1, close, true);
            } else {
                expression(_pos + 1, close, false);
            }
            _pos = close + 1;
            statement();
            _body.depth--;
            return false;
        }
        bool returns = at(Token::KW_RETURN);
        if (at(Token::KW_VAR) || at(Token::KW_LET)) {
            bool is_var = at(Token::KW_VAR);
            Token name = _tokens[_pos + 1];
            // `>=` before any `=` is the end of the type and a `=`, as in `let p: pointer<char>=q;`.
            int end = find(_pos, ';'), equals = std::min(find(_pos, '='), find(_pos, Token::TK_GE));
            check_name(name, "variable", false, _body.target);
            if (equals < end) expression(equals + 1, end, false);
            bool fixed_array = is(equals - 2, Token::TK_INT) && is(equals - 1, ']');
            declare(name, false, is_var && equals < end, fixed_array);
            _pos = end;
        } else {
            int end = find(_pos, ';');
            expression(_pos + (returns ? 1 : 0), end, !returns);
            _pos = end;
        }
        take(';');
        return returns;
    }

    bool if_statement() {
        _pos++;
        int close = find(_pos + 1, ')');
        expression(_pos + 1, close, false);
        _pos = close + 1;
        bool ended = statement();
        if (!take(Token::KW_ELSE)) return false;
        // `else if` is not deeper than the `if` before it.
        bool else_ended = at(Token::KW_IF) ? if_statement() : statement();
        return ended && else_ended;
    }

    void enter(const Token &keyword) {
        int max = _rules.at("max_depth").max;
        if (++_body.depth <= max || _body.too_deep) return;
        _body.too_deep = true; // once for each function
        report("max_depth", keyword, _body.target, "'" + _body.target + "' nests more than " + std::to_string(max) + " levels deep");
    }

    // ===== Variables =====

    void declare(const Token &name, bool is_parameter, bool can_be_let, bool fixed_array = false) {
        _body.scopes.back()[name.id] = _body.variables.size();
        _body.variables.push_back({name, is_parameter, can_be_let, fixed_array});
    }

    // Whether the value before `i` is part of an address on the left of a `=`, as `a` in `*(a + 1) = 2`.
    bool in_target(int i, int end) const {
        for (int depth = 0; i < end; ++i) {
            if (is(i, '[')) i = find(i + 1, ']');
            else if (is(i, '(')) depth++;
            else if (is(i, ')')) depth--;
            else if (is(i, ']') || (depth <= 0 && is(i, ','))) return false; // an index or an argument
            else if (depth <= 0 && is(i, '=')) return true;
        }
        return false;
    }

    // Note what the tokens from `begin` to `end` do with variables. `discarded`:
    // nothing uses the value of the expression.
    void expression(int begin, int end, bool discarded) {
        for (int i = begin; i < end; ++i) {
            if (!is(i, Token::TK_ID) || is(i + 1, '(')) continue;
            if (i > begin && is(i - 1, '.')) continue;
            const string &name = _tokens[i].id;
            int left = i, right = i + 1;
            while (left > begin && is(left - 1, '(') && is(right, ')')) { left--; right++; }
            bool address = left > begin && is(left - 1, '&'), pointee = left > begin && is(left - 1, '*');
            bool assigned = is(right, '=') && !pointee;
            // `let` also protects what is reached through the variable: in
            // `a.b[i].c = 1`, a is written.
            int path = right;
            while (true) {
                if (is(path, '.') && !is(path + 2, '(')) path += 2;
                else if (is(path, '[')) path = find(path + 1, ']') + 1;
                else break;
            }
            if (address || (is(path, '=') && !pointee)) _body.reassigned.insert(name);

            Variable *variable = nullptr;
            for (auto scope = _body.scopes.rbegin(); scope != _body.scopes.rend() && !variable; ++scope) {
                auto it = scope->find(name);
                if (it != scope->end()) variable = &_body.variables[it->second];
            }
            if (!variable) _body.unresolved.insert(name);
            else if (assigned && discarded && left == begin) variable->written = true;
            else variable->read = true;
            if (variable && variable->fixed_array && !is(right, '[') && in_target(right, end)) _body.reassigned.insert(name);
        }
    }

    void check_variables(bool fixed_parameters) {
        for (auto &variable : _body.variables) {
            const string &name = variable.name.id;
            string target = _body.target + "." + name;
            if (!variable.read && !_body.unresolved.count(name)) {
                string problem = variable.written ? "' is assigned but never read" : "' is never used";
                if (!variable.is_parameter) report("unused_variable", variable.name, target, "variable '" + name + problem);
                else if (!fixed_parameters) report("unused_parameter", variable.name, target, "parameter '" + name + problem);
            } else if (variable.can_be_let && !_body.reassigned.count(name)) {
                report("prefer_let", variable.name, target, "'" + name + "' is never reassigned; declare it with 'let'");
            }
        }
    }

    // ===== Imports =====

    string resolve(const Import &import) const {
        return Parser::resolve_path(import.name, fs::path(_path).parent_path().string());
    }

    void check_imports() {
        if (_rules.at("unused_import").severity == "off") return;
        std::set<string> used, called;
        for (size_t i = 1; i < _tokens.size(); ++i) {
            if (!is(i, Token::TK_ID) || is(i - 1, '.') || is(i - 1, Token::KW_IMPORT)) continue;
            used.insert(_tokens[i].id);
            if (is(i + 1, '(')) called.insert(_tokens[i].id);
        }
        if (is(0, Token::TK_ID)) used.insert(_tokens[0].id);

        std::set<string> visited;
        Declarations all;
        collect_declarations(_path, visited, all);
        // Calls of C functions: their headers are not read.
        bool calls_unknown = false;
        for (auto &name : called) calls_unknown = calls_unknown || !all.names.count(name);

        for (auto &import : _imports) {
            bool needed = false;
            if (!import.is_file) {
                needed = used.count(import.name) > 0;
            } else if (is_spec_file(import.name)) {
                continue; // it applies to the program without being named
            } else {
                std::set<string> files;
                Declarations found;
                collect_declarations(resolve(import), files, found);
                for (auto &name : found.names) needed = needed || used.count(name);
                // The C function may come from a header that only that file imports.
                if (calls_unknown) for (auto &header : found.headers) needed = needed || !_headers.count(header);
            }
            if (!needed) report("unused_import", import.at, import.name, "nothing from '" + import.name + "' is used");
        }
    }
};

} // namespace

vector<Diagnostic> lint_file(const string &file) {
    Parser().parse_specs(file); // reports syntax errors
    Linter linter(file, lint_rules_for(file));
    auto found = linter.run();
    // A name that is wrong in the code is the same in the spec: report it once.
    std::set<string> names;
    for (auto &d : found) if (d.code == "lint.naming") names.insert(d.target);
    for (auto &spec : linter.spec_files())
        for (auto &d : Linter(spec, lint_rules_for(spec)).run())
            if (d.code != "lint.naming" || !names.count(d.target)) found.push_back(d);
    return found;
}

int run_lint(const string &file, const LintOptions &options, std::ostream &out, std::ostream &err) {
    vector<Diagnostic> found;
    try {
        found = lint_file(file);
    } catch (const SpecError &e) {
        found = e.diagnostics;
    } catch (const std::exception &e) {
        found = Diagnostic::parse(e.what());
    }
    int errors = 0, warnings = 0;
    for (auto &d : found) {
        (d.severity == "warning" ? warnings : errors)++;
        out << (options.json ? d.json() : d.text()) << "\n";
    }
    out.flush();
    if (!options.json || errors)
        err << errors << (errors == 1 ? " error, " : " errors, ") << warnings << (warnings == 1 ? " warning" : " warnings") << std::endl;
    return errors ? 1 : 0;
}
