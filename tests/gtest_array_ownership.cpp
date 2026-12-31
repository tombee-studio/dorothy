/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Arrays and class instances are reference counted. Each program below runs with a counting allocator
// under AddressSanitizer, so a test fails on a leak, a double free or a use after
// free. main() returns the value to check.
#include <gtest/gtest.h>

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
