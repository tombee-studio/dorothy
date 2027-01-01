/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/settings.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

void settings_error(const string &location, const string &message, const string &code) {
    Diagnostic found;
    found.code = code;
    found.severity = "error";
    found.message = message;
    found.location = location;
    throw SpecError({found});
}

// ===== JSON =====

static const char *kind_text(JsonValue::Kind kind) {
    switch (kind) {
        case JsonValue::BOOLEAN: return "true or false";
        case JsonValue::NUMBER: return "a number";
        case JsonValue::STRING: return "a string";
        case JsonValue::ARRAY: return "an array";
        case JsonValue::OBJECT: return "an object";
        default: return "null";
    }
}

const JsonValue *JsonValue::get(const string &name, Kind expected, const string &path) const {
    for (auto &item : items) {
        if (kind != OBJECT || item.key != name) continue;
        if (item.kind != expected)
            settings_error(item.location, "'" + path + "' must be " + kind_text(expected) + ", not " +
                           (item.kind == BOOLEAN ? (item.boolean ? "true" : "false") : kind_text(item.kind)));
        return &item;
    }
    return nullptr;
}

void JsonValue::allow_only(const vector<string> &keys, const string &path) const {
    for (auto &item : items) {
        string known;
        bool found = false;
        for (auto &name : keys) {
            known += (known.empty() ? "'" : ", '") + name + "'";
            found = found || name == item.key;
        }
        if (!found) settings_error(item.key_location, "'" + path + "' has no key '" + item.key + "'; it can have " + known);
    }
}

namespace {

class JsonReader {
    const string &_text;
    const string &_file;
    size_t _pos = 0;

    string location(size_t pos) const {
        int line = 1, column = 1;
        for (size_t i = 0; i < pos; ++i) {
            if (_text[i] == '\n') { line++; column = 1; }
            else column++;
        }
        return _file + ":" + std::to_string(line) + ":" + std::to_string(column);
    }
    [[noreturn]] void fail(const string &message, size_t pos) const {
        settings_error(location(pos), message, "settings.syntax");
    }
    char peek() const { return _pos < _text.size() ? _text[_pos] : '\0'; }
    void skip_space() {
        while (_pos < _text.size() && string(" \t\r\n").find(_text[_pos]) != string::npos) _pos++;
    }
    [[noreturn]] void expected(const string &what) const {
        if (_pos >= _text.size()) fail("expected " + what + ", but the file ends", _pos);
        unsigned char c = _text[_pos];
        fail("expected " + what + (c > 32 && c < 127 ? string(", not '") + (char)c + "'" : ""), _pos);
    }
    bool digits() {
        size_t start = _pos;
        while (peek() >= '0' && peek() <= '9') _pos++;
        return _pos > start;
    }

    unsigned hex4() {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i, ++_pos) {
            size_t digit = string("0123456789abcdef").find((char)tolower((unsigned char)peek()));
            if (_pos >= _text.size() || digit == string::npos) expected("four hexadecimal digits after '\\u'");
            value = value * 16 + (unsigned)digit;
        }
        return value;
    }
    static void add_utf8(string &out, unsigned code) {
        if (code < 0x80) { out += (char)code; return; }
        if (code < 0x800) out += (char)(0xC0 | code >> 6);
        else {
            if (code < 0x10000) out += (char)(0xE0 | code >> 12);
            else {
                out += (char)(0xF0 | code >> 18);
                out += (char)(0x80 | (code >> 12 & 0x3F));
            }
            out += (char)(0x80 | (code >> 6 & 0x3F));
        }
        out += (char)(0x80 | (code & 0x3F));
    }
    string read_string() {
        size_t start = _pos++;
        string out;
        while (peek() != '"' || _pos >= _text.size()) {
            if (_pos >= _text.size() || peek() == '\n') fail("this string has no closing '\"'", start);
            if ((unsigned char)peek() < 32) fail("a control character in a string must be written as '\\u'", _pos);
            char c = _text[_pos++];
            if (c != '\\') { out += c; continue; }
            size_t at = _pos - 1;
            char escape = peek();
            _pos++;
            size_t plain = string("\"\\/bfnrt").find(escape);
            if (escape != '\0' && plain != string::npos) { out += "\"\\/\b\f\n\r\t"[plain]; continue; }
            if (escape != 'u') fail("unknown escape in a string", at);
            unsigned code = hex4();
            if (code >= 0xD800 && code < 0xDC00 && _text.compare(_pos, 2, "\\u") == 0) {
                _pos += 2;
                unsigned low = hex4();
                if (low < 0xDC00 || low > 0xDFFF) fail("invalid surrogate pair in a string", at);
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            } else if (code >= 0xD800 && code < 0xE000) {
                fail("invalid surrogate pair in a string", at);
            }
            add_utf8(out, code);
        }
        _pos++;
        return out;
    }

    JsonValue read_number() {
        JsonValue value;
        size_t start = _pos;
        if (peek() == '-') _pos++;
        if (peek() == '0') _pos++;
        else if (!digits()) expected("a digit");
        if (peek() == '.') { _pos++; if (!digits()) expected("a digit"); }
        if (peek() == 'e' || peek() == 'E') {
            _pos++;
            if (peek() == '+' || peek() == '-') _pos++;
            if (!digits()) expected("a digit");
        }
        value.kind = JsonValue::NUMBER;
        value.number = strtod(_text.substr(start, _pos - start).c_str(), nullptr);
        return value;
    }

    // The items of an array or object, after its first character.
    void read_items(JsonValue &list, char close, int depth) {
        bool object = close == '}';
        skip_space();
        if (peek() == close) { _pos++; return; }
        while (true) {
            skip_space();
            string key, key_location;
            if (object) {
                if (peek() != '"') expected("a key in double quotes");
                size_t at = _pos;
                key = read_string();
                key_location = location(at);
                for (auto &other : list.items)
                    if (other.key == key) fail("'" + key + "' is already given at " + other.key_location, at);
                skip_space();
                if (peek() != ':') expected("':' after the key");
                _pos++;
            }
            list.items.push_back(read_value(depth));
            list.items.back().key = key;
            list.items.back().key_location = key_location;
            skip_space();
            if (peek() == close) { _pos++; return; }
            if (peek() != ',') expected(string("',' or '") + close + "'");
            _pos++;
        }
    }

    JsonValue read_value(int depth) {
        skip_space();
        size_t start = _pos;
        JsonValue value;
        char c = peek();
        if (depth > 100) fail("too many nested values", start);
        if (c == '{' || c == '[') {
            _pos++;
            value.kind = c == '{' ? JsonValue::OBJECT : JsonValue::ARRAY;
            read_items(value, c == '{' ? '}' : ']', depth + 1);
        } else if (c == '"') {
            value.kind = JsonValue::STRING;
            value.text = read_string();
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            value = read_number();
        } else {
            bool found = false;
            for (string word : {"true", "false", "null"}) {
                if (_text.compare(_pos, word.size(), word) != 0) continue;
                _pos += word.size();
                value.kind = word == "null" ? JsonValue::NUL : JsonValue::BOOLEAN;
                value.boolean = word == "true";
                found = true;
                break;
            }
            if (!found) expected("a value");
        }
        value.location = location(start);
        return value;
    }

public:
    JsonReader(const string &text, const string &file) : _text(text), _file(file) {}
    JsonValue read() {
        JsonValue value = read_value(0);
        skip_space();
        if (_pos < _text.size()) expected("the end of the file");
        return value;
    }
};

} // namespace

JsonValue parse_json(const string &text, const string &file) {
    bool has_mark = text.compare(0, 3, "\xEF\xBB\xBF") == 0; // some editors on Windows add it
    string body = has_mark ? text.substr(3) : text;
    return JsonReader(body, file).read();
}

// ===== Files =====

static std::shared_ptr<Settings> read_settings(const fs::path &path) {
    auto settings = std::make_shared<Settings>();
    settings->file = display_path(path.string());
    std::error_code ignored;
    std::ifstream file(path, std::ios::binary);
    if (fs::is_directory(path, ignored) || !file.is_open())
        settings_error("", "cannot read " + settings->file, "settings.read");
    string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    settings->root = parse_json(text, settings->file);
    if (settings->root.kind != JsonValue::OBJECT)
        settings_error(settings->root.location, string("the settings must be an object, not ") + kind_text(settings->root.kind));
    return settings;
}

const Settings *SettingsFinder::find(const string &source) {
    if (source.empty()) return nullptr;
    std::error_code ignored;
    fs::path directory = fs::weakly_canonical(fs::absolute(source, ignored), ignored).parent_path();
    vector<string> passed; // the directories that share the result
    std::shared_ptr<Settings> found;
    while (!directory.empty()) {
        auto known = _by_directory.find(directory.string());
        if (known != _by_directory.end()) {
            found = known->second;
            break;
        }
        passed.push_back(directory.string());
        fs::path file = directory / ".dorothy" / "settings.json";
        if (fs::exists(file, ignored)) {
            found = read_settings(file);
            break;
        }
        // `.git` is a file in a worktree or submodule.
        if (fs::exists(directory / ".git", ignored) || directory == directory.parent_path()) break;
        directory = directory.parent_path();
    }
    for (auto &path : passed) _by_directory[path] = found;
    return found.get();
}
