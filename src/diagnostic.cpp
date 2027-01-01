/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/diagnostic.hpp"

#include <filesystem>
#include <regex>
#include <sstream>

string display_path(const string &path) {
    namespace fs = std::filesystem;
    std::error_code ignored;
    string relative = fs::path(path).lexically_relative(fs::current_path(ignored)).generic_string();
    return relative.empty() || relative.compare(0, 2, "..") == 0 ? path : relative;
}

string Diagnostic::text() const {
    string name = severity == "unimplemented" ? severity : severity + (code.empty() ? "" : "[" + code + "]");
    return (location.empty() ? "" : location + ": ") + name + ": " + message;
}

string json_string(const string &s) {
    string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += string("\\") + (char)c;
        else if (c == '\n') out += "\\n";
        else if (c < 32) {
            char buffer[8];
            snprintf(buffer, sizeof(buffer), "\\u%04x", c);
            out += buffer;
        } else out += (char)c;
    }
    return out + "\"";
}

string Diagnostic::json() const {
    string out;
    auto add = [&](const char *name, const string &value) {
        out += (out.empty() ? "{" : ",") + json_string(name) + ":" + value;
    };
    auto add_text = [&](const char *name, const string &value) { if (!value.empty()) add(name, json_string(value)); };
    add_text("code", code);
    add_text("severity", severity);
    add_text("target", target);
    add_text("message", message);
    add_text("location", location);
    add_text("clause", clause);
    add_text("blame", blame);
    if (!values.empty()) {
        string object;
        for (auto &value : values) object += (object.empty() ? "{" : ",") + json_string(value.first) + ":" + json_string(value.second);
        add("values", object + "}");
    }
    add_text("example", example);
    if (!related.empty()) {
        string list;
        for (auto &location : related) list += (list.empty() ? "[" : ",") + json_string(location);
        add("related", list + "]");
    }
    return out + "}";
}

vector<Diagnostic> Diagnostic::parse(const string &message) {
    // Positions are "file:line:column", where the file may start with "C:".
    static const std::regex form(R"(^((?:.*?:)?\d+:\d+): (?:(error|warning)\[([a-z._]+)\]: |(unimplemented): )?(.*)$)");
    static const std::regex bare(R"(^(error|warning)\[([a-z._]+)\]: (.*)$)");
    vector<Diagnostic> found;
    std::istringstream lines(message);
    string line;
    while (std::getline(lines, line)) {
        std::smatch m;
        Diagnostic d;
        d.severity = "error";
        d.code = "compile";
        if (std::regex_match(line, m, form)) {
            d.location = m[1];
            if (m[2].matched) { d.severity = m[2]; d.code = m[3]; }
            if (m[4].matched) d.severity = d.code = m[4];
            d.message = m[5];
        } else if (std::regex_match(line, m, bare)) {
            d.severity = m[1]; d.code = m[2]; d.message = m[3];
        } else if (!found.empty()) {
            found.back().message += "\n" + line;
            continue;
        } else {
            d.message = line;
        }
        found.push_back(d);
    }
    return found;
}

static string joined(const vector<Diagnostic> &diagnostics) {
    string text;
    for (auto &d : diagnostics) text += (text.empty() ? "" : "\n") + d.text();
    return text;
}

SpecError::SpecError(const vector<Diagnostic> &diagnostics)
    : CompileError(joined(diagnostics).c_str()), diagnostics(diagnostics) {}
