/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Runs on Linux, macOS and Windows, also without the rest of the tests
// (make test-z3). The tests that need Z3 are skipped when there is none, unless
// DOROTHY_TEST_Z3 is the version that there has to be.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "../include/z3.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;
using std::string;

namespace {

// ===== A program that pretends to be Z3 =====

// This program itself, when DOROTHY_FAKE_Z3 says how it behaves.

static unsigned long long hash_of(const string &text) {
    unsigned long long hash = 14695981039346656037ull;
    for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

static void wait_forever() {
    while (true) {
#ifdef _WIN32
        Sleep(1000);
#else
        sleep(1);
#endif
    }
}

static void pretend(const string &mode) {
    auto reply = [](const string &text, int status = 0) {
        fputs(text.c_str(), stdout);
        fflush(stdout);
        _exit(status);
    };
    static char line[100];
    if (mode.rfind("version ", 0) == 0) reply("Z3 version " + mode.substr(8) + " - 64 bit\n");
    if (mode == "no version") reply("usage: z3\n");
    if (mode == "nothing") reply("");
    if (mode == "no input") reply("unsat\n");
    if (mode == "endless") while (true) puts("unsat");
    if (mode == "errors first") // more than a pipe holds, before reading anything
        for (int i = 0; i < 100000; ++i) puts("(error \"line 1 column 1: no\")");
    string input;
#ifdef _WIN32
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD count = 0;
    static char buffer[65536];
    while (ReadFile(in, buffer, sizeof(buffer), &count, nullptr) && count) input.append(buffer, count);
#else
    static char buffer[65536];
    for (ssize_t count; (count = read(0, buffer, sizeof(buffer))) > 0;) input.append(buffer, count);
#endif
    const string rest = "(:reason-unknown \"\")\ndorothy-end\n";
    if (mode == "echo") {
        snprintf(line, sizeof(line), "unknown\n(:reason-unknown \"%zu %llu\")\ndorothy-end\n", input.size(), hash_of(input));
        reply(line);
    }
    if (mode == "crash") {
        fputs(("unsat\n" + rest).c_str(), stdout);
        fflush(stdout);
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
        raise(SIGKILL);
#endif
    }
    if (mode == "hang") wait_forever();
    if (mode == "answer and hang") {
        fputs(("unsat\n" + rest).c_str(), stdout);
        fflush(stdout);
        wait_forever();
    }
    if (mode == "status") reply("unsat\n" + rest, 3);
    if (mode == "errors first") reply("unsat\n" + rest, 1);
    reply(mode); // the output itself
}

static struct Pretender {
    Pretender() {
        if (const char *mode = getenv("DOROTHY_FAKE_Z3")) pretend(mode);
    }
} pretender;

// ===== Helpers =====

static void set_variable(const char *name, const char *value) {
#ifdef _WIN32
    // An empty one cannot be set.
    if (_putenv_s(name, value ? value : "")) abort();
#else
    if (value ? setenv(name, value, 1) : unsetenv(name)) abort();
#endif
}

struct Variable { // sets an environment variable for a while
    string name, before;
    bool had = false;
    Variable(const string &name, const char *value) : name(name) {
        if (const char *old = getenv(name.c_str())) { had = true; before = old; }
        set_variable(name.c_str(), value);
    }
    ~Variable() { set_variable(name.c_str(), had ? before.c_str() : nullptr); }
};

static fs::path this_program() {
#ifdef _WIN32
    wchar_t name[4096];
    GetModuleFileNameW(nullptr, name, 4096);
    return name;
#elif defined(__APPLE__)
    char name[4096];
    uint32_t size = sizeof(name);
    return _NSGetExecutablePath(name, &size) ? "" : fs::canonical(name);
#else
    return fs::canonical("/proc/self/exe");
#endif
}

static z3::Solver fake() {
    z3::Solver solver;
    solver.state = z3::Solver::READY;
    solver.path = this_program();
    solver.version = "4.16.0";
    return solver;
}

static z3::Reply ask_fake(const string &mode, const std::vector<string> &names = {}, double seconds = 60) {
    Variable set("DOROTHY_FAKE_Z3", mode.c_str());
    z3::Limits limits;
    limits.seconds = seconds;
    return z3::ask(fake(), "(assert true)", names, limits);
}

static const string kRest = "(:reason-unknown \"\")\n", kEnd = "dorothy-end\n";

// ===== Whatever goes wrong is UNKNOWN =====

TEST(Z3ProcessTest, UnderstandsAnswers) {
    EXPECT_EQ(ask_fake("unsat\n" + kRest + kEnd).answer, z3::UNSAT);
    EXPECT_EQ(ask_fake("sat\n" + kRest + kEnd).answer, z3::SAT);
    EXPECT_EQ(ask_fake("sat\r\n(:reason-unknown \"\")\r\ndorothy-end\r\n").answer, z3::SAT);
    auto unknown = ask_fake("unknown\n(:reason-unknown \"canceled\")\n" + kEnd);
    EXPECT_EQ(unknown.answer, z3::UNKNOWN);
    EXPECT_EQ(unknown.reason, "it gave up: canceled");
    auto values = ask_fake("sat\n" + kRest + "((a (- 4))\n (b\n  ((as const (Array Int Int))   5)))\n" + kEnd, {"a", "b"});
    EXPECT_EQ(values.answer, z3::SAT) << values.reason;
    EXPECT_EQ(values.values["a"], "(- 4)");
    EXPECT_EQ(values.values["b"], "((as const (Array Int Int)) 5)");
}

TEST(Z3ProcessTest, BrokenOutputIsUnknown) {
    for (string output : {
             string("nothing"), string("unsat"), string("unsat\n"), "unsat\n" + kRest, "unsat\n" + kRest + "dorothy-en", kEnd,
             "(error \"line 1 column 1: unknown constant x\")\nunsat\n" + kRest + kEnd,
             "unsat\n(error \"out of memory\")\n" + kEnd, "sat\nunsat\n" + kRest + kEnd,
             "unsat\n" + kRest + kEnd + kEnd, "unsat\n" + kRest + kEnd + ")", "unsat\n" + kRest + "(" + kEnd,
             "timeout\n" + kRest + kEnd, "(unsat)\n" + kRest + kEnd, string("\"unsat"), string(30000, '('),
             string("\xff\xfe\x01")}) {
        auto reply = ask_fake(output);
        EXPECT_EQ(reply.answer, z3::UNKNOWN) << output.substr(0, 100);
        EXPECT_FALSE(reply.reason.empty()) << output.substr(0, 100);
    }
}

TEST(Z3ProcessTest, AnAnswerWithoutTheRightValuesIsUnknown) {
    for (string values : {"", "((a 1))\n", "((a 1) (c 2))\n", "((b 1) (a 2))\n", "((a 1) (b))\n", "((a 1) (b 2) (c 3))\n",
                          "(error \"line 1 column 1: model is not available\")\n"}) {
        EXPECT_EQ(ask_fake("sat\n" + kRest + values + kEnd, {"a", "b"}).answer, z3::UNKNOWN) << values;
        // For this answer there are none, and Z3 reports that as an error with exit code 1.
        EXPECT_EQ(ask_fake("unsat\n" + kRest + values + kEnd, {"a", "b"}).answer, z3::UNKNOWN) << values;
    }
}

TEST(Z3ProcessTest, AbnormalEndIsUnknown) {
    EXPECT_EQ(ask_fake("crash").answer, z3::UNKNOWN);
    EXPECT_EQ(ask_fake("crash").reason, "it crashed");
    EXPECT_EQ(ask_fake("status").answer, z3::UNKNOWN);
    EXPECT_EQ(ask_fake("no input").answer, z3::UNKNOWN);
    EXPECT_EQ(ask_fake("errors first").answer, z3::UNKNOWN);
    auto endless = ask_fake("endless");
    EXPECT_EQ(endless.answer, z3::UNKNOWN);
    EXPECT_EQ(endless.reason, "its output is too long");
}

TEST(Z3ProcessTest, NoAnswerIsUnknown) {
    for (string mode : {"hang", "answer and hang"}) {
        auto start = std::chrono::steady_clock::now();
        auto reply = ask_fake(mode, {}, 0.5);
        EXPECT_EQ(reply.answer, z3::UNKNOWN) << mode;
        EXPECT_EQ(reply.reason, "it did not answer in time") << mode;
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(20)) << mode;
    }
}

TEST(Z3ProcessTest, MissingProgramIsUnknown) {
    auto solver = fake();
    solver.path += "-missing.exe";
    EXPECT_EQ(z3::ask(solver, "(assert false)").reason, "it could not be started");
    EXPECT_EQ(z3::ask({}, "(assert false)").answer, z3::UNKNOWN);
    EXPECT_EQ(z3::ask({}, "(assert false)").reason, "Z3 was not found");
}

// The input arrives as it is: no shell looks at it, and a large one fits.
TEST(Z3ProcessTest, PassesTheInputUnchanged) {
    Variable set("DOROTHY_FAKE_Z3", "echo");
    string script = "; $(touch injected) `touch injected` & touch injected | > injected %PATH% ^ \" ' \\ \x01 \r\n\n";
    for (int i = 0; i < 2; ++i) {
        string sent = script + "\n(check-sat)\n(get-info :reason-unknown)\n(echo \"dorothy-end\")\n";
        auto reply = z3::ask(fake(), script);
        EXPECT_EQ(reply.reason, "it gave up: " + std::to_string(sent.size()) + " " + std::to_string(hash_of(sent)));
        while (script.size() < (5 << 20)) script += script; // more than a pipe holds
    }
    EXPECT_FALSE(fs::exists("injected"));
}

TEST(Z3ProcessTest, RefusesNamesThatAreNotSimple) {
    for (string name : {"", "1a", "a b", "a)(exit", "|a|", "a-b"})
        EXPECT_NE(ask_fake("unsat\n", {name}).reason.find("is not a simple name"), string::npos) << name;
}

TEST(Z3ProcessTest, ReadsIntegers) {
    long long number = 0;
    EXPECT_TRUE(z3::to_integer("5", number)); EXPECT_EQ(number, 5);
    EXPECT_TRUE(z3::to_integer("(- 12)", number)); EXPECT_EQ(number, -12);
    EXPECT_TRUE(z3::to_integer("(- 9223372036854775808)", number)); EXPECT_EQ(number, -9223372036854775807LL - 1);
    for (string text : {"", "9223372036854775808", "1.0", "(- )", "(- x)", "(/ 1 2)", "true", "#x10", "(- 5", "-5", "(- -5)"})
        EXPECT_FALSE(z3::to_integer(text, number)) << text;
}

// ===== Finding Z3 =====

struct Folder {
    fs::path path = fs::temp_directory_path() / ("dorothy z3 " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { fs::create_directories(path); }
    ~Folder() { std::error_code error; fs::remove_all(path, error); }
    fs::path add_z3() const {
#ifdef _WIN32
        fs::path file = path / "z3.exe";
        fs::copy_file(this_program(), file);
#else
        fs::path file = path / "z3";
        fs::create_symlink(this_program(), file);
#endif
        return file;
    }
};

// Adds to PATH, where Windows also looks for the libraries of this program.
static string with_path(const string &directory) {
#ifdef _WIN32
    return directory + ";" + getenv("PATH");
#else
    return directory + ":" + getenv("PATH");
#endif
}

TEST(Z3FindTest, LooksInPath) {
    Folder folder;
    auto file = folder.add_z3();
    Variable version("DOROTHY_FAKE_Z3", "version 4.16.0"), none("DOROTHY_Z3", nullptr);
    Variable path("PATH", with_path(folder.path.string()).c_str());
    auto solver = z3::find();
    EXPECT_EQ(solver.state, z3::Solver::READY) << solver.text();
    EXPECT_EQ(solver.path, file);
    EXPECT_EQ(solver.version, "4.16.0");
    EXPECT_EQ(solver.text().rfind("Z3 4.16.0 (", 0), 0u) << solver.text();

    Variable off("DOROTHY_Z3", "off");
    EXPECT_EQ(z3::find().state, z3::Solver::OFF);
    EXPECT_EQ(z3::ask(z3::find(), "(assert false)").answer, z3::UNKNOWN);
}

// A checked-out project must not be able to bring its own "Z3".
TEST(Z3FindTest, DoesNotLookInTheCurrentDirectory) {
    Folder folder;
    folder.add_z3();
    Variable version("DOROTHY_FAKE_Z3", "version 4.16.0"), none("DOROTHY_Z3", nullptr);
    auto before = fs::current_path();
    fs::current_path(folder.path);
    for (string entries : {"", ".", ":", ";", "./", ".:.", ".;."}) {
        Variable path("PATH", entries.c_str());
        auto solver = z3::find();
        EXPECT_EQ(solver.state, z3::Solver::MISSING) << entries << ": " << solver.text();
    }
    fs::current_path(before);
}

TEST(Z3FindTest, UsesTheProgramThatIsAskedFor) {
    Folder folder;
    auto file = folder.add_z3();
    Variable wanted("DOROTHY_Z3", file.string().c_str());
    for (string version : {"4.8.12", "4.16.0", "5.5.0"}) {
        Variable fake("DOROTHY_FAKE_Z3", ("version " + version).c_str());
        EXPECT_EQ(z3::find().text().rfind("Z3 " + version + " (", 0), 0u) << z3::find().text();
    }
    for (string version : {"4.8.11", "3.9.99", "6.0.0"}) {
        Variable fake("DOROTHY_FAKE_Z3", ("version " + version).c_str());
        auto solver = z3::find();
        EXPECT_EQ(solver.state, z3::Solver::UNUSABLE) << version;
        EXPECT_NE(solver.text().find("version " + version + " is not supported"), string::npos) << solver.text();
    }
    Variable fake("DOROTHY_FAKE_Z3", "no version");
    EXPECT_EQ(z3::find().problem, "it did not tell its version");
    Variable missing("DOROTHY_Z3", (folder.path / "nothing.exe").string().c_str());
    EXPECT_EQ(z3::find().problem, "it is not a program");
}

// ===== With the real Z3 =====

class Z3Test : public ::testing::Test {
protected:
    z3::Solver solver;
    void SetUp() override {
        solver = z3::find();
        const char *needed = getenv("DOROTHY_TEST_Z3");
        if (needed && *needed) {
            ASSERT_EQ(solver.version, needed) << solver.text();
        }
        if (!solver.ready()) GTEST_SKIP() << solver.text();
    }
};

static const string kInts = "(declare-const a Int)(declare-const b Int)\n";

TEST_F(Z3Test, FindsValues) {
    auto reply = z3::ask(solver, kInts + "(assert (and (= (+ a b) 3) (= (- a b) 13)))", {"a", "b"});
    ASSERT_EQ(reply.answer, z3::SAT) << reply.reason;
    EXPECT_EQ(reply.values["a"], "8");
    EXPECT_EQ(reply.values["b"], "(- 5)");
    EXPECT_EQ(z3::ask(solver, kInts + "(assert (< a b))").answer, z3::SAT);
}

TEST_F(Z3Test, ShowsThatThereAreNone) {
    for (std::vector<string> names : {std::vector<string>{}, {"a", "b"}}) {
        auto reply = z3::ask(solver, kInts + "(assert (and (< a b) (< b a)))", names);
        EXPECT_EQ(reply.answer, z3::UNSAT) << reply.reason;
        EXPECT_TRUE(reply.values.empty());
    }
    EXPECT_EQ(z3::ask(solver, kInts + "(assert (< (* a a) 0))").answer, z3::UNSAT); // not linear
}

static const string kCubes = kInts + "(declare-const c Int)(assert (and (> a 1) (> b 1) (> c 1) (= (+ (* a a a) (* b b b)) (* c c c))))";

TEST_F(Z3Test, GivesUpAtTheLimit) {
    z3::Limits limits;
    limits.work = 100000;
    for (std::vector<string> names : {std::vector<string>{}, {"a", "b", "c"}}) {
        auto reply = z3::ask(solver, kCubes, names, limits);
        EXPECT_EQ(reply.answer, z3::UNKNOWN);
        EXPECT_EQ(reply.reason.rfind("it gave up: ", 0), 0u) << reply.reason;
    }
}

TEST_F(Z3Test, AnErrorInTheScriptIsUnknown) {
    for (string script : {"(assert (< missing 0))", "(assert (< a b)", "(assert false))", "(assert (and a b))", "(oops)", "\"", "|"})
        EXPECT_EQ(z3::ask(solver, kInts + "(assert (> a b))(assert (< a b))" + script).answer, z3::UNKNOWN) << script;
}

TEST_F(Z3Test, GivesTheSameResultEachTime) {
    const string script = kInts + "(assert (and (> (* a b) 100) (< (+ a b) 30) (> a b) (not (= (mod a 7) 0))))";
    auto first = z3::ask(solver, script, {"a", "b"});
    ASSERT_EQ(first.answer, z3::SAT) << first.reason;
    for (int i = 0; i < 4; ++i) EXPECT_EQ(z3::ask(solver, script, {"a", "b"}).values, first.values);
}

} // namespace
