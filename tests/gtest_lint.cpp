// What the files in tests/language/ cannot check; the rules are in tests/language/lint.txt.
#include <gtest/gtest.h>
#include "../include/lint.hpp"
#include <filesystem>
#include <fstream>

TEST(LintTest, ChecksFrameworkAndExampleSyntax) {
    EXPECT_NO_THROW(lint_file("example/trait_demo.dorothy"));
    EXPECT_NO_THROW(lint_file("example/spec_demo/account.dorothy"));
    EXPECT_NO_THROW(lint_file("frameworks/munchkin/screen.dorothy"));
}

// The script that runs those files removes each '\r'.
TEST(LintTest, IgnoreCommentsWithCRLF) {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dorothy_lint_IgnoreCommentsWithCRLF";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / ".git"); // without settings from a folder above
    const string file = (root / "main.dorothy").string();
    auto lint = [&](const string &code) {
        std::ofstream(file, std::ios::binary) << code;
        string found;
        for (auto &d : lint_file(file)) found += d.location.substr(d.location.find(".dorothy:") + 9) + " " + d.code + "\n";
        return found;
    };
    EXPECT_EQ(lint("func main() {\r\n    // lint:ignore naming\r\n    let a_b = 1;\r\n    let c_d = 1;\r\n    return a_b + c_d;\r\n}\r\n"), "4:9 lint.naming\n");
    EXPECT_EQ(lint("// lint:ignore-file naming\r\nfunc a_b() { return 0; }\r\n"), "");
    std::filesystem::remove_all(root);
}
