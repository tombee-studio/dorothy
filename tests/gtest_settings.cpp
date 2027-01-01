#include <gtest/gtest.h>
#include "../include/settings.hpp"
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {
string json_error(const string &text) {
    try {
        parse_json(text, "s.json");
    } catch (const SpecError &e) {
        return e.what();
    }
    return "";
}

// A folder that is removed after the test. `.git` keeps the search inside it.
struct Folder {
    fs::path root;
    Folder() {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        root = fs::weakly_canonical(fs::temp_directory_path()) / (string("dorothy_settings_") + info->name());
        fs::remove_all(root);
        fs::create_directories(root / ".git");
    }
    ~Folder() { fs::remove_all(root); }
    void write(const string &path, const string &text) const {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << text;
    }
    // The value of "name" in the settings for a file, or "none".
    string name_for(const string &source) const {
        SettingsFinder finder;
        auto settings = finder.find((root / source).string());
        return settings ? settings->root.get("name", JsonValue::STRING, "name")->text : "none";
    }
};
} // namespace

TEST(SettingsTest, ReadsJson) {
    auto value = parse_json("\xEF\xBB\xBF{\r\n  \"a\": [1, -2.5e1, \"x\\n\\u3042\\uD83D\\uDE00\"],\r\n  \"b\": {\"c\": true, \"d\": null}, \"e\": {}\r\n}\n", "s.json");
    ASSERT_EQ(value.kind, JsonValue::OBJECT);
    auto a = value.get("a", JsonValue::ARRAY, "a");
    ASSERT_TRUE(a);
    ASSERT_EQ(a->items.size(), 3u);
    EXPECT_EQ(a->items[1].number, -25);
    EXPECT_EQ(a->items[2].text, "x\n\xE3\x81\x82\xF0\x9F\x98\x80");
    EXPECT_EQ(a->location, "s.json:2:8");
    auto c = value.get("b", JsonValue::OBJECT, "b")->get("c", JsonValue::BOOLEAN, "b.c");
    EXPECT_TRUE(c->boolean);
    EXPECT_EQ(c->key_location, "s.json:3:9");
    EXPECT_EQ(value.get("missing", JsonValue::ARRAY, "missing"), nullptr);
}

TEST(SettingsTest, ReportsSyntaxErrors) {
    const vector<std::pair<string, string>> cases = {
        {"", "s.json:1:1: error[settings.syntax]: expected a value, but the file ends"},
        {"{\n  \"a\": tru\n}", "s.json:2:8: error[settings.syntax]: expected a value, not 't'"},
        {"{\n  \"a\": 1,\n}", "s.json:3:1: error[settings.syntax]: expected a key in double quotes, not '}'"},
        {"{\"a\" 1}", "s.json:1:6: error[settings.syntax]: expected ':' after the key"},
        {"{\"a\": 1 \"b\": 2}", "expected ',' or '}', not '\"'"},
        {"{\"a\": 1", "but the file ends"},
        {"{\"a\": 1, \"a\": 2}", "s.json:1:10: error[settings.syntax]: 'a' is already given at s.json:1:2"},
        {"{} {}", "expected the end of the file"},
        {"// x\n{}", "expected a value, not '/'"},
        {"[01]", "expected ',' or ']'"},
        {"\"a", "no closing '\"'"},
        {"\"a\\", "unknown escape"},
        {"\"\\x\"", "unknown escape"},
        {"\"\\u12\"", "four hexadecimal digits"},
        {"\"\\uD800\"", "invalid surrogate pair"},
        {string(1000, '['), "too many nested values"},
    };
    for (auto &entry : cases) {
        string error = json_error(entry.first);
        EXPECT_NE(error.find(entry.second), string::npos) << entry.second << " got: " << error;
    }
}

TEST(SettingsTest, ReportsWrongKinds) {
    auto value = parse_json("{\"a\": {\"b\": \"yes\"}}", "s.json");
    try {
        value.get("a", JsonValue::OBJECT, "a")->get("b", JsonValue::BOOLEAN, "a.b");
        FAIL();
    } catch (const SpecError &e) {
        EXPECT_STREQ(e.what(), "s.json:1:13: error[settings.value]: 'a.b' must be true or false, not a string");
    }
    EXPECT_NO_THROW(value.allow_only({"a", "b"}, "top"));
    try {
        value.allow_only({"b", "c"}, "top");
        FAIL();
    } catch (const SpecError &e) {
        EXPECT_STREQ(e.what(), "s.json:1:2: error[settings.value]: 'top' has no key 'a'; it can have 'b', 'c'");
    }
}

TEST(SettingsTest, FindsTheNearestFile) {
    Folder folder;
    EXPECT_EQ(folder.name_for("src/deep/a.dorothy"), "none");
    folder.write(".dorothy/settings.json", "{\"name\": \"outer\"}");
    EXPECT_EQ(folder.name_for("a.dorothy"), "outer");
    EXPECT_EQ(folder.name_for("src/deep/a.dorothy"), "outer");
    folder.write("src/.dorothy/settings.json", "{\"name\": \"inner\"}");
    EXPECT_EQ(folder.name_for("src/deep/a.dorothy"), "inner"); // they are not merged
    EXPECT_EQ(folder.name_for("a.dorothy"), "outer");
    // The search does not leave a repository. `.git` may be a file.
    folder.write("vendor/lib/.git", "gitdir: elsewhere");
    EXPECT_EQ(folder.name_for("vendor/lib/src/a.dorothy"), "none");
    EXPECT_EQ(folder.name_for("vendor/a.dorothy"), "outer");
}

TEST(SettingsTest, DoesNotDependOnTheCurrentDirectory) {
    Folder folder;
    folder.write(".dorothy/settings.json", "{\"name\": \"outer\"}");
    folder.write("src/a.dorothy", "");
    fs::path before = fs::current_path();
    for (fs::path directory : {folder.root, folder.root / "src", fs::temp_directory_path()}) {
        fs::current_path(directory);
        EXPECT_EQ(folder.name_for("src/a.dorothy"), "outer") << directory;
        SettingsFinder finder;
        EXPECT_TRUE(finder.find(fs::relative(folder.root / "src/a.dorothy").string())) << directory;
    }
    fs::current_path(before);
}

TEST(SettingsTest, TheContentMustBeAnObject) {
    Folder folder;
    folder.write(".dorothy/settings.json", "[]");
    SettingsFinder finder;
    try {
        finder.find((folder.root / "a.dorothy").string());
        FAIL();
    } catch (const SpecError &e) {
        EXPECT_EQ(e.diagnostics[0].code, "settings.value");
        EXPECT_NE(string(e.what()).find("settings.json:1:1"), string::npos) << e.what();
    }
}
