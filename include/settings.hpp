/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Reads `.dorothy/settings.json`. What the keys mean is up to the code that
// uses them; top-level keys that nobody asks for are ignored. See
// docs/spec/settings.md.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "./diagnostic.hpp"

// A value in a JSON file, with its position for error messages.
struct JsonValue {
  enum Kind { NUL, BOOLEAN, NUMBER, STRING, ARRAY, OBJECT } kind = NUL;
  bool boolean = false;
  double number = 0;
  string text;             // STRING
  vector<JsonValue> items; // of an ARRAY, or the members of an OBJECT
  string key, key_location; // for a member of an OBJECT
  string location;

  // The member of an object, or null when there is none. Throws SpecError with
  // `settings.value` when it is not of the expected kind. `path` is the name of
  // the member in the message, such as "architecture.requireStereotype".
  const JsonValue *get(const string &key, Kind expected, const string &path) const;
  // Throws `settings.value` when an object has a member that is not in `keys`,
  // so that a misspelled key does not turn a rule off.
  void allow_only(const vector<string> &keys, const string &path) const;
};

// Throws SpecError with `settings.syntax`. `file` is only used for positions.
JsonValue parse_json(const string &text, const string &file);

// An error in what a settings file says.
[[noreturn]] void settings_error(const string &location, const string &message,
                                 const string &code = "settings.value");

struct Settings {
  string file; // as shown in messages
  JsonValue root; // an OBJECT
};

// Finds the settings of source files. It only depends on where a source file
// is, not on the current directory or on the file that imports it.
class SettingsFinder {
  map<string, std::shared_ptr<Settings>> _by_directory;

public:
  // The `.dorothy/settings.json` in the directory of `source` or in the nearest
  // directory above it, up to the one that contains `.git`. Null when there is
  // none. Throws SpecError when the file cannot be read.
  const Settings *find(const string &source);
};
