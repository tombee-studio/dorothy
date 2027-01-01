/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Arrays and class instances are reference counted. Each program below runs with a counting allocator
// under AddressSanitizer, so a test fails on a leak, a double free or a use after
// free. main() returns the value to check.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#include "../include/ast.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

using std::string;

namespace {

const char *kCountingAllocator = R"(
#include <stdio.h>
#include <stdlib.h>
static long live;
void *test_malloc(long size) { live++; return malloc(size); }
void *test_realloc(void *ptr, long size) { return realloc(ptr, size); }
void test_free(void *ptr) { if (ptr) live--; free(ptr); }
__attribute__((destructor)) static void report(void) {
    FILE *out = fopen(getenv("DOROTHY_LIVE_FILE"), "w");
    fprintf(out, "%ld", live);
    fclose(out);
}
)";

struct RunResult {
    int value = -1;   // exit code of main; -1 when the program crashed
    long live = -1;   // heap blocks still allocated at exit
    string log;
};

void replace_all(string &text, const string &from, const string &to) {
    for (size_t at = 0; (at = text.find(from, at)) != string::npos; at += to.size())
        text.replace(at, from.size(), to);
}

string emit_ir(const string &source) {
    g_struct_defs.clear();
    g_class_defs.clear();
    g_var_struct_types.clear();
    g_var_class_types.clear();
    g_this_struct.clear();
    g_this_class.clear();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);
    std::ostringstream out;
    LLVMGenCtx ctx(out);
    for (auto func : program)
        if (!func->isImport()) ctx.defined_funcs.insert(func->getName());
    for (auto func : program) func->llvm_pre_register(ctx);
    for (auto func : program) func->llvm_emit(ctx);
    return out.str();
}

string read_file(const string &path) {
    std::ifstream in(path);
    return string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

RunResult run(const string &source, const string &flags = "-fsanitize=address") {
    string ir = emit_ir(source);
    for (const char *name : {"malloc", "realloc", "free"})
        replace_all(ir, string("@") + name + "(", string("@test_") + name + "(");
    if (flags == "-fsanitize=address") replace_all(ir, ") {\n", ") sanitize_address {\n");

    char dir_template[] = "./_tmp_array_ownership_XXXXXX";
    const string dir = mkdtemp(dir_template);
    std::ofstream(dir + "/program.ll") << ir;
    std::ofstream(dir + "/alloc.c") << kCountingAllocator;

    RunResult result;
    string compile = "clang -Wno-override-module " + flags + " -o " + dir + "/program " +
                     dir + "/program.ll " + dir + "/alloc.c > " + dir + "/log 2>&1";
    if (system(compile.c_str()) == 0) {
        // The live count is the leak check; LeakSanitizer is not available everywhere.
        string command = "ASAN_OPTIONS=detect_leaks=0 DOROTHY_LIVE_FILE=" + dir + "/live " +
                         dir + "/program > " + dir + "/log 2>&1";
        int status = system(command.c_str());
        string live = read_file(dir + "/live");
        if (WIFEXITED(status) && !live.empty()) {
            result.value = WEXITSTATUS(status);
            result.live = std::stol(live);
        }
    }
    result.log = read_file(dir + "/log");
    for (const char *name : {"/program.ll", "/alloc.c", "/program", "/live", "/log"})
        unlink((dir + name).c_str());
    rmdir(dir.c_str());
    return result;
}

void expect_clean(const string &source, int value) {
    auto result = run(source);
    EXPECT_EQ(result.value, value) << result.log;
    EXPECT_EQ(result.live, 0) << result.log;
}

const string kItem = "class Item { var id: int; constructor(id: int) { this.id = id; } }\n";
const string kBag = kItem +
    "class Bag { var items: Array<Item>; constructor() { this.items = []; }\n"
    "}\n"
    "impl Bag {\n"
    "  func reset() -> int { this.items = []; return 0; } }\n"
    "func all(bag: Bag) -> Array<Item> { return bag.items; }\n";

}  // namespace

// ===== Fields released with their instance =====

TEST(ArrayOwnershipTest, IssueReproduction) {
    expect_clean(R"(
        class Q { var a: Array<int>; constructor() { this.a = []; } }
        func once() { var q: Q = Q(); }
        func main() -> int { var i: int = 0; while (i < 20000) { once(); i = i + 1; } return 7; }
    )", 7);
}

TEST(ArrayOwnershipTest, IntStringAndDoubleFields) {
    expect_clean(R"(
        class Q {
            var ints: Array<int>; var names: Array<string>; var reals: Array<double>;
            constructor() { this.ints = [1, 2, 3, 4, 5]; this.names = ["a", "b"]; this.reals = [1.5]; }
        }
        func main() -> int {
            var q: Q = Q();
            var i: int = 0;
            while (i < 100) { q.ints.push(i); q.names.push("c"); q.reals.push(2.5); i = i + 1; }
            q.ints[0] = 9; q.names[0] = "z"; q.names.remove("b");
            return q.ints[0] + q.ints.length;
        }
    )", 114);
}

TEST(ArrayOwnershipTest, ClassElementsAreReleasedWithTheArray) {
    expect_clean(kBag + R"(
        func main() -> int {
            var bag: Bag = Bag();
            let kept: Item = Item(3);
            bag.items.push(kept);
            bag.items.push(Item(4));
            bag.items = [kept, Item(5), kept];
            return kept.id + bag.items[1].id;
        }
    )", 8);
}

TEST(ArrayOwnershipTest, ElementOutlivesTheArray) {
    expect_clean(kBag + R"(
        func first() -> Item { var bag: Bag = Bag(); let a: Item = Item(6); bag.items.push(a); let r: Item = bag.items[0]; return r; }
        func main() -> int { let item: Item = first(); return item.id; }
    )", 6);
}

TEST(ArrayOwnershipTest, NullableElementsAndFields) {
    expect_clean(kItem + R"(
        class Q { var a: Array<Item?>; var b: Array<int>?; constructor() { this.a = [null, Item(2)]; this.b = null; } }
        class S { var s: Array<string?>; constructor() { this.s = [null, "x"]; this.s.push(null); this.s.push("y"); } }
        func main() -> int {
            var q: Q = Q(); var s: S = S();
            q.a.push(null); q.a[1] = null; q.a[0] = Item(4);
            q.b = [1]; q.b = null;
            return q.a.length + s.s.length;
        }
    )", 7);
}

TEST(ArrayOwnershipTest, NestedArrays) {
    expect_clean(R"(
        class Grid {
            var rows: Array<Array<int>>;
            constructor() { this.rows = [[1, 2], [3, 4]]; }
        }
        func main() -> int {
            var grid: Grid = Grid();
            let row: Array<int> = [5, 6, 7];
            grid.rows.push(row);
            grid.rows.push([8]);
            grid.rows[0] = row;
            grid.rows[1][0] = 30;
            row.push(100);
            var local: Array<Array<int>> = [[1], row];
            local[0][0] = 9;
            return grid.rows[0][3] + grid.rows[1][0] + grid.rows[3][0] + local[0][0] + grid.rows[2].length;
        }
    )", 151);
}

TEST(ArrayOwnershipTest, NestedArraysOfInstances) {
    expect_clean(kItem + R"(
        class Grid { var rows: Array<Array<Item>>; constructor() { this.rows = []; } }
        func main() -> int {
            var grid: Grid = Grid();
            let shared: Item = Item(5);
            grid.rows.push([shared, Item(1)]);
            grid.rows.push([shared]);
            grid.rows[1].push(Item(2));
            return grid.rows[0][0].id + grid.rows[1][1].id;
        }
    )", 7);
}

TEST(ArrayOwnershipTest, FieldsBehindAny) {
    expect_clean(kItem + R"(
        trait Total { func total() -> int; }
        class Base { var a: Array<int>; constructor() { this.a = [1]; } }
        impl Total for Base { func total() -> int { return this.a.length; } }
        class Leaf {
            var base: Base; var b: Array<string>; var c: Array<Item>;
            constructor() { this.base = Base(); this.b = ["x"]; this.c = [Item(1)]; this.base.a = [1, 2]; }
        }
        impl Total for Leaf { func total() -> int { return this.base.a.length + this.b.length + this.c.length; } }
        func main() -> int { let x: any Total = Leaf(); let y: any Total = Base(); return x.total() * 10 + y.total(); }
    )", 41);
}

// ===== Sharing and reassignment =====

TEST(ArrayOwnershipTest, TwoFieldsShareOneArray) {
    expect_clean(R"(
        class Q { var a: Array<int>; var b: Array<int>; constructor(s: Array<int>) { this.a = s; this.b = s; } }
        func main() -> int {
            let shared: Array<int> = [1];
            var keep: Q = Q(shared);
            if (1 == 1) { var gone: Q = Q(shared); gone.a.push(2); gone.a = []; }
            keep.b.push(3);
            keep.b = keep.a;
            return keep.a.length * 10 + shared.length;
        }
    )", 33);
}

TEST(ArrayOwnershipTest, FieldReassignment) {
    expect_clean(R"(
        class Q { var a: Array<int>; constructor() { this.a = []; } } impl Q { func reset() { this.a = []; } }
        func main() -> int {
            var q: Q = Q();
            let old: Array<int> = q.a;
            var i: int = 0;
            while (i < 50) { q.reset(); q.a.push(i); q.a = [i, i]; q.a = q.a; i = i + 1; }
            old.push(4);
            return old[0] + q.a[1];
        }
    )", 53);
}

TEST(ArrayOwnershipTest, ReassignFieldFromInsideItself) {
    expect_clean(R"(
        class Tree { var rows: Array<Array<int>>; var row: Array<int>; constructor() { this.rows = [[1], [2]]; this.row = []; } }
        func main() -> int {
            var t: Tree = Tree();
            t.row = t.rows[1];
            t.rows = [];
            t.rows = [t.row, t.row];
            t.rows[0] = t.rows[1];
            var grid: Array<Array<int>> = [[4]];
            let inner: Array<int> = grid[0];
            grid = [];
            return t.row[0] + inner[0];
        }
    )", 6);
}

// ===== Values passing through calls =====

TEST(ArrayOwnershipTest, ParametersReturnsAndTemporaries) {
    expect_clean(kBag + R"(
        func make(n: int) -> Array<int> { let a: Array<int> = [n]; a.push(n); return a; }
        func same(a: Array<int>) -> Array<int> { return a; }
        func count(var a: Array<int>) -> int { a = [1]; return a.length; }
        func main() -> int {
            var bag: Bag = Bag();
            bag.items.push(Item(1));
            make(1);
            same([1, 2]);
            all(bag);
            let a: Array<int> = same(make(2));
            var total: int = count(a) + count([1, 2, 3]) + all(bag).length + all(bag).size();
            if (make(3).length == 2) { total = total + 10; }
            while (make(1).length == 3) { total = 0; }
            var i: int = 0;
            for (i = same(a).length; i < make(4).length + 2; i = i + make(1).length - 1) { total = total + 1; }
            all(bag).push(Item(2));
            return total + a.length + bag.items.length;
        }
    )", 20);
}

TEST(ArrayOwnershipTest, InferredVariablesOwnTheirArray) {
    expect_clean(kBag + R"(
        func make() -> Array<int> { return [1, 2]; }
        func main() -> int {
            var bag: Bag = Bag();
            let one: Item = Item(1);
            let items = bag.items; let every = all(bag); let made = make(); let copy = made;
            var literal = [one, one];
            items.push(one);
            literal.push(literal[0]);
            literal[0] = one;
            every.push(every[0]);
            bag.reset();
            return items.length + every.length + made.length + copy[1] + literal.length;
        }
    )", 11);
}

// #262: an array in an array is an array in a variable without a type as well.
TEST(ArrayOwnershipTest, InferredVariablesTakeInnerArrays) {
    expect_clean(R"(func main() -> int { var xs = [[["a"]]]; var ys = xs[0]; if (ys[0][0] == "a") { return 42; } return 1; })", 42);
    expect_clean(R"(
        struct Pair { var rows: Array<Array<string> >; constructor(rows: Array<Array<string> >) { this.rows = rows; } }
        class Grid {
            var rows: Array<Array<string> >; var pair: Pair;
            constructor() { this.rows = [["a" + "b"], ["c" + "d", "e"]]; this.pair = Pair(this.rows); }
        }
        impl Grid {
            func all() -> Array<Array<string> > { return this.rows; }
            func row(i: int) -> Array<string> { return this.rows[i]; }
        }
        func make() -> Array<Array<double> > { return [[1, 2.5], [3]]; }
        func main() -> int {
            var grid = Grid(); var i: int = 0; var count: int = 0;
            while (i < 3) {
                var rows = grid.rows; var all = grid.all(); var row = grid.row(1); var first = rows[0]; var same = (first = all[1]);
                var numbers = make(); var inner = numbers[0]; var third = make()[1]; var n = inner[1];
                if (first[0] != "cd" || same.length != 2 || row[1] != "e") { return 1; }
                if (n != 2.5 || inner[0] != 1.0 || third[0] != 3.0) { return 2; }
                grid.pair.rows = rows; var part = grid.pair.rows; var last = part[1]; last.push("f" + "g");
                grid.rows = [["a" + "b"], ["c" + "d", "e"]];
                if (last[2] != "fg" || row.length != 3) { return 3; }
                count = count + last.length + (first = rows[0]).length; i = i + 1;
            }
            return count;
        }
    )", 12);
}

// The value of an assignment is what the left side has now.
TEST(ArrayOwnershipTest, AssignmentsAreArraysAndInstances) {
    expect_clean(kItem + R"(
        func id(item: Item) -> int { return item.id; }
        func main() -> int {
            var xs = [["a" + "b"], ["c" + "d", "e"]]; var ys = xs[0];
            if ((ys = xs[1])[1] != "e" || (ys = xs[0]).length != 1 || (ys = ["f" + "g"])[0] != "fg") { return 1; }
            var items: Array<Item> = []; var item = Item(1); items.push(item = Item(2)); var other = Item(3);
            if (id(item = other) != 3 || (item = Item(4)).id != 4 || items[0].id != 2) { return 2; }
            return 42;
        }
    )", 42);
}

// The type of an array without a declared type comes from all of its elements.
TEST(ArrayOwnershipTest, InferredLiteralsKnowTheirElements) {
    expect_clean(R"(
        func main() -> int {
            var words = ["a" + "b", "c"]; words.push("d" + "e"); var word = words[2]; words[0] = word + "f"; words.remove("c");
            if (words[0] != "def" || words.length != 2) { return 1; }
            var mixed = [[1], [2.5], []]; mixed[2].push(3); var whole = mixed[0];
            if (whole[0] != 1.0 || mixed[1][0] != 2.5 || mixed[2][0] != 3.0) { return 2; }
            var rows = [[], ["x" + "y"]]; rows[0].push("z" + "w"); var row = rows[0];
            if (row[0] != "zw") { return 3; }
            var maybe = [null, "a" + "b"]; var found = maybe[1];
            if (found == null || maybe[0] != null) { return 4; }
            // The element may be null only from the second time on.
            var last: string? = "a" + "b"; var i: int = 0;
            while (i < 2) { var one = [last]; if (one.length != 1) { return 5; } last = null; i = i + 1; }
            return 42;
        }
    )", 42);
    for (const string &use : std::vector<string>{"var xs = [\"a\", 1];", "var xs = [[1], [\"a\"]];", "var xs = [[1], 2];"})
        EXPECT_THROW(emit_ir("func main() -> int { " + use + " return 0; }"), CompileError) << use;
    // The elements would be read as numbers of the other kind.
    EXPECT_THROW(emit_ir("func main() -> int { var xs: int[] = [1]; var ys: double[] = xs; return 0; }"), CompileError);
}

TEST(ArrayOwnershipTest, EarlyReturnReleasesEveryScope) {
    expect_clean(R"(
        func find(n: int) -> int {
            let a: Array<int> = [1];
            while (n > 0) { let b: Array<int> = [n]; if (b[0] == 1) { let c: Array<int> = [5]; return c[0] + a[0]; } n = n - 1; }
            return 0;
        }
        func main() -> int { return find(4) + find(0); }
    )", 6);
}

TEST(ArrayOwnershipTest, ShadowedVariableKeepsTheOuterArray) {
    expect_clean(R"(
        func main() -> int {
            let a: Array<int> = [1];
            if (1 == 1) { let a: Array<int> = [2, 3]; a.push(4); }
            { let a: int = 5; }
            a.push(6);
            return a.length;
        }
    )", 2);
}

// ===== Arrays released while an expression still uses them =====

TEST(ArrayOwnershipTest, ReleaseDuringEvaluation) {
    expect_clean(kBag + R"(
        class Q {
            var a: Array<int>;
            constructor() { this.a = [4, 5]; }
        }
        impl Q {
            func reset(n: int) -> int { this.a = [9]; return n; }
            func sum(x: Array<int>, n: int) -> int { return x[0] + n; }
        }
        func sum(x: Array<int>, n: int) -> int { return x[1] + n; }
        func name(x: Item, n: int) -> int { return x.id + n; }
        func main() -> int {
            var q: Q = Q();
            var t: int = q.a[q.reset(1)];
            q.a = [1, 2]; t = t + sum(q.a, q.reset(0));
            q.a = [3]; t = t + q.sum(q.a, q.reset(0));
            q.a = [3]; q.a[q.reset(0)] = q.reset(2);
            q.a = [3]; q.a.push(q.reset(1));
            var bag: Bag = Bag();
            bag.items.push(Item(7));
            return t + name(bag.items[0], bag.reset());
        }
    )", 17);
}

TEST(ArrayOwnershipTest, RemoveReleasesOnlyWhatItRemoved) {
    expect_clean(kBag + R"(
        func main() -> int {
            var bag: Bag = Bag();
            let in: Item = Item(1); let out: Item = Item(2);
            bag.items.push(in); bag.items.push(in);
            bag.items.remove(out); bag.items.remove(out);
            bag.items.remove(in);
            bag.items.remove(bag.items[0]);
            return bag.items.length * 100 + in.id + out.id;
        }
    )", 3);
}

// ===== Structs holding arrays =====

TEST(ArrayOwnershipTest, StructFields) {
    expect_clean(kItem + R"(
        struct Inner { var a: Array<int>; constructor() { this.a = [1]; } } impl Inner { func get() -> Array<int> { return this.a; } }
        struct Pair { var b: Array<Item>; var n: int; constructor(b: Array<Item>) { while (b.length < 2) { b.push(Item(1)); } this.b = b; this.n = 1; } }
        class Holder { var inner: Inner; constructor() { this.inner.a = [1, 2]; } }
        func make() -> Inner { var p: Inner = Inner(); p.a.push(2); return p; }
        func take(var p: Inner) -> int { p.a = [7, 7, 7]; return p.a.length; }
        func main() -> int {
            let pair: Pair = Pair([Item(1)]);
            var p: Inner = make();
            var copy: Inner = p;
            copy.a = [];
            var h: Holder = Holder();
            h.inner.a = [1, 2, 3];
            p.get().push(5); let got = p.get();
            return got.length + p.get()[0] + take(p) * 10 + p.a.length + copy.a.length + h.inner.a.length + pair.b.length;
        }
    )", 42);
}

// ===== Instances that are only used once =====

const string kNode =
    "class Node { var id: int; var next: Node?; var tags: Array<int>;\n"
    "  constructor(id: int, next: Node?) { this.id = id; this.next = next; this.tags = [id]; }\n"
    "}\n"
    "impl Node {\n"
    "  func self() -> Node { return this; }\n"
    "  func child() -> Node { return Node(this.id + 1, this); }\n"
    "  func add(other: Node) -> int { return this.id + other.id; } }\n"
    "func make(id: int) -> Node { return Node(id, null); }\n"
    "func pass(node: Node) -> Node { return node; }\n"
    "func maybe(id: int) -> Node? { if (id == 0) { return null; } return make(id); }\n";

TEST(InstanceOwnershipTest, ReturnedInstances) {
    expect_clean(kNode + R"(
        func wrap(id: int) -> Node { return pass(make(id)); }
        func main() -> int {
            var i: int = 0; var t: int = 0;
            while (i < 100) { let a: Node = make(1); let b: Node = a.child(); let c: Node = b.self(); let d: Node = wrap(2); t = b.id + c.id + d.id; i = i + 1; }
            make(1); wrap(1); maybe(0); maybe(1);
            return t;
        }
    )", 6);
}

TEST(InstanceOwnershipTest, TemporaryArguments) {
    expect_clean(kNode + R"(
        class Base { var n: Node; constructor(n: Node) { this.n = n; } }
        class Derived { var base: Base; constructor(id: int) { this.base = Base(Node(id, make(1))); } }
        struct Box { var n: Node; constructor(n: Node) { var i: int = 0; while (i < 3) { i = i + 1; } this.n = n; } } impl Box { func with(o: Node) -> int { return o.id; } }
        func sum(var a: Node, b: Node) -> int { a = Node(a.id, b); return a.id + b.id; }
        func main() -> int {
            let keep: Node = Node(1, Node(2, make(3)));
            let d: Derived = Derived(4);
            var t: int = sum(make(1), Node(2, null)) + keep.add(make(5)) + Node(1, null).add(make(2));
            if (sum(make(1), make(1)) == 2) { t = t + 1; }
            while (sum(make(1), make(1)) == 3) { t = 0; }
            return t + d.base.n.id;
        }
    )", 17);
}

TEST(InstanceOwnershipTest, TemporaryReceiversAndOperands) {
    expect_clean(kNode + R"(
        func main() -> int {
            var t: int = Node(3, make(1)).id + Node(4, null).tags[0] + Node(5, null).child().id;
            let kept: Node = Node(1, null).child().self();
            let tags = Node(8, null).tags;
            if (maybe(1) != null) { t = t + 1; }
            if (maybe(0) == null) { t = t + 1; }
            var list: Array<Node> = [make(1), kept];
            list.push(make(2)); list[0] = make(3); list.remove(make(9)); list.remove(list[0].self());
            return t + kept.id + tags[0] + list.length;
        }
    )", 27);
}

// The optimizer must not turn the release of a literal into a real free. That
// depended on the literal's address, so these 17-byte literals cover every
// offset within 16 bytes. AddressSanitizer would realign them.
TEST(InstanceOwnershipTest, LiteralArgumentsAreNotFreedWhenOptimized) {
    string calls;
    for (char c = 'a'; c < 'a' + 16; ++c)
        calls += string("r.add(\"") + string(16, c) + "\", Item(1));\n";
    auto result = run(kItem +
        "class Names { var last: string; var total: int; constructor() { this.last = \"\"; this.total = 0; }\n"
        "}\n"
        "impl Names {\n"
        "  func add(name: string, item: Item) -> int { this.last = name; this.total = this.total + item.id; return 0; } }\n"
        "func main() -> int { var r: Names = Names();\n" + calls + "return r.total; }\n", "-O2");
    EXPECT_EQ(result.value, 16) << result.log;
    EXPECT_EQ(result.live, 0) << result.log;
}

// ===== Structs in arrays (#216) =====

namespace {

const string kStructs = kItem +
    "struct P { var x: int; var d: double; var c: char; constructor(x: int) { this.x = x; this.d = 0.5; this.c = 7; } }\n"
    "impl P { func add(n: int) -> int { this.x = this.x + n; return this.x; } }\n"
    "struct Ref { var name: string; var item: Item; var tags: Array<string>; var p: P;\n"
    "  constructor(name: string, id: int) { this.name = name + \"!\"; this.item = Item(id); this.tags = [name + \"?\"]; this.p.x = id; } }\n"
    "impl Ref { func rename(name: string) -> int { this.name = name + \".\"; return this.item.id; } }\n"
    "func x_of(p: P) -> int { p.x = p.x + 1; return p.x; }\n"
    "func id_of(r: Ref, n: int) -> int { r.name = \"\"; return r.item.id + n; }\n"
    "func make(id: int) -> Ref { let r: Ref = Ref(\"made\", id); return r; }\n"
    "func pick(list: Array<Ref>, i: int) -> Ref { return list[i]; }\n"
    "func refs() -> Array<Ref> { return [Ref(\"a\", 1), Ref(\"b\", 2)]; }\n";

// What the parser, which runs the checks, reports.
string check_error(const string &source) {
    try {
        emit_ir(source);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}

void expect_rejected(const string &statement, const string &code) {
    string message = check_error(kStructs + "func main() -> int { var ps: P[] = [P(1)]; var n: int = 0;\n" +
                                 statement + "\nreturn n; }\n");
    // The line of the statement, and the code of the error.
    string line = std::to_string(std::count(kStructs.begin(), kStructs.end(), '\n') + 2) + ":";
    EXPECT_EQ(message.compare(0, line.size(), line), 0) << statement << "\n" << message;
    EXPECT_NE(message.find("error[" + code + "]"), string::npos) << statement << "\n" << message;
}

}  // namespace

TEST(StructArrayTest, IssueReproduction) {
    expect_clean(kStructs + R"(
        func main() -> int { var arr: P[] = [P(7), P(9)]; let p: P = arr[1]; return p.x; }
    )", 9);
    expect_clean(kStructs + R"(
        func main() -> int { var arr: P[] = [P(7)]; arr.push(P(9)); return arr[1].x * 10 + arr.length; }
    )", 92);
    expect_clean(kStructs + R"(
        func main() -> int { var arr = [P(7)]; arr.push(P(9)); let p = arr[1]; return p.x + arr[0].x; }
    )", 16);
}

TEST(StructArrayTest, EveryFieldTypeIsKept) {
    expect_clean(kStructs + R"(
        func main() -> int {
            var arr: P[] = [P(-3), P(40)];
            arr[1].d = 2.5;
            let p = arr[1];
            var total: double = p.d * 2.0 + arr[0].d * 2.0;
            var n: int = total;
            return n * 10 + p.c + arr[0].x;
        }
    )", 64);
}

TEST(StructArrayTest, ReadingCopiesTheElement) {
    expect_clean(kStructs + R"(
        func main() -> int {
            var arr: P[] = [P(1), P(2)];
            var p: P = arr[0]; p.x = 50; p.add(1);
            var q: P = P(3); arr.push(q); q.x = 60;
            arr[1] = arr[0]; arr[1].x = 4;
            x_of(arr[0]);
            return arr[0].x * 100 + arr[1].x * 10 + arr[2].x;
        }
    )", 143);
}

TEST(StructArrayTest, FieldsAndMethodsUseTheElementItself) {
    expect_clean(kStructs + R"(
        func main() -> int {
            var arr: P[] = [P(1), P(2)];
            arr[0].x = 5; arr[1].add(3); arr[1].add(arr[0].x);
            var i: int = 0; var total: int = 0;
            for (i = 0; i < arr.length; i = i + 1) { let p: P = arr[i]; total = total + p.x + arr[i].add(1); }
            return total;
        }
    )", 32);
}

TEST(StructArrayTest, ArgumentsAndReturnValues) {
    expect_clean(kStructs + R"(
        func first(arr: P[]) -> P { return arr[0]; }
        func main() -> int {
            var arr: P[] = [P(4), P(6)];
            let p: P = first(arr);
            arr.push(first(arr));
            return p.x * 10 + x_of(arr[1]) + arr[2].x;
        }
    )", 51);
}

TEST(StructArrayTest, ReferencesInElementsAreReleasedOnce) {
    expect_clean(kStructs + R"(
        func main() -> int {
            var list: Array<Ref> = [Ref("a", 1), make(2)];
            var i: int = 0;
            while (i < 20) {
                var r: Ref = list[i]; r.name = r.name + "x"; r.item = Item(i); r.tags.push("t");
                list.push(r); list.push(list[0]); list[0] = Ref("z", i); list[1] = pick(list, 2);
                list[0].name = list[1].name + "y"; list[0].item = Item(3); list[0].tags = ["u" + "v"];
                list[1].rename("n" + "m"); list[2] = list[2];
                i = i + 1;
            }
            return list.length + list[0].item.id + id_of(list[0], list[0].rename("q")) + list[0].p.x;
        }
    )", 70);
}

TEST(StructArrayTest, CopiesOutliveTheArray) {
    expect_clean(kStructs + R"(
        func last() -> Ref { var list: Array<Ref> = refs(); return list[1]; }
        func main() -> int {
            let a: Ref = last();
            let b: Ref = refs()[0];
            let c: P = refs()[1].p;
            return a.item.id * 10 + b.item.id + refs()[1].item.id + refs()[0].rename("r") + c.x + a.tags.length;
        }
    )", 27);
}

// The element stays alive while an argument or a right side replaces it.
TEST(StructArrayTest, ElementsSurviveTheirReplacement) {
    expect_clean(kStructs + R"(
        func drop(list: Array<Ref>) -> int { list[0] = Ref("new", 9); list.push(Ref("more", 8)); return 5; }
        func drop_name(list: Array<Ref>) -> string { list[0] = Ref("new", 9); return "k" + "l"; }
        func main() -> int {
            var list: Array<Ref> = [Ref("old", 1), Ref("b", 2), Ref("c", 3), Ref("d", 4)];
            var n: int = id_of(list[0], drop(list));
            n = n * 10 + list[0].rename(drop_name(list));
            list[0].name = drop_name(list);
            return n + list[0].item.id;
        }
    )", 78);
}

TEST(StructArrayTest, NestedStructsArraysAndClassFields) {
    expect_clean(kStructs + R"(
        struct Group { var main: P; var all: P[]; constructor() { this.main.x = 3; this.all = [P(1), P(2)]; } }
        class World { var groups: Group[]; var pos: P; constructor() { this.groups = [Group()]; this.pos.x = 8; } }
        impl World { func total() -> int { let g: Group = this.groups[0]; return g.main.x + this.groups[0].all[1].x; } }
        func main() -> int {
            var w: World = World();
            w.groups[0].main.x = 5; w.groups[0].main.add(1); w.groups[0].all[1].add(10);
            w.groups.push(w.groups[0]); w.groups[1].main.x = 0;
            var grid: P[][] = [[P(1)], [P(2), P(3)]];
            grid[1].push(w.groups[0].main); grid[1].push(w.pos);
            let p: P = grid[1][2];
            return w.total() * 2 + p.x + grid[1][3].x + grid[1][1].x;
        }
    )", 53);
}

TEST(StructArrayTest, OutOfBoundsStopsTheProgram) {
    auto result = run(kStructs + "func main() -> int { var arr: P[] = [P(1)]; return arr[1].x; }");
    EXPECT_EQ(result.value, 1);
    EXPECT_NE(result.log.find("IndexOutOfBoundsException: index 1"), string::npos) << result.log;
}

TEST(StructArrayTest, CheckAcceptsWhatCompiles) {
    EXPECT_EQ(check_error(kStructs + R"(
        func first(arr: P[]) -> P { return arr[0]; }
        func main() -> int {
            var arr: P[] = [P(1)]; var list: Array<Ref> = refs();
            let a: P = arr[0]; let b = list[0].p; arr.push(a); arr.push(first(arr)); arr.push(list[1].p); arr[0] = b;
            arr[0].x = 2; list[0].p.x = 3; list[0].rename("a");
            return x_of(arr[0]) + x_of(list[0].p) + arr[0].x + b.x + arr[0].add(1);
        }
    )"), "");
}

TEST(StructArrayTest, CheckRejectsWhatDoesNotCompile) {
    const string element = "struct.element", type = "struct.type";
    for (const char *statement : {
             "var p: P = (ps[0] = P(2));", "n = x_of(ps[0] = P(2));", "ps.push(ps[0] = P(2));",
             "ps.remove(P(1));", "ps.remove(ps[0]);", "ps[0];", "if (ps[0]) { n = 1; }", "while (ps[0]) { n = 1; }",
             "n = ps[0] + 1;", "if (ps[0] == ps[0]) { n = 1; }", "n = [1, 2][ps[0]];", "let at = &ps[0];"})
        expect_rejected(statement, element);
    for (const char *statement : {
             "n = ps[0];", "let r: Ref = ps[0];", "ps.push(Ref(\"a\", 1));", "ps[0] = Ref(\"a\", 1);", "ps[0] = 1;",
             "ps.push(1);", "var ns: int[] = [1]; ns.push(ps[0]);", "var qs: P[] = [P(1), 2];",
             "var qs: P[] = [Ref(\"a\", 1)];", "n = id_of(ps[0], 1);"})
        expect_rejected(statement, type);
}

// ===== Assignment of whole structs (#242) =====

TEST(StructAssignTest, CopiesTheValue) {
    expect_clean(kStructs + "func main() -> int { var p = P(1); let q = P(2); p = q; return p.x; }", 2);
    expect_clean(kStructs + R"(
        struct Line { var a: P; var b: P; }
        class K { var p: P; var n: int; constructor(p: P) { this.p = p; } }
        impl K { func set(p: P) -> int { this.p = p; p.x = 70; return this.p.x; } func get() -> P { return this.p; } }
        func two() -> P { return P(2); }
        func main() -> int {
            var p = P(1); var q = P(5); var ps: P[] = [P(6), P(7)];
            p = q; q.x = 9; p.add(1);                    // p = 6
            var line = Line(a=p); line.b = line.a; line.a = two(); line.a.add(1); // 3, 6
            var k = K(q); let copy = k.p;                // 9
            k.set(P(4)); p = k.p; k.p.x = 8; q = k.get(); // p = 4, q = 8
            var total: int = p.x + q.x + line.a.x * 10 + line.b.x + copy.x; // 57
            p = ps[1]; p.x = 20; ps[0] = p; p = p; p = P(p.x + 1); // 21
            var i: int = 0;
            for (q = P(0); i < 3; q = P(q.x + i)) { i = i + 1; } // 6
            return total + p.x + q.x + ps[0].x + ps[1].x;
        }
    )", 111);
}

TEST(StructAssignTest, ReferencesAreReleasedOnce) {
    expect_clean(kStructs + R"(
        struct Tree { var ref: Ref; var others: Array<Ref>;
            constructor(n: int) { let r = Ref("t", n); this.ref = r; this.others = [r]; } }
        class Box { var ref: Ref; constructor(r: Ref) { this.ref = r; } }
        impl Box { func replace(r: Ref) -> Ref { let old = this.ref; this.ref = r; return old; } }
        func main() -> int {
            var total: int = 0; var i: int = 0; var a = Ref("a", 1);
            while (i < 3) {
                let b = Ref("b" + "c", i);
                a = b; a = a; a.name = a.name + "d"; a = make(i); a = Ref(a.name, a.item.id + 1);
                var list = refs(); a = list[1]; list[0].p = list[1].p; list[0] = a;
                var tree = Tree(3); tree.ref = tree.others[0]; tree = Tree(4);
                // The old value owns the array that holds the new one.
                tree.ref = tree.others[0]; let inner = Tree(5); tree = inner;
                var box = Box(tree.ref); a = box.ref; box.ref = Box(a).replace(b); box.ref = list[0];
                Box(a).ref = b;
                if (i == 1) { a = Ref("branch", 8); }
                total = total + a.item.id + box.ref.item.id + list[0].p.x;
                i = i + 1;
            }
            return total;
        }
    )", 30);
}

// The array that holds the source is freed by the assignment.
TEST(StructAssignTest, TheSourceMayBeDestroyed) {
    expect_clean(kStructs + R"(
        struct Node { var item: Item?; var next: Array<Node>?; }
        func main() -> int {
            var n = Node(item=Item(1), next=[Node(item=Item(2), next=[Node(item=Item(3))])]);
            var total: int = 0; var more: int = 1;
            while (more) {
                let item = n.item; if (item != null) { total = total * 10 + item.id; }
                let next = n.next;
                if (next != null) { n = next[0]; } else { more = 0; }
            }
            return total;
        }
    )", 123);
    expect_clean(kStructs + R"(
        class Holder { var ref: Ref; var next: Holder?; constructor(n: int) { this.ref = Ref("h", n); this.next = null; } }
        struct Root { var holder: Holder; var ref: Ref; constructor(h: Holder) { this.holder = h; this.ref = h.ref; } }
        func main() -> int {
            var root = Root(Holder(1)); let other = Root(Holder(2));
            root.ref = root.holder.ref; root = other; root.ref = Holder(6).ref;
            return root.ref.item.id * 10 + other.ref.item.id;
        }
    )", 62);
}

TEST(StructAssignTest, CheckRejectsWhatDoesNotCompile) {
    for (const char *statement : {
             "var p = P(1); p = 1;", "var p = P(1); p = Ref(\"a\", 1);", "var p = P(1); p = n;", "var p = P(1); n = p;",
             "var p = P(1); var q = P(1); p = q = P(2);", "var p = P(1); var q = (p = P(2));", "var p = P(1); if (p = P(2)) { n = 1; }",
             "var r = make(1); r.p = r;", "var p = P(1); n = x_of(p = P(2));"})
        expect_rejected(statement, "struct.type");
    expect_rejected("var p = P(1); p = ps[0] = P(2);", "struct.element");
}

// ===== Structs without a constructor (#225) =====

TEST(StructFieldArgumentsTest, EveryFieldTypeIsSet) {
    expect_clean(kStructs + R"(
        struct Plain { var n: int; var d: double; var c: char; var name: string?; var item: Item?; var p: P; }
        struct Outer { var plain: Plain; var tags: Array<string>?; }
        func main() -> int {
            var n: int = 2; var total: int = 0;
            while (n > 0) {
                let item = Item(n);
                let a: Plain = Plain(name="a" + "b", item=item, d=n + 0.5, n=n, c=3, p=P(4));
                let b = Plain(item=Item(9), name=a.name);
                var ps: Plain[] = [Plain(n=1, item=item), a];
                ps.push(Plain(p=a.p));
                let o = Outer(plain=ps[1], tags=["x" + "y"]);
                let q = Outer(plain=Plain(name="c" + "d"));
                var twice: int = o.plain.d * 2.0;
                total = total + twice + o.plain.n + o.plain.c + o.plain.p.x + ps[2].p.x + ps[0].n + b.n + b.p.x + q.plain.n;
                n = n - 1;
            }
            return total;
        }
    )", 35);
}

// ===== Structs in the methods and constructors of classes (#241) =====

TEST(StructInClassTest, IssueReproduction) {
    const string k = kStructs + "class K { constructor() {} }\n";
    expect_clean(k + "impl K { func f(p: P) -> int { return p.x; } }\n"
                     "func main() -> int { var p = P(4); let k = K(); return k.f(p); }", 4);
    expect_clean(k + "impl K { func g() -> P { let p = P(3); return p; } }\n"
                     "func main() -> int { let k = K(); let p = k.g(); let q: P = k.g(); return p.x * 10 + q.x; }", 33);
}

TEST(StructInClassTest, EveryKindOfValue) {
    expect_clean(kStructs + R"(
        struct Pair { var a: P; var b: P; }
        class K { var p: P; var r: Ref; var total: int;
            constructor(p: P, n: int, r: Ref) { this.p.x = p.x + n; this.r.name = r.name; this.r.item = r.item; this.r.tags = r.tags; p.x = 99; } }
        impl K {
            func own() -> P { return this.p; }
            func make(x: int) -> P { return P(x); }
            func again(x: int) -> P { return this.make(x + 1); }
            func sum(a: P, n: int, b: P) -> int { a.x = a.x + n; return a.x * 10 + b.x; }
            func first(ps: P[]) -> P { return ps[0]; }
            func inner(q: Pair) -> P { return q.b; }
        }
        func main() -> int {
            var p = P(5); var ps: P[] = [P(6)]; var q = Pair(a=p, b=P(8));
            let k = K(p, 1, refs()[1]);
            var n: int = k.sum(k.own(), 1, k.again(2));        // (6 + 1) * 10 + 3
            n = n + k.sum(P(1), 0, ps[0]) + k.sum(q.b, 0, p);  // 16 + 85
            let f = k.first(ps); let i = k.inner(q); let m = K(P(1), 2, Ref("k", 5)).own();
            ps.push(k.make(1)); ps[0] = k.own();
            k.make(3);
            return n + f.x + i.x + m.x + ps[0].x + ps[1].x + p.x + k.r.item.id;
        }
    )", 205);
}

TEST(StructInClassTest, ReferencesAreReleasedOnce) {
    expect_clean(kStructs + R"(
        class Box { var ref: Ref; var seen: int;
            constructor(r: Ref, item: Item) { this.ref.name = r.name; this.ref.item = item; this.ref.tags = r.tags; r.name = ""; } }
        impl Box {
            func take(r: Ref, s: string) -> Ref { r.name = r.name + s; r.item = Item(7); return r; }
            func get() -> Ref { return this.ref; }
            func drop() -> string { this.ref.name = "n" + "m"; this.ref.item = Item(3); return "x" + "y"; }
        }
        func main() -> int {
            var total: int = 0; var i: int = 0;
            while (i < 3) {
                let r = Ref("a", i);
                let box = Box(r, Item(4));
                let a = box.take(box.get(), box.drop());
                let b: Ref = box.take(Ref("q", 1), "r" + "s");
                box.take(make(2), "t"); box.get();
                let c = Box(box.get(), Item(5)).get();
                total = total + a.item.id + b.item.id + c.item.id + box.ref.item.id + r.item.id + c.tags.length;
                i = i + 1;
            }
            return total;
        }
    )", 72);
}

TEST(StructInClassTest, CallsThroughAny) {
    expect_clean(kStructs + R"(
        trait Shape { func move(p: P, r: Ref) -> Ref; func twice(p: P) -> P { let q = P(p.x * 2); return q; } }
        class A { constructor() {} }
        class B { constructor() {} }
        impl Shape for A { func move(p: P, r: Ref) -> Ref { r.item = Item(p.x); return r; } }
        impl Shape for B { func move(p: P, r: Ref) -> Ref { return Ref(r.name, p.x + 1); } }
        func main() -> int {
            var shapes: Array<any Shape> = [A(), B()];
            let s: any Shape = shapes[1];
            let a = shapes[0].move(P(3), make(1)); let b = s.move(s.twice(P(2)), a);
            return a.item.id * 10 + b.item.id;
        }
    )", 35);
}

TEST(StructInClassTest, CheckRejectsWhatDoesNotCompile) {
    const string k = "class K { constructor() {} } impl K { func g() -> P { return P(1); } func f(p: P) -> int { return p.x; } }\n";
    auto error = [&](const string &statement) {
        return check_error(kStructs + k + "func first() -> P { return P(1); } func main() -> int { var n: int = 0; var p = P(1); let k = K();\n" +
                           statement + "\nreturn n; }\n");
    };
    const string line = std::to_string(std::count(kStructs.begin(), kStructs.end(), '\n') + 3) + ":";
    for (const char *statement : {
             "n = k.g().x;", "n = k.g().add(1);", "n = k.g();", "if (k.g()) { n = 1; }", "if (k.g() == p) { n = 1; }", "n = k.f(1);",
             "let r: Ref = k.g();", "n = [1, 2][k.g()];", "if (p) { n = 1; }", "n = p + 1;", "p;", "first();", "n = first().x;"}) {
        string message = error(statement);
        EXPECT_EQ(message.compare(0, line.size(), line), 0) << statement << "\n" << message;
        EXPECT_NE(message.find("error[struct.type]"), string::npos) << statement << "\n" << message;
    }
    EXPECT_EQ(error("k.g(); n = k.f(k.g());"), "");
    EXPECT_NE(check_error(kStructs + "class K { constructor() {} } impl K { func g() -> P { return 1; } }").find("error[struct.type]"), string::npos);
}

// ===== Strings returned by functions (#334) =====

TEST(StringResultOwnershipTest, EachStringIsReleasedOnce) {
    const string declarations = R"(
        import "string.h";
        class K { var text: string; constructor(text: string) { this.text = text; } }
        impl K { func join(s: string) -> string { return this.text + s; } }
        struct S { var text: string; constructor(text: string) { this.text = text; } }
        func f(s: string) -> string { return s + ""; }
        func same(s: string) -> string { return s; }
        func both(a: string, b: string) -> string { return f(a) + f(b); }
        func repeat(s: string, n: int) -> string { if (n == 0) { return ""; } return repeat(s, n - 1) + same(s); }
        func maybe(n: int) -> string? { if (n == 0) { return null; } return f("m"); }
        func size(s: string) -> int { return strlen(s); }
        func list() -> Array<string> { return [f("x") + f("y"), f("z")]; }
        func boxed(s: string) -> S { return S(f(s) + f("!")); }
        func main() -> int {
    )";
    for (const char *use : {
             R"(if (f("x") == f("x") && same("x") != same("y") && f("x") < f("y")) { return 7; })",
             R"(if (f("x") + f("y") == f("xy")) { return 7; })",
             R"(let s: string = f("x") + f("y") + f("z"); if (s == "xyz") { return 7; })",
             R"(let s = f("x") + (f("y") + same("z")); if (s == "xyz") { return 7; })",
             R"(var s: string = ""; s = f("x") + f("y"); s = s + f("z"); s = same(s) + same(s); if (s == "xyzxyz") { return 7; })",
             R"(if (size(f("x") + f("y")) == 2 && f(f("x") + f("y")) == f("xy")) { return 7; })",
             R"(if (both("x", "y") == both("x", "y") && repeat("ab", 3) == repeat("ababab", 1)) { return 7; })",
             R"(var a: Array<string> = []; a.push(f("x") + f("y")); a[0] = f("z") + same(a[0]); a.push(f("x")); a.remove(a[0]); if (a.length == 1 && a[0] == "x") { return 7; })",
             R"(let a = [f("x") + f("y"), f("z")]; if (a[0] + a[1] == list()[0] + list()[1]) { return 7; })",
             R"(var k = K(f("x") + f("y")); k.text = k.text + f("z"); k.text = f("x") + f("y"); if (k.join(f("a") + f("b")) == f("xy") + f("ab")) { return 7; })",
             R"(var s: S = S(f("x") + f("y")); s = boxed(s.text); if (s.text == f("xy") + f("!")) { return 7; })",
             R"(if (maybe(0) != maybe(1) && maybe(1) == maybe(1) && maybe(0) == null && maybe(1) != null) { return 7; })",
             R"(var i: int = 0; while (i < 9 && f("x") + f("y") == f("xy")) { i = i + 1; } for (i = 9; f("x") != f("x"); i = 0) { i = 1; } if (i == 9) { return 7; })",
             R"(var b: char[3] = "yz"; if (f("x") + b == f("x") + f("yz") && f("yz") == b && f("lo") == strstr("hello", "lo")) { return 7; })"}) {
        SCOPED_TRACE(use);
        expect_clean(declarations + use + "\nreturn 1; }", 7);
    }
}
