// What the files in tests/language/ cannot check with the command: random programs, the work of
// the verifier, and a shorter time limit. See docs/spec/language-tests.md.
#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/check.hpp"
#include <algorithm>
#include <filesystem>
#include <functional>
#include <random>
#include <set>
#include <sstream>

namespace {
// The code is in main.dorothy, the declarations are in s.spec.dorothy.
struct Project {
    std::filesystem::path dir;
    Project(const string &spec, const string &code) {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        string name = info->name();
        std::replace(name.begin(), name.end(), '/', '_'); // a test with a parameter has one
        dir = std::filesystem::temp_directory_path() / ("dorothy_contract_" + name);
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "s.spec.dorothy") << spec;
        std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    }
    ~Project() { std::filesystem::remove_all(dir); }
    string main() const { return (dir / "main.dorothy").string(); }
};

// The error, or the warnings, or "" when everything is proved.
string verify(const string &spec, const string &code) {
    Project project(spec, code);
    SnippetParser parser;
    try {
        parser.parse_file(project.main());
    } catch (const std::exception &e) {
        return e.what();
    }
    string text;
    for (auto &warning : parser.getWarnings()) text += warning + "\n";
    return text;
}
bool contains(const string &text, const string &part) { return text.find(part) != string::npos; }
} // namespace

// The result is in tests/language/contract_array.txt.
TEST(ElementTest, ManyCases) {
    const string product = "(a[k + 1] == n + x ==> x + x <= a[0]) && (k * n >= a[k] || n / 2 != k + x)";
    const string header = "func f(a: long[], b: long[], x: long, n: long, k: long) -> long { ";
    const string spec = "spec " + header + "requires 0 <= k && k < a.length; requires (b[2] == 3 || a[k] != 1 + n) ==> (a[k - 1] > x && a[k] > x && a[k + 1] > x); requires " + product +
                                   "; ensures " + product + "; ensures k >= 0; }";
    const size_t before = linear::numbers_used();
    const string result = verify(spec, header + "a[k] = a[k / 2]; a[k + 1] = 0; return n - 1; }");
    EXPECT_LT(linear::numbers_used() - before, 500000000u); // about two seconds
    EXPECT_TRUE(contains(result, "warning[contract.unproved]")) << result;
    EXPECT_FALSE(contains(result, "'k >= 0'")) << result;
}

// `dorothy check` always waits for 10 seconds.
TEST(CheckTest, Timeouts) {
    Project project("", "example \"loops\" { var i: int = 0; while (i < 1) { i = i * 2; } expect i; }\n"
                        "example \"ok\" { expect 1; }");
    CheckOptions options;
    options.timeout = 1;
    options.build = [](const string &ir, const string &exe) {
        return system(("clang -Wno-override-module -o " + exe + " " + ir).c_str()) == 0;
    };
    std::ostringstream out, err;
    EXPECT_EQ(run_check(project.main(), options, out, err), 1);
    EXPECT_TRUE(contains(out.str(), "error[example.timeout]: example \"loops\"")) << out.str();
    EXPECT_TRUE(contains(err.str(), "1 error, 1 of 2 examples passed")) << err.str();
}

// Random functions: what is proved holds for all arguments, and what is reported
// as wrong does not.
TEST(RecursionTest, AgreesWithRunningIt) {
    std::mt19937 random(191);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    auto text = [](long long n) { return n < 0 ? "(0 - " + to_string(-n) + ")" : to_string(n); };
    struct Function {
        bool narrow;
        int base, a, b, step, times, c, d;
        long long fit(long long n) const { return narrow ? (int)n : n; }
        // Sets `wraps` if a number does not fit.
        long long run(long long n, bool &wraps) const {
            unsigned long long now = 0;
            // From the last call to the first one.
            long long last = n;
            while (last > base) last -= step;
            now = fit((long long)((unsigned long long)a * last + b));
            for (long long i = last + step; i <= n; i += step) {
                const __int128 exact = (__int128)(long long)now * times + (__int128)c * i + d;
                now = fit((long long)(now * times + (unsigned long long)c * i + d));
                wraps = wraps || exact != (long long)now;
            }
            return (long long)now;
        }
    };
    int proofs = 0, limited = 0, violations = 0;
    for (int round = 0; round < 250; ++round) {
        Function f[2];
        for (auto &one : f) one = {pick(0, 2) == 0, pick(-1, 3), pick(0, 1), pick(-2, 3), pick(1, 2), pick(0, 5) ? 1 : pick(-2, 3), pick(0, 1) * pick(-1, 2), pick(-2, 3)};
        if (pick(0, 2)) { f[1] = f[0]; if (pick(0, 1)) f[1].base++; }
        string code;
        for (int i : {0, 1}) {
            const string type = f[i].narrow ? "int" : "long", name = i ? "q" : "p";
            code += "func " + name + "(n: long) -> " + type + " { if (n <= " + text(f[i].base) + ") return " + text(f[i].a) + " * n + " + text(f[i].b) + "; return " + name +
                    "(n - " + text(f[i].step) + ") * " + text(f[i].times) + " + " + text(f[i].c) + " * n + " + text(f[i].d) + "; }\n";
        }
        code += "func h(n: long) -> long { return p(n); }";
        const int low = pick(-2, 4), high = pick(0, 3) ? pick(5, 300) : 100000;
        // Claims that are right for a few numbers.
        bool unused = false;
        const long long x = f[0].run(low + 3, unused), slope = f[0].run(low + 4, unused) - x;
        const int kind = pick(0, 4);
        const string line = text(slope) + " * n + " + text(x - slope * (low + 3));
        const string clause = kind == 0 ? "result == " + line : kind == 1 ? "result >= " + line : kind == 2 ? "result >= " + text(x - 3 * std::abs(slope)) :
                              kind == 3 ? "result % 2 == " + text(x % 2) : "result == q(n)";
        auto holds = [&](long long n, bool &wraps) {
            const long long r = f[0].run(n, wraps), y = slope * n + (x - slope * (low + 3));
            return kind == 0 ? r == y : kind == 1 ? r >= y : kind == 2 ? r >= x - 3 * std::abs(slope) : kind == 3 ? r % 2 == x % 2 : r == f[1].run(n, wraps);
        };
        bool all = true, without_limits = true; // for numbers that do not fit, nothing matters for the second one
        auto check = [&](long long n) {
            bool wraps = false;
            const bool right = holds(n, wraps);
            all = all && right;
            without_limits = without_limits && (right || wraps);
        };
        for (long long n = low; n <= std::min(high, 300); ++n) check(n);
        check(high);
        const string spec = "spec func h(n: long) -> long { requires n >= " + text(low) + " && n <= " + to_string(high) + "; ensures " + clause + "; }";
        const string result = verify(spec, code);
        ASSERT_EQ(result.find("error[parse"), string::npos) << result;
        if (result.empty()) { proofs++; EXPECT_TRUE(all) << spec << "\n" << code; }
        else if (!contains(result, "error[") && !contains(result, "unproved]: '" + clause)) { limited++; EXPECT_TRUE(without_limits) << spec << "\n" << code << result; }
        if (contains(result, "error[contract.ensures]")) { violations++; EXPECT_FALSE(all) << spec << "\n" << code << result; }
    }
    EXPECT_GT(proofs, 5);
    EXPECT_GT(limited, 20); // if no integer wraps around
    EXPECT_GT(violations, 20);
}

// Random functions that call each other, also in their contracts. A clause that
// is not reported as open holds whenever the program gets there.
//
// Nearly every program has a question about floating-point numbers for Z3, which takes about
// half a second. So this is split into parts, and CI runs each of them in another job.
const int kParts = 4;
class CallsInContractsTest : public ::testing::TestWithParam<int> {};
INSTANTIATE_TEST_SUITE_P(Part, CallsInContractsTest, ::testing::Range(0, kParts));
TEST_P(CallsInContractsTest, AgreesWithRunningThem) {
    std::mt19937 random(292);
    auto pick = [&](int low, int high) { return low + (int)(random() % (unsigned)(high - low + 1)); };
    struct Term { int callee, value; }; // a constant, or the result for n + value
    struct Clause { int kind, callee, shift, value; };
    struct Function { int cut; Term low, high; vector<Clause> requires_, ensures; };
    const int kCount = 4;
    int proofs = 0, with_calls = 0, open_ones = 0;
    for (int round = 0; round < 300; ++round) {
        vector<Function> all(kCount);
        // The code only calls functions with a higher number. Contracts call any.
        auto term = [&](int from) { return from + 1 < kCount && pick(0, 2) == 0 ? Term{pick(from + 1, kCount - 1), pick(-1, 1)} : Term{-1, pick(1, 4)}; };
        for (int i = 0; i < kCount; ++i) {
            auto &f = all[i];
            f.cut = pick(-3, 3); f.low = term(i); f.high = pick(0, 2) ? f.low : term(i);
            if (i + 1 < kCount && pick(0, 3) == 0) f.requires_.push_back({4, pick(i + 1, kCount - 1), 0, pick(1, 3)});
            for (int k = pick(1, 2); k > 0; --k) f.ensures.push_back({pick(0, 3), pick(0, kCount - 1), pick(0, 3) ? 0 : pick(-1, 1), pick(1, 4)});
        }
        if (round % kParts != GetParam()) continue; // after all random numbers of this round
        vector<string> names;
        auto call = [&](int callee, int shift) { return names[callee] + "(n" + (shift < 0 ? " - 1)" : shift > 0 ? " + 1)" : ")"); };
        auto shown = [&](const Clause &c, const string &end) {
            const string value = to_string(c.value) + end, other = call(c.callee, c.shift);
            return c.kind == 0 ? "result >= " + value : c.kind == 1 ? "result == " + other : c.kind == 2 ? other + " >= " + value + " || result == 1" + end :
                   c.kind == 3 ? "result >= " + other : other + " >= " + value;
        };
        struct Stop { int function, clause; };
        // `checks`: outside of a clause
        std::function<int(int, int, bool)> value;
        auto holds = [&](const Clause &c, int n, int result) {
            const int other = c.kind ? value(c.callee, n + c.shift, false) : 0;
            return c.kind == 0 ? result >= c.value : c.kind == 1 ? result == other : c.kind == 2 ? other >= c.value || result == 1 : c.kind == 3 ? result >= other : other >= c.value;
        };
        value = [&](int i, int n, bool checks) {
            auto &f = all[i];
            if (checks) for (auto &c : f.requires_) if (!holds(c, n, 0)) throw Stop{i, -1};
            const Term &t = n < f.cut ? f.low : f.high;
            const int result = t.callee < 0 ? t.value : value(t.callee, n + t.value, checks);
            if (checks) for (size_t k = 0; k < f.ensures.size(); ++k) if (!holds(f.ensures[k], n, result)) throw Stop{i, (int)k};
            return result;
        };
        std::set<std::pair<int, int>> reported;
        bool skipped = false;
        for (const char *order : {"pqrs", "srqp"}) {
            names.clear();
            for (const char *c = order; *c; ++c) names.push_back(string(1, *c));
            string spec, code;
            for (int i = 0; i < kCount; ++i) {
                auto &f = all[i];
                auto written = [&](const Term &t) { return t.callee < 0 ? to_string(t.value) + ".0" : call(t.callee, t.value); };
                spec += "spec func " + names[i] + "(n: long) -> double { ";
                for (auto &c : f.requires_) spec += "requires " + shown(c, ".0") + "; ";
                for (auto &c : f.ensures) spec += "ensures " + shown(c, ".0") + "; ";
                spec += "}\n";
                code += "func " + names[i] + "(n: long) -> double { if (n < " + to_string(f.cut) + ") return " + written(f.low) + "; return " + written(f.high) + "; }\n";
            }
            const string result = verify(spec, code);
            ASSERT_EQ(result.find("error["), string::npos) << spec << code << result;
            // It can be too complex. Or there are more clauses than the message about an overflow shows.
            const bool unclear = contains(result, "too complex") || contains(result, " more will be checked");
            if (order[0] == 'p') skipped = unclear;
            EXPECT_EQ(unclear, skipped) << spec << code << result;
            if (unclear) continue;
            auto is_open = [&](const Clause &c, int i) {
                const string text = "'" + shown(c, "") + "' ";
                return contains(result, text + "in " + names[i]) || contains(result, text + "of " + names[i]);
            };
            std::set<std::pair<int, int>> found_open;
            for (int i = 0; i < kCount; ++i) {
                for (size_t k = 0; k < all[i].ensures.size(); ++k) {
                    const bool left = is_open(all[i].ensures[k], i);
                    if (left) { found_open.insert({i, (int)k}); open_ones++; }
                    else { proofs++; with_calls += all[i].ensures[k].kind > 0; }
                }
                for (auto &c : all[i].requires_) if (is_open(c, i)) found_open.insert({i, -1});
            }
            for (int i = 0; i < kCount; ++i)
                for (int n = -8; n <= 8; ++n) {
                    bool starts = true;
                    for (auto &c : all[i].requires_) starts = starts && holds(c, n, 0);
                    if (!starts) continue; // whoever calls it is to blame
                    try { value(i, n, true); } catch (const Stop &stop) {
                        EXPECT_TRUE(found_open.count({stop.function, stop.clause})) << names[i] << "(" << n << ") stops at clause " << stop.clause << " of " << names[stop.function]
                                                                                  << "\n" << spec << code << result;
                    }
                }
            if (order[0] == 'p') reported = found_open;
            EXPECT_EQ(found_open, reported) << spec << code << result;
        }
    }
    RecordProperty("with_calls", with_calls); RecordProperty("proofs", proofs); RecordProperty("open", open_ones);
    EXPECT_GT(with_calls, 50 / kParts);
    EXPECT_GT(proofs, 200 / kParts);
    EXPECT_GT(open_ones, 200 / kParts);
}
