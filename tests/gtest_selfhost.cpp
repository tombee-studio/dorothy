/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The parts of the compiler that are written in Dorothy (selfhost/).
#include <gtest/gtest.h>

#include <filesystem>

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
