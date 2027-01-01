/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The parts of the compiler that are written in Dorothy (selfhost/).
#include <gtest/gtest.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <sstream>

#include "../include/condition_text.hpp"
#include "dorothy_runner.hpp"

TEST(SelfhostTest, StringMapKeepsNamesApart) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/string_map.dorothy";
func main() -> int {
    let map: StringMap = StringMap();
    if (map.size() != 0 || map.has("") || map.remove("")) { return 1; }
    map.set("", 5);
    map.set("変数", -7);
    map.set("変", 8);
    if (map.get("", 0) != 5 || map.get("変数", 0) != -7 || map.get("変", 0) != 8) { return 2; }
    // Both names have the hash 3999357677.
    map.set("kckrwnf", 1);
    if (map.has("vxeashr")) { return 3; }
    map.set("vxeashr", 9000000000);
    if (map.get("kckrwnf", 0) != 1 || map.get("vxeashr", 0) != 9000000000) { return 5; }
    if (map.remove("kckrwnf") != 1 || map.has("kckrwnf")) { return 6; }
    if (map.get("vxeashr", 0) != 9000000000 || map.size() != 4) { return 7; }
    // A name made at run time is the same as a literal.
    let half: string = "vxe";
    if (map.get(half + "ashr", 0) != 9000000000) { return 8; }
    let names: Array<string> = map.sorted();
    if (names.length != 4) { return 9; }
    if (names[0] != "" || names[1] != "vxeashr" || names[2] != "変" || names[3] != "変数") { return 10; }
    return 0;
}
)"),
            0);
}

// Random changes, compared with a plain array that has one element for each name.
TEST(SelfhostTest, StringMapMatchesAnArray) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/string_map.dorothy";
func main() -> int {
    let map: StringMap = StringMap();
    var names: Array<string> = [];
    var want: Array<long> = [];
    var seed: long = 1; var step: int = 0; var i: int = 0; var at: int = 0; var size: int = 0;
    let letters: Array<string> = ["a", "b", "c", "d", "e", "f", "g", "h", "i", "j"];
    while (i < 1000) {
        names.push(letters[i / 100] + letters[(i / 10) % 10] + letters[i % 10]);
        want.push(-1);
        i = i + 1;
    }
    while (step < 40000) {
        seed = ((seed * 1664525) + 1013904223) % 4294967296;
        at = (seed / 65536) % 1000;
        // Mostly adds at first and mostly removes at the end, so that the table fills and empties.
        if (((seed / 256) % 40000) > step) {
            if (want[at] < 0) { size = size + 1; }
            want[at] = step;
            map.set(names[at], step);
        } else {
            if (map.remove(names[at]) != (want[at] >= 0)) { return 1; }
            if (want[at] >= 0) { size = size - 1; }
            want[at] = -1;
        }
        if (map.size() != size) { return 2; }
        if ((step % 1000) == 0) {
            let sorted: Array<string> = map.sorted();
            if (sorted.length != size) { return 3; }
            i = 0; at = 0;
            while (i < 1000) {
                if (map.get(names[i], -1) != want[i]) { return 4; }
                if (map.has(names[i]) != (want[i] >= 0)) { return 5; }
                // names is in order.
                if (want[i] >= 0) { if (sorted[at] != names[i]) { return 6; } at = at + 1; }
                i = i + 1;
            }
        }
        step = step + 1;
    }
    return 0;
}
)"),
            0);
}

TEST(SelfhostTest, TextFindsAndCuts) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/text.dorothy";
func main() -> int {
    // Each of these characters has 3 bytes.
    let name: string = "変数";
    if (substr(name, 3, 3) != "数" || substr(name, 0, 99) != name || rest(name, 6) != "") { return 1; }
    if (substr("", 0, 5) != "" || substr("abc", 1, 0) != "" || substr("abc", 1, -1) != "") { return 2; }
    if (find(name, "数", 0) != 3 || findLast("変変変", "変") != 6 || endsWith(name, "数") == 0) { return 3; }
    if (find("aab", "ab", 0) != 1 || find("abab", "ab", 1) != 2 || find("a", "ab", 0) != -1) { return 4; }
    if (findLast("aaa", "aa") != 1 || findLast("a", "ab") != -1 || findLast("", "a") != -1) { return 5; }
    // The same answers as std::string.
    if (find("", "", 0) != 0 || find("abc", "", 3) != 3 || findLast("abc", "") != 3) { return 6; }
    if (hasAt("ab", 1, "b") != 1 || hasAt("ab", 1, "bc") || hasAt("ab", 2, "") != 1) { return 7; }
    if (startsWith("a", "ab") || endsWith("b", "ab") || startsWith("", "") != 1) { return 8; }
    if (trim(" \t変 数\r\n") != "変 数" || trim(" \n") != "" || trim("") != "") { return 9; }
    let first: string = substr(name, 0, 1);
    if (fromByte(name[0]) != first || fromByte('a') != "a" || fromByte(0) != "") { return 10; }
    return 0;
}
)"),
            0);
}

TEST(SelfhostTest, TextReadsNumbers) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/text.dorothy";
func longError(text: string) -> int { let n: LongResult = toLong(text); if (n.error != 0 && n.value != 0) { return -1; } return n.error; }
func doubleError(text: string) -> int { let n: DoubleResult = toDouble(text); if (n.error != 0 && n.value != 0.0) { return -1; } return n.error; }
func main() -> int {
    let most: long = 9223372036854775807;
    let least: long = -9223372036854775807 - 1;
    var n: LongResult = toLong("9223372036854775807");
    if (n.error != 0 || n.value != most || fromLong(most) != "9223372036854775807") { return 1; }
    n = toLong("-9223372036854775808");
    if (n.error != 0 || n.value != least || fromLong(least) != "-9223372036854775808") { return 2; }
    if (longError("9223372036854775808") != outOfRange() || longError("-9223372036854775809") != outOfRange()) { return 3; }
    if (longError("99999999999999999999999") != outOfRange() || longError("99999999999999999999999x") != notNumber()) { return 4; }
    n = toLong("-0012");
    if (n.error != 0 || n.value != -12 || longError("0") != 0 || fromLong(0) != "0") { return 5; }
    if (longError("") != notNumber() || longError("-") != notNumber() || longError("+1") != notNumber()) { return 6; }
    if (longError(" 1") != notNumber() || longError("1 ") != notNumber() || longError("1.5") != notNumber()) { return 7; }

    var d: DoubleResult = toDouble("0.1");
    if (d.error != 0 || d.value != 0.1) { return 11; }
    d = toDouble("-25e-1");
    if (d.error != 0 || d.value != -2.5 || doubleError("0.0") != 0 || doubleError("0e-400") != 0) { return 12; }
    d = toDouble("17976931348623157e292");
    if (d.error != 0 || d.value < 1.5 || doubleError("1e309") != outOfRange() || doubleError("-1e309") != outOfRange()) { return 13; }
    if (doubleError("1e-400") != outOfRange() || doubleError("0.5e-400") != outOfRange()) { return 14; }
    if (doubleError("") != notNumber() || doubleError("inf") != notNumber() || doubleError("nan") != notNumber()) { return 15; }
    if (doubleError("0x10") != notNumber() || doubleError(" 1") != notNumber() || doubleError("1.5.2") != notNumber()) { return 16; }
    if (fromDouble(1.5, 6) != "1.5" || fromDouble(2.0, 17) != "2" || fromDouble(1.0 / 3.0, 6) != "0.333333") { return 17; }
    if (fromDouble(0.1, 17) != "0.10000000000000001" || fromDouble(0.000000001, 17) != "1.0000000000000001e-09") { return 18; }
    return 0;
}
)"),
            0);
}

TEST(SelfhostTest, BufferHoldsEveryByte) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/buffer.dorothy";
func main() -> int {
    let out: Buffer = Buffer();
    let other: Buffer = Buffer();
    var i: int = 0;
    while (i < 1000) { out.addByte(i % 256); i = i + 1; }
    other.add("変");
    other.addBytes(out.bytes, out.length);
    other.add("");
    other.add("数");
    if (out.length != 1000 || other.length != 1006 || other.at(0) != 229 || other.at(1005) != 176) { return 1; }
    i = 0;
    while (i < 1000) { if (other.at(i + 3) != i % 256) { return 2; } i = i + 1; }
    if (other.at(-1) != 0 || other.at(1006) != 0 || other.text() != "変" || out.text() != "") { return 3; }
    other.clear();
    if (other.length != 0 || other.text() != "" || other.at(0) != 0) { return 4; }
    other.add("a");
    other.release();
    if (other.length != 0 || other.text() != "") { return 5; }
    other.clear();
    other.add("b");
    if (other.text() != "b") { return 6; }
    return 0;
}
)"),
            0);
}

TEST(SelfhostTest, BufferGivesAPartAndEscapes) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/buffer.dorothy";
func main() -> int {
    let out: Buffer = Buffer();
    let other: Buffer = Buffer();
    if (out.part(0, 1) != "") { return 1; }
    out.add("ab\"\\変 ~");
    out.addByte(0);
    out.addByte(127);
    if (out.part(0, 2) != "ab" || out.part(1, 1) != "b" || out.part(4, 3) != "変") { return 2; }
    if (out.part(-1, 2) != "" || out.part(11, 1) != "" || out.part(0, 0) != "" || out.part(0, -1) != "") { return 3; }
    // To the end, and to a byte 0. The buffer is the same as before.
    if (out.part(8, 100) != "~" || out.part(10, 9000000000) != fromByte(127) || out.part(9, 2) != "") { return 4; }
    if (out.length != 11 || out.at(8) != '~' || out.at(10) != 127) { return 5; }
    other.addEscaped(out);
    if (other.text() != "ab\\22\\5C\\E5\\A4\\89 ~\\00\\7F") { return 6; }
    return 0;
}
)"),
            0);
}

// With + on a string, this would copy more than 5 TB.
TEST(SelfhostTest, BufferBuildsALongTextFromShortOnes) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/buffer.dorothy";
func main() -> int {
    let out: Buffer = Buffer();
    var i: int = 0;
    while (i < 1250000) { out.add(" %r = i3"); out.addByte('2'); i = i + 1; }
    if (out.length != 11250000 || strlen(out.text()) != 11250000) { return 1; }
    if (substr(out.text(), 11249991, 99) != " %r = i32") { return 2; }
    return 0;
}
)"),
            0);
}

class SelfhostFileTest : public testing::Test {
 protected:
  // Runs `body` with the path of an empty folder in `folder`.
  int run(const std::string &body) {
    const std::string folder = _folder;
    return run_dorothy("import \"selfhost/files.dorothy\";\nfunc main() -> int {\n    let folder: string = \"" +
                       folder + "\";\n" + body + "}\n");
  }
  void SetUp() override { ASSERT_TRUE(mkdtemp(_folder)); }
  void TearDown() override { std::filesystem::remove_all(_folder); }

 private:
  char _folder[32] = "/tmp/dorothy_selfhost_XXXXXX";
};

TEST_F(SelfhostFileTest, KeepsEveryByte) {
  EXPECT_EQ(run(R"(
    let path: string = folder + "/変数.bin";
    let out: Buffer = Buffer();
    let source: Buffer = Buffer();
    var i: int = 0;
    // No byte at all.
    if (writeFile(path, out) != 1 || readFile(path, source) != 0 || source.text() != "") { return 1; }
    // Twice the size of the parts that are read. It has "\r\n", the byte 0, and the byte 26,
    // which ends a text file on Windows.
    while (i < 8192) { out.addByte(((i * 7) + (i / 256)) % 256); i = i + 1; }
    out.add("\r\n");
    if (writeFile(path, out) != 1 || readFile(path, source) != 8194) { return 2; }
    i = 0;
    while (i < 8194) { if (source.at(i) != out.at(i)) { return 3; } i = i + 1; }
    // A shorter file replaces it, and reading adds to the buffer.
    out.clear();
    out.add("a\r\nb");
    if (writeFile(path, out) != 1 || readFile(path, source) != 4 || source.length != 8198) { return 4; }
    source.clear();
    if (readFile(path, source) != 4 || source.text() != "a\r\nb") { return 5; }
    return 0;
)"),
            0);
}

TEST_F(SelfhostFileTest, TellsAFileWithTheByteZero) {
  EXPECT_EQ(run(R"(
    let path: string = folder + "/zero";
    let out: Buffer = Buffer();
    let source: Buffer = Buffer();
    out.add("ab");
    out.addByte(0);
    out.add("c");
    if (writeFile(path, out) != 1 || readFile(path, source) != 4) { return 1; }
    if (strlen(source.text()) != 2 || source.at(2) != 0 || source.at(3) != 'c') { return 2; }
    return 0;
)"),
            0);
}

TEST_F(SelfhostFileTest, ReportsWhatCannotBeReadOrWritten) {
  EXPECT_EQ(run(R"(
    let source: Buffer = Buffer();
    source.add("a");
    if (readFile(folder + "/missing", source) != -1 || readFile("", source) != -1) { return 1; }
    if (readFile(folder, source) != -1 || source.text() != "a") { return 2; }
    if (writeFile(folder + "/missing/a", source) || writeFile(folder, source)) { return 3; }
    return 0;
)"),
            0);
#ifdef __linux__
  // A disk that is always full.
  EXPECT_EQ(run(R"(
    let source: Buffer = Buffer();
    source.add("a");
    return writeFile("/dev/full", source);
)"),
            0);
#endif
}

TEST_F(SelfhostFileTest, ReadsTheOutputOfACommand) {
  EXPECT_EQ(run(R"(
    let source: Buffer = Buffer();
    let output: pointer = popen("echo 変数", "r");
    if (output == null) { return 1; }
    if (readAll(output, source) != 7 || pclose(output) != 0 || trim(source.text()) != "変数") { return 2; }
    return 0;
)"),
            0);
}

// What the program writes to stderr. It must end with exit code 1.
static std::string error_output(const std::string &body) {
  testing::internal::CaptureStderr();
  const int status = run_dorothy("import \"selfhost/diagnostics.dorothy\";\nfunc main() -> int {\n"
                                 "    let errors: Diagnostics = Diagnostics();\n" + body + "    return 0;\n}\n");
  const std::string text = testing::internal::GetCapturedStderr();
  EXPECT_EQ(status, 1) << text;
  return text;
}

TEST(SelfhostTest, DiagnosticsEndTheProgram) {
  // Only the error that ends the program is shown, as for an exception.
  EXPECT_EQ(error_output(R"(
    errors.add("error", "1:1", "a.b", "not shown");
    errors.fail(locationOf("変数.dorothy", 3, 7), "", "expected ';'");
)"),
            "error: 変数.dorothy:3:7: expected ';'\n");
  EXPECT_EQ(error_output(R"(
    errors.fail("", "spec.kind", "100% wrong");
)"),
            "error: error[spec.kind]: 100% wrong\n");
  EXPECT_EQ(error_output(R"(
    errors.failIfAny();
    errors.add("error", locationOf("a.dorothy", 2, 1), "undefined.function", "'f' is not defined");
    errors.add("unimplemented", locationOf("", 1, 2), "unimplemented", "'g' has no body");
    errors.failIfAny();
)"),
            "error: a.dorothy:2:1: error[undefined.function]: 'f' is not defined\n"
            "1:2: unimplemented: 'g' has no body\n");
}

// The table as the generation of LLVM IR uses it. tests/compare_test.sh compares whole headers.
TEST(SelfhostTest, CHeadersFindFunctions) {
  EXPECT_EQ(run_dorothy(R"(
import "selfhost/c_headers.dorothy";
func main() -> int {
    let headers: CHeaders = CHeaders();
    let paths: Array<string> = ["string.h", "math.h", "stdio.h"];
    let length: CFunction? = headers.find(paths, "", "strlen");
    if (length == null) { return 1; }
    if (length.result != "i64" || length.isUnsigned == 0 || length.isVariadic || length.returnsReal()) { return 2; }
    if (length.parameters.length != 1 || length.parameters[0] != "ptr") { return 3; }
    let print: CFunction? = headers.find(paths, "", "printf");
    if (print == null) { return 4; }
    if (print.isVariadic == 0 || print.parameters.length != 1) { return 5; }
    let root: CFunction? = headers.find(paths, "", "sqrt");
    if (root == null) { return 6; }
    if (root.returnsReal() == 0) { return 7; }
    if (headers.find(paths, "", "no_such_function") != null || headers.find([], "", "printf") != null) { return 8; }
    // A header is read only once.
    if (headers.open("stdio.h", "") != headers.open("stdio.h", "")) { return 9; }
    if (headers.open("no_such_header.h", "").names().length != 0) { return 10; }
    return 0;
}
)"),
            0);
}

TEST(SelfhostTest, CHeadersReadTypes) {
  EXPECT_EQ(run_dorothy(R"dorothy(
import "selfhost/c_headers.dorothy";
func main() -> int {
    let types: CTypes = CTypes();
    if (types.toLlvm("long double") != "double" || longDoubleType(113) != "fp128" || longDoubleType(106) != "ppc_fp128") { return 1; }
    if (types.toLlvm("signed char") != "i8" || types.toLlvm("unsigned short") != "i16" || types.toLlvm("_Bool") != "i1") { return 2; }
    if (types.toLlvm("const volatile int[4]") != "ptr" || types.toLlvm("enum color") != "i32") { return 3; }
    if (types.toFunction("int (void (*)(int, int), ...)").text() != "i32 ptr ...") { return 4; }
    if (types.toFunction("int ()").text() != "i32" || types.toFunction("int (int").text() != "i32") { return 5; }
    let escape: string = fromByte(27);
    let colored: string = escape + "[0;1mab" + escape + "[0mc" + escape + "[0";
    if (withoutColors(colored) != "abc") { return 6; }
    if (isPublicName("a_1") == 0 || isPublicName("_a") || isPublicName("") || isPublicName("operator+")) { return 7; }
    if (find(headerProgram("./a.h"), "#include \"./a.h\"", 0) < 0) { return 8; }
    if (find(headerProgram("GL/gl.h"), "__has_include(<OpenGL/gl.h>)", 0) < 0) { return 9; }
    return 0;
}
)dorothy"),
            0);
}

// ===== The prover =====

// What the program writes to stdout. It is not verified, as that takes long for the prover; see
// tests/selfhost_test.sh.
static std::string output_of(const std::string &source) {
  Lexer lexer;
  SnippetParser parser;
  parser.setVerify(false);
  auto tokens = lexer.lex(source);
  testing::internal::CaptureStdout();
  const int status = run_program(parser.parse(tokens), false, "-O1 -lm");
  const std::string text = testing::internal::GetCapturedStdout();
  EXPECT_EQ(status, 0);
  return text;
}

// A file whose name is not used by anything else, until the end of the test.
class TemporaryFile {
 public:
  explicit TemporaryFile(const std::string &text) {
    const int file = mkstemp(_path);
    if (file >= 0) close(file);
    std::ofstream(_path) << text;
  }
  ~TemporaryFile() { remove(_path); }
  std::string path() const { return _path; }

 private:
  char _path[40] = "/tmp/dorothy_selfhost_XXXXXX";
};

namespace {
typedef __int128 Int128;
typedef unsigned __int128 Unsigned128;
const Int128 kMost128 = (Int128)(~(Unsigned128)0 >> 1), kLeast128 = -kMost128 - 1;

std::string halves(Int128 value) {
  return std::to_string((long long)(value >> 64)) + " " + std::to_string((long long)(uint64_t)value);
}
// The lowest bits of the result, and 1 if it did not fit.
std::string checked(bool overflows, const std::string &value) { return value + (overflows ? " 1 " : " 0 "); }
}  // namespace

// Limits and random numbers of every size, compared with the 128 bits of the C++ compiler.
TEST(SelfhostTest, WideMatchesInt128) {
  std::mt19937_64 random(322);
  const Int128 two = 2;
  std::vector<Int128> numbers = {0, 1, two << 30, (two << 30) - 1, two << 31, (two << 31) - 1, two << 61,
                                 (two << 62) - 1, two << 62, (two << 62) + 1, (two << 63) - 1, two << 63,
                                 two << 95, two << 125, kMost128 - 1, kMost128};
  for (size_t i = 0, count = numbers.size(); i < count; ++i) numbers.push_back(-numbers[i]);
  numbers.push_back(kLeast128);
  std::vector<std::pair<Int128, Int128>> pairs;
  for (Int128 a : numbers) for (Int128 b : numbers) pairs.push_back({a, b});
  auto any = [&] {
    const Unsigned128 bits = ((Unsigned128)random() << 64) | random();
    return (Int128)bits >> (random() % 127);
  };
  for (int i = 0; i < 20000; ++i) pairs.push_back({any(), random() % 4 ? any() : numbers[random() % numbers.size()]});

  std::string input, want;
  for (auto [a, b] : pairs) {
    input += halves(a) + " " + halves(b) + "\n";
    const long long x = (long long)a, y = (long long)b;
    Int128 sum, product, opposite;
    long long small_sum, small_product;
    bool is_large = __builtin_add_overflow(a, b, &sum);
    want += checked(is_large, halves(sum));
    // Only what fits is defined.
    is_large = __builtin_mul_overflow(a, b, &product);
    want += checked(is_large, halves(is_large ? 0 : product));
    is_large = __builtin_sub_overflow((Int128)0, a, &opposite);
    want += checked(is_large, halves(opposite));
    is_large = __builtin_add_overflow(x, y, &small_sum);
    want += checked(is_large, std::to_string(small_sum));
    is_large = __builtin_mul_overflow(x, y, &small_product);
    want += checked(is_large, std::to_string(small_product));
    want += halves((Int128)x * y) + " ";
    // Rounded down, by a number from 1 to 2^63.
    const Int128 divisor = (Int128)((uint64_t)b >> 1) + 1;
    want += halves(a / divisor - (a % divisor < 0)) + " ";
    want += std::to_string(a < b) + " " + std::to_string(a == b) + " " + std::to_string(a == x) + "\n";
  }
  TemporaryFile file(input);
  const std::string got = output_of(R"(
import "stdio.h";
import "selfhost/wide.dorothy";
func show(value: Wide, work: Work) { printf("%lld %lld %d ", value.high, value.low, work.recovers()); }
func main() -> int {
    let file: pointer = fopen(")" + file.path() + R"(", "r");
    let work: Work = Work();
    var a: long = 0; var b: long = 0; var c: long = 0; var d: long = 0;
    if (file == null) { return 1; }
    while (fscanf(file, "%lld %lld %lld %lld", &a, &b, &c, &d) == 4) {
        let x: Wide = Wide(high=a, low=b);
        let y: Wide = Wide(high=c, low=d);
        show(addWide(work, x, y), work);
        let product: Wide = multiplyWide(work, x, y);
        if (work.isTooComplex) { work.recovers(); printf("0 0 1 "); } else { show(product, work); }
        show(negateWide(work, x), work);
        let sum: long = addLong(work, b, d);
        printf("%lld %d ", sum, work.recovers());
        let small: long = multiplyLong(work, b, d);
        printf("%lld %d ", small, work.recovers());
        let whole: Wide = multiplyLongs(b, d);
        // The divisor is half of y.low without its sign, and 1.
        var half: long = d / 2;
        if (d < 0) { half = ((d - (((d % 2) + 2) % 2)) / 2) - longLeast(); }
        let quotient: Wide = divideWide(x, sumOf(wide(half), wide(1)));
        printf("%lld %lld %lld %lld ", whole.high, whole.low, quotient.high, quotient.low);
        printf("%d %d %d\n", isLess(x, y), isEqual(x, y), fitsLong(x));
    }
    return 0;
}
)");
  if (got == want) return;
  // All lines would be too long to show.
  std::istringstream got_lines(got), want_lines(want);
  std::string got_line, want_line;
  for (auto [a, b] : pairs) {
    std::getline(got_lines, got_line);
    std::getline(want_lines, want_line);
    ASSERT_EQ(got_line, want_line) << "for " << halves(a) << " and " << halves(b);
  }
  FAIL() << "the output has more lines";
}

namespace {
// Conditions with everything that the prover knows, without any program behind them. They do not
// have to make sense, as both versions have to give the same answer anyway.
class RandomConditions {
 public:
  explicit RandomConditions(unsigned seed) : _random(seed) {}

  void write(std::ostream &out) {
    _atoms.clear();
    _integers.clear();
    _reals.clear();
    proof::Facts known;
    const int kind = pick(0, 5);  // 0: products, 1: floating-point numbers, 2: elements, 3: forall, 4: all
    for (int i = pick(1, 5); i > 0; --i) add_atom();
    if (kind == 0 || kind == 4) add_products();
    if (kind == 1 || kind == 4) add_reals(known);
    for (int i = pick(0, 6); i > 0; --i) (pick(0, 4) ? known.le : known.ne).push_back(lin());
    proof::Accesses accesses;
    if (kind >= 2) for (int i = pick(1, 7); i > 0; --i) {
      if (kind >= 3 && known.universals.size() < 3 && pick(0, 2) == 0) add_universal(known, accesses.size());
      accesses.push_back(access());
    }
    if (kind >= 3) add_universal(known, accesses.size());
    if (!accesses.empty()) known.elements = std::make_shared<proof::Accesses>(accesses);

    const std::set<int> replaced = {_integers[0]};
    proof::Condition condition(_atoms, known);
    if (pick(0, 2) == 0) {
      const long long low = limit(), high = limit();
      condition.range = proof::Range{lin(), std::min(low, high), std::max(low, high)};
    } else {
      for (int i = pick(0, 2); i > 0; --i) (pick(0, 3) ? condition.against.le : condition.against.ne).push_back(lin());
    }
    condition.subject.insert(any(_integers));
    if (!_reals.empty() && pick(0, 3)) condition.subject.insert(any(_reals));
    if (pick(0, 2) == 0) condition.shown.insert(any(_integers));
    condition.wants_example = pick(0, 3) != 0;
    condition.ignores_universals = pick(0, 7) == 0;
    condition.brief = pick(0, 7) == 0;
    if (pick(0, 7) == 0) condition.vague = "it is \"vague\"\n";
    if (pick(0, 7) == 0) condition.doubt = "変";
    if (pick(0, 3) == 0) condition.replaced = &replaced;
    proof::write_condition(out, condition);
    if (pick(0, 9) == 0) proof::write_rows(out, known.le, known.ne);
  }

 private:
  std::mt19937 _random;
  std::vector<proof::Atom> _atoms;
  std::vector<int> _integers, _reals;

  int pick(int low, int high) { return low + (int)(_random() % (unsigned)(high - low + 1)); }
  int any(const std::vector<int> &ids) { return ids[pick(0, (int)ids.size() - 1)]; }
  long long limit() {
    switch (pick(0, 9)) {
      case 0: return INT_MAX;
      case 1: return INT_MIN;
      case 2: return LLONG_MAX - pick(0, 1);
      case 3: return LLONG_MIN + pick(0, 1);
      default: return pick(-20, 20);
    }
  }
  int add(const proof::Atom &atom) {
    _atoms.push_back(atom);
    return (int)_atoms.size() - 1;
  }
  void add_atom() {
    proof::Atom atom{pick(0, 5) ? "" : "not known", proof::kNoLow, proof::kNoHigh};
    if (pick(0, 2)) atom.low = pick(0, 3) ? pick(-5, 5) : INT_MIN;
    if (pick(0, 2)) atom.high = pick(0, 3) ? pick(3, 30) : INT_MAX;
    if (pick(0, 3) == 0) atom.least = pick(-50, 0);
    _integers.push_back(add(atom));
  }
  proof::Lin lin() {
    proof::Lin result = linear::number(pick(0, 15) ? pick(-10, 10) : limit());
    for (int i = pick(1, 3); i > 0; --i) {
      static const int factors[] = {1, 1, 1, -1, -1, -1, 2, -3, 7, 1000003};
      result.terms[any(_integers)] = factors[pick(0, 9)];
    }
    return result;
  }
  void add_products() {
    std::vector<int> products;
    for (int i = pick(1, 2); i > 0; --i) {
      proof::Atom product{"", proof::kNoLow, proof::kNoHigh};
      for (int count = pick(0, 4) ? 2 : 3; count > 0; --count) product.factors.push_back(any(_integers));
      std::sort(product.factors.begin(), product.factors.end());
      products.push_back(add(product));
    }
    _integers.insert(_integers.end(), products.begin(), products.end());
  }
  void add_reals(proof::Facts &known) {
    for (int i = pick(2, 7); i > 0; --i) {
      static const double constants[] = {0, 1, 1.5, 0.1, -3, 10, 1e10, 1e300, INFINITY, -INFINITY, NAN};
      proof::Atom atom{"", proof::kNoLow, proof::kNoHigh};
      const int kind = pick(_reals.empty() ? 5 : 0, 9);
      atom.real.kind = kind > 7 ? proof::Real::CONSTANT : kind > 5 ? proof::Real::INTEGER : kind > 2 ? proof::Real::ANY
                       : kind ? proof::Real::ROUNDED : (proof::Real::Kind)pick(proof::Real::ADD, proof::Real::DIV);
      atom.real.single = pick(0, 1) && (atom.real.kind == proof::Real::ANY || atom.real.kind == proof::Real::INTEGER);
      if (atom.real.kind == proof::Real::CONSTANT) atom.real.value = constants[pick(0, 10)];
      if (atom.real.kind == proof::Real::INTEGER) atom.real.integer = lin();
      if (atom.real.kind >= proof::Real::ROUNDED) atom.real.a = any(_reals);
      if (atom.real.kind >= proof::Real::ADD) atom.real.b = any(_reals);
      _reals.push_back(add(atom));
    }
    for (int i = pick(1, 6); i > 0; --i)
      known.reals.push_back({(proof::RealFact::Op)pick(0, 2), any(_reals), any(_reals), pick(0, 2) != 0});
  }
  proof::Lin index() { return pick(0, 2) ? linear::atom(any(_integers)) : linear::number(pick(0, 3)); }
  proof::ElementAccess access() {
    const proof::Lin array = pick(0, 4) ? linear::number(1) : linear::atom(any(_integers));
    const int kind = pick(0, 8), memory = pick(0, 4) == 0;
    if (kind == 0) return {proof::ElementAccess::LOSE, array, {}, {}, memory};
    return {kind > 3 ? proof::ElementAccess::READ : proof::ElementAccess::WRITE, array, index(),
            pick(0, 5) ? linear::atom(any(_integers)) : linear::number(pick(0, 3)), memory};
  }
  // For one variable, or for two where the second one may depend on the first.
  void add_universal(proof::Facts &known, size_t position) {
    auto fact = std::make_shared<proof::Universal>();
    const std::vector<int> others = _integers;
    const proof::Atom atom{"", proof::kNoLow, proof::kNoHigh};
    auto outer = [&] {
      const int id = any(others);
      fact->outer.insert(id);
      return linear::atom(id);
    };
    auto minus = [](const proof::Lin &a, const proof::Lin &b) { return linear::combine(a, b, -1); };
    fact->first = (int)_atoms.size();
    for (int i = pick(1, 3) / 3; i >= 0; --i) {
      const proof::Lin low = pick(0, 2) ? linear::number(pick(0, 1)) : fact->bound.empty() ? outer() : linear::atom(fact->bound[0]);
      const proof::Lin high = pick(0, 1) ? linear::number(pick(0, 9)) : outer();
      fact->bound.push_back(add(atom));
      fact->ranges.push_back({low, high});
    }
    const int element = add(atom);
    int product = -1;
    if (pick(0, 3) == 0) {
      proof::Atom square = atom;
      square.factors = {fact->bound[0], pick(0, 1) ? element : fact->bound.back()};
      product = add(square);
    }
    for (int i = pick(1, 2); i > 0; --i) {
      proof::Universal::Case one;
      for (size_t k = 0; k < fact->bound.size(); ++k) {
        const proof::Lin variable = linear::atom(fact->bound[k]);
        one.le.push_back(minus(fact->ranges[k].first, variable));
        one.le.push_back(linear::combine(minus(variable, fact->ranges[k].second), linear::number(1), 1));
      }
      if (pick(0, 5)) {
        const proof::Lin place = linear::combine(linear::atom(fact->bound.back()), linear::number(pick(-1, 1)), 1);
        one.reads.push_back({proof::ElementAccess::READ, linear::number(1), place, linear::atom(element), 0});
      }
      const proof::Lin value = linear::atom(product >= 0 && pick(0, 1) ? product : one.reads.empty() ? fact->bound[0] : element);
      const proof::Lin row = minus(value, pick(0, 1) ? outer() : linear::number(pick(-3, 9)));
      if (pick(0, 3) == 0) {
        one.ne.push_back(row);
      } else {
        one.le.push_back(pick(0, 1) ? row : minus(linear::number(0), row));
      }
      fact->never.push_back(one);
    }
    known.universals.push_back({fact, position, pick(0, 9) != 0});
  }
};
}  // namespace

// Also the counterexamples, the reasons and the work have to be the same.
TEST(SelfhostTest, ProverMatchesTheOneInCpp) {
  RandomConditions random(322);
  std::stringstream conditions;
  for (int i = 0; i < 6000; ++i) random.write(conditions);
  TemporaryFile file(conditions.str());
  std::stringstream want;
  proof::prove_conditions(conditions, want);
  const std::string got = output_of(R"(
import "stdio.h";
import "selfhost/condition_text.dorothy";
func main() -> int {
    let file: pointer = fopen(")" + file.path() + R"(", "r");
    if (file == null) { return 1; }
    proveConditions(file);
    return 0;
}
)");
  std::istringstream got_lines(got);
  std::string got_line, want_line, question;
  std::map<std::string, int> answers;
  while (std::getline(want, want_line)) {
    if (want_line[0] != ' ') {
      question = want_line;
      answers[want_line.substr(want_line.find(' ') + 1, 4)]++;
    }
    ASSERT_TRUE(std::getline(got_lines, got_line));
    ASSERT_EQ(got_line, want_line) << "question " << question;
  }
  EXPECT_FALSE(std::getline(got_lines, got_line)) << got_line;
  // The conditions are not all of the same kind.
  for (const char *answer : {"prov", "viol", "unpr", "impo", "poss"}) EXPECT_GT(answers[answer], 50) << answer;
}

// What Z3 is asked about them. Here Z3 does not run; tests/z3_process_test.sh compares its answers.
TEST(SelfhostTest, SmtMatchesTheOneInCpp) {
  RandomConditions random(322);
  std::stringstream conditions;
  for (int i = 0; i < 6000; ++i) random.write(conditions);
  TemporaryFile file(conditions.str());
  std::stringstream want;
  proof::write_smt(conditions, want);
  const std::string got = output_of(R"(
import "stdio.h";
import "selfhost/condition_text.dorothy";
func main() -> int {
    let file: pointer = fopen(")" + file.path() + R"(", "r");
    if (file == null) { return 1; }
    writeSmt(file);
    return 0;
}
)");
  std::istringstream got_lines(got);
  std::string got_line, want_line, question;
  while (std::getline(want, want_line)) {
    if (want_line.find(" atoms") != std::string::npos) question = want_line;
    ASSERT_TRUE(std::getline(got_lines, got_line));
    ASSERT_EQ(got_line, want_line) << "question " << question;
  }
  EXPECT_FALSE(std::getline(got_lines, got_line)) << got_line;
  // All kinds of atoms and facts were there.
  for (const char *part : {"without limits", "forall", "fp.div", "to_fp", "(* a", "(not (= "}) {
    EXPECT_NE(want.str().find(part), std::string::npos) << part;
  }
}
