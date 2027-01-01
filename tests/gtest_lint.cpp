#include <gtest/gtest.h>
#include "../include/lint.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {
// A folder that is removed after the test. `.git` keeps the search for the
// settings inside it.
struct Folder {
    fs::path root;
    Folder() {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        root = fs::weakly_canonical(fs::temp_directory_path()) / (string("dorothy_lint_") + info->name());
        fs::remove_all(root);
        fs::create_directories(root / ".git");
    }
    ~Folder() { fs::remove_all(root); }
    void write(const string &path, const string &text) const {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << text;
    }
    // The findings in main.dorothy, one on each line: "file:line:column rule".
    // With `only`, those of one rule, without its name.
    string lint(const string &only = "") const {
        string text;
        for (auto &d : lint_file((root / "main.dorothy").string())) {
            string rule = d.code.substr(5);
            if (!only.empty() && rule != only) continue;
            string place = fs::path(d.location).filename().string();
            if (place.compare(0, 13, "main.dorothy:") == 0) place = place.substr(13);
            text += (text.empty() ? "" : "\n") + place + (only.empty() ? " " + rule : "");
        }
        return text;
    }
};

// The positions where one rule finds something in the code.
string lint(const string &rule, const string &code) {
    Folder folder;
    folder.write("main.dorothy", code);
    return folder.lint(rule);
}

string with_settings(const string &settings, const string &code) {
    Folder folder;
    folder.write("main.dorothy", code);
    folder.write(".dorothy/settings.json", settings);
    try {
        return folder.lint();
    } catch (const SpecError &e) {
        string error = e.what();
        size_t start = error.find("settings.json");
        return start == string::npos ? error : error.substr(start);
    }
}
} // namespace

// ===== Rules =====

TEST(LintTest, Naming) {
    EXPECT_EQ(lint("naming", R"(class my_class { var Bad: int; weak var next_one: my_class?;
    constructor(First: int) { this.Bad = First; } }
struct point { var x_pos: int; }
trait speaks { func Speak(loud_ness: int); }
impl my_class { func do_it() { } }
func Run(a_b: Array<int>, ok: int) { let In_ner: int = 1; }
func main() { return 0; }
)"), "1:7\n1:22\n1:41\n2:17\n3:8\n3:20\n4:7\n4:21\n4:27\n5:22\n6:6\n6:10\n6:42");
    EXPECT_EQ(lint("naming", R"(import "stdio.h";
import put;
class HttpClient2 { var baseUrl: int; constructor(baseUrl: int) { this.baseUrl = baseUrl; } }
trait Speaks { func speak(x: int); }
impl Speaks for HttpClient2 { func speak(x: int) { } }
func f(a: int) { let bC2 = a; some_c_function(bC2); }
func main() { return 0; }
)"), "");
}

TEST(LintTest, NamingLeavesTheNamesOfATraitToTheTrait) {
    EXPECT_EQ(lint("naming", R"(trait Speaks { func speak_up(); }
class Dog { }
impl Speaks for Dog { func speak_up() { } }
)"), "1:21");
}

TEST(LintTest, UnusedVariable) {
    EXPECT_EQ(lint("unused_variable", R"(func main() {
    let a = 1;
    var b: int;
    b = 2;
    if (1) { let c = 3; }
    let c = 4;
    return c;
})"), "2:9\n3:9\n5:18");
    EXPECT_EQ(lint("unused_variable", R"(class Box { var value: int; }
func main() {
    let a = 1;
    var i: int = 0;
    for (i = 0; i < a; i = i + 1) { put(i); }
    var box = Box();
    box.value = 1;
    var n: long = 0;
    let p: pointer = &n;
    *p = 2;
    var list: int[] = [1];
    list[0] = 2;
    var total: int = 0;
    return total = 3;
})"), "");
}

// #343: `>=` is the end of the type and a `=`.
TEST(LintTest, AValueRightAfterAType) {
    EXPECT_EQ(lint("unused_variable", R"(func main() {
    let q: pointer<char> = null; let p: pointer<char>=q;
    if (p==null) { return 1; }
    return 0;
})"), "");
}

TEST(LintTest, AMemberIsNotAVariable) {
    EXPECT_EQ(lint("unused_variable", R"(class Box { var value: int; }
func main() { let box = Box(); let value = 1; return box.value; }
)"), "2:36");
}

TEST(LintTest, UnusedParameter) {
    EXPECT_EQ(lint("unused_parameter", R"(class Dog { constructor(age: int) { } }
impl Dog { func bark(loud: int) { } }
func f(a: int, b: int) { return a; }
)"), "1:25\n2:22\n3:16");
    // A trait decides which parameters there are.
    EXPECT_EQ(lint("unused_parameter", R"(trait Speaks { func speak(x: int); func shout(x: int) { } }
class Dog { }
impl Speaks for Dog { func speak(x: int) { } }
func f(a: int) { return a; }
)"), "");
}

TEST(LintTest, UnusedImport) {
    Folder folder;
    folder.write("util.dorothy", "import \"deep.dorothy\"; func helper() { return 1; }");
    folder.write("deep.dorothy", "class Deep { }");
    folder.write("other.dorothy", "func other() { return 1; }");
    folder.write("sdl.dorothy", "import \"SDL.h\"; func sdl() { return 1; }");
    folder.write("main.spec.dorothy", "stereotype Logic { uses only none; }");
    folder.write("main.dorothy", "import \"stdio.h\";\nimport put;\nimport \"util.dorothy\";\nimport \"other.dorothy\";\n"
                                 "import \"main.spec.dorothy\";\nimport \"sdl.dorothy\";\nfunc main() { return 0; }\n");
    EXPECT_EQ(folder.lint("unused_import"), "2:1\n3:1\n4:1\n6:1");
    // What an imported file imports counts too. The C function may come from a
    // header that sdl.dorothy imports.
    folder.write("main.dorothy", "import \"stdio.h\";\nimport put;\nimport \"util.dorothy\";\nimport \"other.dorothy\";\n"
                                 "import \"sdl.dorothy\";\nfunc main() { let d = Deep(); SDL_Quit(d); put(1); return other(); }\n");
    EXPECT_EQ(folder.lint("unused_import"), "");
}

TEST(LintTest, Unreachable) {
    EXPECT_EQ(lint("unreachable", R"(func f(a: int) {
    if (a) { return 1; } else if (a > 1) { return 2; } else { return 3; }
    a = 2;
    return a;
}
func main() {
    while (1) { return 1; put(1); }
    { return 2; }
    return 3;
})"), "3:5\n7:27\n9:5");
    EXPECT_EQ(lint("unreachable", R"(func f(a: int) {
    if (a) return 1;
    if (a > 1) { return 2; } else { a = 3; }
    while (a) { return 3; }
    return 4;
})"), "");
}

TEST(LintTest, EmptyBlock) {
    EXPECT_EQ(lint("empty_block", R"(func main() {
    if (1) { } else { }
    while (0) {
    }
    { }
    return 0;
})"), "2:12\n2:21\n3:15\n5:5");
    EXPECT_EQ(lint("empty_block", R"(class Dog { constructor() { } }
func f() { }
func main() {
    if (1) { f(); }
    while (0) {
        // waits
    }
    while (0) { } // lint:ignore empty_block
    return 0;
})"), "");
}

TEST(LintTest, PreferLet) {
    EXPECT_EQ(lint("prefer_let", R"(func main() {
    var a = 1;
    var list: int[] = [1];
    list.push(a);
    let b = 2;
    return b;
})"), "2:9\n3:9");
    EXPECT_EQ(lint("prefer_let", R"(struct Point { var x: int; }
func main() {
    var a = 1;
    a = 2;
    var later: int;
    later = a;
    var point = Point();
    point.x = later;
    var list: int[] = [1];
    list[0] = 2;
    var n: long = 1;
    let p: pointer = &n;
    var unused = 1;
    return *p + point.x + list[0];
})"), "");
}

TEST(LintTest, PreferLetGivesCodeThatCompiles) {
    // `let` rejects each of these, also in another scope with the same name.
    for (string change : {"a = 2;", "a.x = 2;", "(a) = 2;", "{ var a = 1; a = 2; }"})
        EXPECT_EQ(lint("prefer_let", "struct P { var x: int; }\nfunc main() { var a = P(); " + change + " return a.x; }"), "") << change;
    for (string change : {"*a = 2;", "*(a + 1) = 2;", "(a + 1)[0] = 2;", "if (*a = 2) { }"})
        EXPECT_EQ(lint("prefer_let", "func main() { var a: int[2] = {1, 2}; " + change + " return a[0]; }"), "") << change;
    for (string use : {"*p = a[0];", "*p = *a;", "p[a[0]] = 1;", "*(p + a[0]) = 1;"})
        EXPECT_EQ(lint("prefer_let", "func main() { var n = 1; let p: pointer<int> = &n;\nvar a: int[2] = {1, 2}; " + use + " }"), "2:5") << use;
}

TEST(LintTest, MaxFunctionLines) {
    auto function = [](int lines) {
        string code = "func main() {\n";
        for (int i = 0; i < lines - 2; ++i) code += "    put(1);\n";
        return code + "}\n";
    };
    EXPECT_EQ(lint("max_function_lines", function(61)), "1:6");
    EXPECT_EQ(lint("max_function_lines", function(60)), "");
}

TEST(LintTest, MaxParameters) {
    EXPECT_EQ(lint("max_parameters", "func f(a: int, b: int, c: int, d: int, e: int, f: int, g: int) { }"), "1:6");
    EXPECT_EQ(lint("max_parameters", "func f(a: int, b: int, c: int, d: int, e: int, f: int) { }"), "");
}

TEST(LintTest, MaxDepth) {
    EXPECT_EQ(lint("max_depth", R"(func main() {
    if (1) { while (1) { if (1) { if (1) {
        if (1) { put(1); }
        if (1) { put(2); }
    } } } }
})"), "3:9");
    EXPECT_EQ(lint("max_depth", R"(func main() {
    if (1) { while (1) { if (1) { if (1) { put(1); } } } }
    if (1) { put(1); } else if (2) { put(2); } else if (3) { put(3); } else if (4) { put(4); } else if (5) { put(5); }
})"), "");
}

// ===== Files =====

TEST(LintTest, FindsNothingInImportedCode) {
    Folder folder;
    folder.write("util.dorothy", "func bad_name() { return 1; }");
    folder.write("main.dorothy", "import \"util.dorothy\"; func main() { return bad_name(); }");
    EXPECT_EQ(folder.lint(), "");
}

TEST(LintTest, ChecksTheImportedSpecs) {
    Folder folder;
    folder.write("main.spec.dorothy", "stereotype logic { uses only none; }\n"
                                      "spec class Box as logic { var bad_name: int; var other_name: int; func f(in_put: int) { requires in_put > 0; } }\n"
                                      "spec func g();\n"
                                      "example \"one\" { let a = 1; expect 1; }\n");
    folder.write("main.dorothy", "import \"main.spec.dorothy\";\nclass Box { var bad_name: int; }\n");
    // bad_name is only reported in the code.
    EXPECT_EQ(folder.lint(), "2:17 naming\nmain.spec.dorothy:1:12 naming\nmain.spec.dorothy:2:50 naming\n"
                             "main.spec.dorothy:2:74 naming\nmain.spec.dorothy:4:21 unused_variable");
}

TEST(LintTest, ChecksFrameworkAndExampleSyntax) {
    EXPECT_NO_THROW(lint_file("example/trait_demo.dorothy"));
    EXPECT_NO_THROW(lint_file("example/spec_demo/account.dorothy"));
    EXPECT_NO_THROW(lint_file("frameworks/munchkin/screen.dorothy"));
}

// ===== Comments =====

TEST(LintTest, IgnoreComments) {
    EXPECT_EQ(lint("", R"(func main() {
    let a_b = 1; // lint:ignore naming, unused_variable: a reason, with a comma
    // lint:ignore naming
    // another comment

    let c_d = 1;
    let e_f = "// lint:ignore naming, unused_variable";
    return 0;
})"), "6:9 unused_variable\n7:9 naming\n7:9 unused_variable");
    EXPECT_EQ(lint("naming", "// lint:ignore-file naming\nfunc a_b() { }\nfunc c_d() { }\n"), "");
}

TEST(LintTest, IgnoreCommentsWithCRLF) {
    EXPECT_EQ(lint("naming", "func main() {\r\n    // lint:ignore naming\r\n    let a_b = 1;\r\n    let c_d = 1;\r\n    return 0;\r\n}\r\n"), "4:9");
    EXPECT_EQ(lint("", "// lint:ignore-file naming\r\nfunc a_b() { return 0; }\r\n"), "");
}

TEST(LintTest, InvalidIgnoreComments) {
    EXPECT_EQ(lint("", "// lint:ignore nameing\n// lint:ignore\n  // lint:disable naming\n// lint: a comment\nfunc main() { return 0; }\n"),
              "1:1 invalid_ignore\n2:1 invalid_ignore\n3:3 invalid_ignore");
}

// ===== Settings =====

TEST(LintTest, EveryRuleCanBeTurnedOff) {
    const string code = "import put;\nfunc f(x_y: int, b: int) {\n    var a = 1;\n    if (1) { if (a) { } }\n    return 1;\n    return 2;\n}\n"
                        "func g() { let n = 1; }\n";
    string limits;
    for (auto &rule : default_lint_rules())
        if (rule.second.max) limits += (limits.empty() ? "\"" : ", \"") + rule.first + "\": {\"max\": 1}";
    string all = with_settings("{\"lint\": {\"rules\": {" + limits + "}}}", code);
    for (auto &rule : default_lint_rules()) {
        EXPECT_NE((all + "\n").find(" " + rule.first + "\n"), string::npos) << rule.first << " not in " << all;
        string settings = limits, key = "\"" + rule.first + "\": ";
        size_t at = settings.find(key);
        if (at == string::npos) settings += ", " + key + "\"off\"";
        else settings.insert(at + key.size() + 1, "\"severity\": \"off\", ");
        string found = with_settings("{\"lint\": {\"rules\": {" + settings + "}}}", code);
        EXPECT_EQ((found + "\n").find(" " + rule.first + "\n"), string::npos) << rule.first << " in " << found;
        EXPECT_NE(found, "");
        EXPECT_EQ(found.find("error"), string::npos) << found;
    }
}

TEST(LintTest, SettingsChangeTheSeverity) {
    Folder folder;
    folder.write("main.dorothy", "func a_b() { }");
    EXPECT_EQ(lint_file((folder.root / "main.dorothy").string()).at(0).severity, "warning");
    for (string value : {"\"error\"", "{\"severity\": \"error\"}"}) {
        folder.write(".dorothy/settings.json", "{\"other\": 1, \"lint\": {\"rules\": {\"naming\": " + value + "}}}");
        EXPECT_EQ(lint_file((folder.root / "main.dorothy").string()).at(0).severity, "error");
    }
}

TEST(LintTest, ReportsInvalidSettings) {
    const vector<std::pair<string, string>> cases = {
        {"{\"lint\": 1}", "settings.json:1:10: error[settings.value]: 'lint' must be an object"},
        {"{\"lint\": {\"rule\": {}}}", "'lint' has no key 'rule'"},
        {"{\"lint\": {\"rules\": {\"nameing\": \"off\"}}}", "settings.json:1:21: error[settings.value]: 'lint.rules' has no key 'nameing'"},
        {"{\"lint\": {\"rules\": {\"naming\": \"of\"}}}", "settings.json:1:31: error[settings.value]: the severity of 'lint.rules.naming' must be"},
        {"{\"lint\": {\"rules\": {\"naming\": false}}}", "the severity of 'lint.rules.naming' must be"},
        {"{\"lint\": {\"rules\": {\"naming\": {\"max\": 1}}}}", "'lint.rules.naming' has no key 'max'"},
        {"{\"lint\": {\"rules\": {\"max_depth\": {\"max\": 0}}}}", "'lint.rules.max_depth.max' must be a whole number"},
        {"{\"lint\": {\"rules\": {\"max_depth\": {\"max\": 1.5}}}}", "'lint.rules.max_depth.max' must be a whole number"},
    };
    for (auto &entry : cases) {
        string error = with_settings(entry.first, "func main() { return 0; }");
        EXPECT_NE(error.find(entry.second), string::npos) << entry.second << " got: " << error;
    }
}

// ===== Output =====

TEST(LintTest, Output) {
    Folder folder;
    folder.write("main.dorothy", "func a_b() { }\n");
    string file = (folder.root / "main.dorothy").string();
    string place = display_path(file) + ":1:6";
    std::ostringstream text, text_errors, json, json_errors;
    EXPECT_EQ(run_lint(file, {}, text, text_errors), 0);
    EXPECT_EQ(text.str(), place + ": warning[lint.naming]: function 'a_b' is not in lowerCamelCase\n");
    EXPECT_EQ(text_errors.str(), "0 errors, 1 warning\n");
    LintOptions options;
    options.json = true;
    EXPECT_EQ(run_lint(file, options, json, json_errors), 0);
#ifndef _WIN32 // a path with '\' is escaped
    EXPECT_EQ(json.str(), "{\"code\":\"lint.naming\",\"severity\":\"warning\",\"target\":\"a_b\","
                          "\"message\":\"function 'a_b' is not in lowerCamelCase\",\"location\":\"" + place + "\"}\n");
#endif
    EXPECT_EQ(json_errors.str(), "");
}

TEST(LintTest, ErrorsGiveAnExitCode) {
    Folder folder;
    std::ostringstream out, err;
    string file = (folder.root / "main.dorothy").string();
    folder.write("main.dorothy", "func main() { return 0 }");
    EXPECT_EQ(run_lint(file, {}, out, err), 1);
    EXPECT_NE(out.str().find(":1:24: error[compile]: expected ';'"), string::npos) << out.str();
    EXPECT_EQ(err.str(), "1 error, 0 warnings\n");
    folder.write("main.dorothy", "func a_b() { }");
    folder.write(".dorothy/settings.json", "{\"lint\": {\"rules\": {\"naming\": \"error\"}}}");
    EXPECT_EQ(run_lint(file, {}, out, err), 1);
    folder.write(".dorothy/settings.json", "{");
    EXPECT_EQ(run_lint(file, {}, out, err), 1);
    EXPECT_NE(out.str().find("error[settings.syntax]"), string::npos) << out.str();
}
