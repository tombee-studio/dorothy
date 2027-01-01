/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Reference counting of the references held by structs and arrays, and weak
// references (#122).
#include <gtest/gtest.h>

#include <cstdio>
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

static void clear_global_defs() {
    g_struct_defs.clear();
    g_class_defs.clear();
    g_var_struct_types.clear();
    g_var_class_types.clear();
    g_this_struct.clear();
    g_this_class.clear();
}

static std::string sdl2_flags() {
    FILE *fp = popen("sdl2-config --libs 2>/dev/null", "r");
    std::string flags;
    if (fp) {
        char buf[512];
        if (fgets(buf, sizeof(buf), fp)) flags = buf;
        pclose(fp);
    }
    while (!flags.empty() && (flags.back() == '\n' || flags.back() == '\r')) flags.pop_back();
    return flags.empty() ? " -lSDL2" : " " + flags;
}

static int run_llvm(const std::string &source, const std::string &link_flags = "") {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    char tmp_ll[] = "/tmp/dorothy_test_arc_XXXXXX.ll";
    char tmp_bin[] = "/tmp/dorothy_test_arc_bin_XXXXXX";
    int fd_ll = mkstemps(tmp_ll, 3);
    int fd_bin = mkstemp(tmp_bin);
    if (fd_ll >= 0) close(fd_ll);
    if (fd_bin >= 0) close(fd_bin);

    std::ofstream ofs(tmp_ll);
    LLVMGenCtx ctx(ofs);
    for (auto func : program)
        if (!func->isImport()) ctx.defined_funcs.insert(func->getName());
    for (auto func : program) func->llvm_pre_register(ctx);
    for (auto func : program) func->llvm_emit(ctx);
    ofs.close();

    std::string err_file = std::string(tmp_bin) + ".err";
    std::string cmd = "clang -Wno-override-module -o " + std::string(tmp_bin) + " " +
                      std::string(tmp_ll) + link_flags + " >" + err_file + " 2>&1";
    if (system(cmd.c_str()) != 0) {
        std::ifstream efs(err_file);
        std::string err((std::istreambuf_iterator<char>(efs)), std::istreambuf_iterator<char>());
        remove(tmp_ll);
        remove(tmp_bin);
        remove(err_file.c_str());
        throw std::runtime_error("clang compilation failed:\n" + err);
    }
    remove(err_file.c_str());
    int exec_res = system(tmp_bin);
    remove(tmp_ll);
    remove(tmp_bin);
    return WEXITSTATUS(exec_res);
}

static void expect_parse_error(const std::string &source) {
    clear_global_defs();
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    EXPECT_ANY_THROW(parser.parse(tokens));
}

// Freed memory is overwritten, so a use after free shows up as a wrong value
// or a crash instead of reading the old contents.
struct ScribbleFreedMemory {
    ScribbleFreedMemory() { setenv("MallocScribble", "1", 1); }
    ~ScribbleFreedMemory() { unsetenv("MallocScribble"); }
};

// Classes shared by the tests: an object, and a watcher whose weak field
// tells whether the object has been destroyed.
static const char *kObjAndWatch =
    "class Obj {\n"
    "    var v: int;\n"
    "    constructor(v: int) { this.v = v; }\n"
    "}\n"
    "class Watch {\n"
    "    weak var target: Obj?;\n"
    "    constructor() { this.target = null; }\n"
    "}\n";

// =======================================================
// Structs
// =======================================================

// The example from the issue: copying a struct did not retain its class
// leaf, so overwriting the copy's leaf freed the object still in `a`.
TEST(ArcTest, StructCopyRetainsClassLeaf) {
    ScribbleFreedMemory scribble;
    std::string src = std::string(kObjAndWatch) +
        "struct Holder {\n"
        "    var o: Obj?;\n"
        "    var n: int;\n"
        "}\n"
        "func main() -> int {\n"
        "    var a: Holder = Holder();\n"
        "    a.o = Obj(1);\n"
        "    var b: Holder = a;\n"
        "    b.o = Obj(2);\n"
        "    var x: Obj? = a.o;\n"
        "    var y: Obj? = b.o;\n"
        "    if (x == null) { return 100; }\n"
        "    if (y == null) { return 101; }\n"
        "    return x.v * 10 + y.v;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 12);
}

// A struct variable releases its reference leaves when its scope ends, and
// every copy owns its own references.
TEST(ArcTest, StructLeavesAreReleasedAtScopeEnd) {
    std::string src = std::string(kObjAndWatch) +
        "struct Holder {\n"
        "    var o: Obj?;\n"
        "    var label: string;\n"
        "    var list: Array<Obj>?;\n"
        "    constructor() {\n"
        "        this.o = null;\n"
        "        this.label = \"\";\n"
        "        this.list = null;\n"
        "    }\n"
        "}\n"
        "func fill(w1: Watch, w2: Watch) {\n"
        "    var h: Holder = Holder();\n"
        "    h.o = Obj(1);\n"
        "    h.label = \"a\" + \"b\";\n"
        "    var list: Array<Obj> = [Obj(2)];\n"
        "    h.list = list;\n"
        "    w1.target = h.o;\n"
        "    w2.target = list[0];\n"
        "    var copy: Holder = h;\n"
        "    return 0;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var w1: Watch = Watch();\n"
        "    var w2: Watch = Watch();\n"
        "    fill(w1, w2);\n"
        "    if (w1.target == null) { ok = ok + 1; }\n"
        "    if (w2.target == null) { ok = ok + 2; }\n"
        "    var i: int = 0;\n"
        "    var w3: Watch = Watch();\n"
        "    while (i < 3) {\n"
        "        var h: Holder = Holder();\n"
        "        h.o = Obj(i);\n"
        "        w3.target = h.o;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (w3.target == null) { ok = ok + 4; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 7);
}

// Struct parameters and returned structs are copies: changing the copy
// leaves the caller's references alive.
TEST(ArcTest, StructParametersAndReturnsOwnTheirReferences) {
    ScribbleFreedMemory scribble;
    std::string src = std::string(kObjAndWatch) +
        "struct Pair {\n"
        "    var name: string;\n"
        "    var obj: Obj?;\n"
        "    var nums: Array<int>?;\n"
        "    constructor() {\n"
        "        this.name = \"\";\n"
        "        this.obj = null;\n"
        "        this.nums = null;\n"
        "    }\n"
        "}\n"
        "func rename(p: Pair) -> string {\n"
        "    p.name = \"changed\" + \"\";\n"
        "    p.obj = null;\n"
        "    p.nums = null;\n"
        "    return p.name;\n"
        "}\n"
        "func make(s: string) -> Pair {\n"
        "    var p: Pair = Pair();\n"
        "    p.name = s + \"!\";\n"
        "    p.obj = Obj(3);\n"
        "    p.nums = [4, 5];\n"
        "    return p;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var a: Pair = make(\"x\");\n"
        "    var r: string = rename(a);\n"
        "    var filler: string = \"\";\n"
        "    var i: int = 0;\n"
        "    while (i < 100) {\n"
        "        filler = \"xxxxxxxxxx\" + \"yy\";\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (a.name == \"x!\") { ok = ok + 1; }\n"
        "    var o: Obj? = a.obj;\n"
        "    if (o != null) {\n"
        "        if (o.v == 3) { ok = ok + 2; }\n"
        "    }\n"
        "    var nums: Array<int>? = a.nums;\n"
        "    if (nums != null) {\n"
        "        if (nums[1] == 5) { ok = ok + 4; }\n"
        "    }\n"
        "    if (r == \"changed\") { ok = ok + 8; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 15);
}

// The struct inside a class releases its reference leaves with the class.
TEST(ArcTest, ClassOwnedStructReleasesLeaves) {
    std::string src = std::string(kObjAndWatch) +
        "struct Slot {\n"
        "    var o: Obj?;\n"
        "    var list: Array<Obj>?;\n"
        "}\n"
        "class Owner {\n"
        "    var slot: Slot;\n"
        "    constructor() {}\n"
        "}\n"
        "func fill(w1: Watch, w2: Watch) {\n"
        "    var owner: Owner = Owner();\n"
        "    owner.slot.o = Obj(1);\n"
        "    var list: Array<Obj> = [Obj(2)];\n"
        "    owner.slot.list = list;\n"
        "    w1.target = owner.slot.o;\n"
        "    w2.target = list[0];\n"
        "    return 0;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var w1: Watch = Watch();\n"
        "    var w2: Watch = Watch();\n"
        "    fill(w1, w2);\n"
        "    if (w1.target == null) { ok = ok + 1; }\n"
        "    if (w2.target == null) { ok = ok + 2; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 3);
}

// =======================================================
// Arrays
// =======================================================

TEST(ArcTest, ArraysReleaseTheirElements) {
    std::string src = std::string(kObjAndWatch) +
        "func make(v: int) -> Array<Obj> {\n"
        "    var a: Array<Obj> = [Obj(v)];\n"
        "    return a;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var list: Array<Obj> = [Obj(1), Obj(2)];\n"
        "    var w1: Watch = Watch();\n"
        "    var w2: Watch = Watch();\n"
        "    w1.target = list[0];\n"
        "    w2.target = list[1];\n"
        // Overwriting an element releases the old one.
        "    list[0] = Obj(3);\n"
        "    if (w1.target == null) { ok = ok + 1; }\n"
        // Removing an element releases it.
        "    list.remove(list[1]);\n"
        "    if (w2.target == null) { ok = ok + 2; }\n"
        // An array of arrays releases the inner arrays and their elements.
        "    var grid: Array<Array<Obj>> = [[Obj(4)]];\n"
        "    var w3: Watch = Watch();\n"
        "    var row: Array<Obj> = grid[0];\n"
        "    w3.target = row[0];\n"
        "    row = [];\n"
        "    grid = [];\n"
        "    if (w3.target == null) { ok = ok + 4; }\n"
        // An array returned by a function lives as long as its owner.
        "    var m: Array<Obj> = make(5);\n"
        "    var w4: Watch = Watch();\n"
        "    w4.target = m[0];\n"
        "    if (w4.target != null) { ok = ok + 8; }\n"
        "    m = [];\n"
        "    if (w4.target == null) { ok = ok + 16; }\n"
        // A pushed element lives as long as the array; the array is freed
        // with its last owner (the class field).
        "    var w5: Watch = Watch();\n"
        "    var holder: Holder = Holder();\n"
        "    holder.items.push(Obj(6));\n"
        "    w5.target = holder.items[0];\n"
        "    if (w5.target != null) { ok = ok + 32; }\n"
        "    holder = Holder();\n"
        "    if (w5.target == null) { ok = ok + 64; }\n"
        "    return ok;\n"
        "}\n"
        "class Holder {\n"
        "    var items: Array<Obj>;\n"
        "    constructor() { this.items = []; }\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 127);
}

// Strings and arrays dropped in a loop are freed, so malloc hands the same
// memory out again (the address keeps repeating). If they leaked, every
// iteration would get a new address.
TEST(ArcTest, DroppedStructsAndArraysAreFreed) {
    std::string src =
        "import \"string.h\";\n"
        "struct Box {\n"
        "    var label: string;\n"
        "    var parts: Array<string>?;\n"
        "    constructor() {\n"
        "        this.label = \"\";\n"
        "        this.parts = null;\n"
        "    }\n"
        "}\n"
        "class Owner {\n"
        "    var box: Box;\n"
        "    var names: Array<string>;\n"
        "    constructor() {\n"
        "        this.box.label = \"\";\n"
        "        this.box.parts = null;\n"
        "        this.names = [];\n"
        "    }\n"
        "}\n"
        "func words(n: int) -> Array<string> {\n"
        "    var a: Array<string> = [\"w\" + \"x\", \"y\"];\n"
        "    return a;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var i: int = 0;\n"
        "    var reuse: int = 0;\n"
        "    var prev1: long = 0;\n"
        "    var prev2: long = 0;\n"
        "    var addr: long = 0;\n"
        // A struct with a string leaf, copied and dropped.
        "    while (i < 1000) {\n"
        "        var b: Box = Box();\n"
        "        b.label = \"abcdef\" + \"ghijkl\";\n"
        "        var c: Box = b;\n"
        "        addr = strchr(c.label, 97);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 1; }\n"
        // An array of strings, created by a literal and dropped.
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        var list: Array<string> = [\"abc\" + \"def\"];\n"
        "        addr = strchr(list[0], 97);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 2; }\n"
        // An array returned by a function and only indexed.
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        var w: Array<string> = words(i);\n"
        "        addr = strchr(w[0], 119);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 4; }\n"
        // A class with a struct field and an array field.
        "    i = 0; reuse = 0; prev1 = 0; prev2 = 0;\n"
        "    while (i < 1000) {\n"
        "        var o: Owner = Owner();\n"
        "        o.box.label = \"mnop\" + \"qrst\";\n"
        "        o.box.parts = [\"m\" + \"n\"];\n"
        "        o.names.push(\"uv\" + \"wx\");\n"
        "        addr = strchr(o.box.label, 109);\n"
        "        if (addr == prev1) { reuse = reuse + 1; }\n"
        "        if (addr == prev2) { reuse = reuse + 1; }\n"
        "        prev2 = prev1;\n"
        "        prev1 = addr;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    if (reuse > 500) { ok = ok + 8; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 15);
}

// =======================================================
// Weak references
// =======================================================

TEST(ArcTest, WeakFieldReadsNullAfterObjectIsFreed) {
    std::string src = std::string(kObjAndWatch) +
        "class Node {\n"
        "    var child: Node?;\n"
        "    weak var parent: Node?;\n"
        "    constructor() {\n"
        "        this.child = null;\n"
        "        this.parent = null;\n"
        "    }\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var w: Watch = Watch();\n"
        "    var o: Obj = Obj(7);\n"
        "    w.target = o;\n"
        "    var seen: Obj? = w.target;\n"
        "    if (seen != null) {\n"
        "        if (seen.v == 7) { ok = ok + 1; }\n"
        "    }\n"
        "    seen = null;\n"
        "    o = Obj(8);\n"
        "    if (w.target == null) { ok = ok + 2; }\n"
        // A weak field does not keep a new object alive.
        "    w.target = Obj(9);\n"
        "    if (w.target == null) { ok = ok + 4; }\n"
        // A child's weak reference to its parent does not keep the parent
        // alive, so the pair is freed.
        "    var p: Node = Node();\n"
        "    var c: Node = Node();\n"
        "    p.child = c;\n"
        "    c.parent = p;\n"
        "    if (c.parent != null) { ok = ok + 8; }\n"
        "    p = Node();\n"
        "    if (c.parent == null) { ok = ok + 16; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src), 31);
}

TEST(ArcTest, WeakRequiresNullableClassField) {
    expect_parse_error(
        "class A {\n"
        "    weak var n: int;\n"
        "}\n"
        "func main() -> int { return 0; }\n");
    expect_parse_error(
        "class A {\n"
        "    weak var other: A;\n"
        "}\n"
        "func main() -> int { return 0; }\n");
    expect_parse_error(
        "class A {\n"
        "    weak } impl A { func f() {}\n"
        "}\n"
        "func main() -> int { return 0; }\n");
}

// Removing an Entity that has components from a Scene frees both: a component
// is given its entity when it is called, and does not keep it.
TEST(ArcTest, GlindaEntityWithComponentsIsFreedWhenRemoved) {
    std::string src =
        "import \"frameworks/glinda/glinda.dorothy\";\n"
        "class Probe { }\n"
        "impl Component for Probe {\n"
        "    func getName() -> string { return \"Probe\"; }\n"
        "}\n"
        "class Watcher {\n"
        "    weak var entity: Entity?;\n"
        "    weak var component: Probe?;\n"
        "    constructor() {\n"
        "        this.entity = null;\n"
        "        this.component = null;\n"
        "    }\n"
        "}\n"
        "func spawn(scene: Scene, w: Watcher) {\n"
        "    var e: Entity = Entity();\n"
        "    var c: Probe = Probe();\n"
        "    e.addComponent(c);\n"
        "    scene.addEntity(e);\n"
        "    scene.addEntity(Entity());\n"
        "    w.entity = e;\n"
        "    w.component = c;\n"
        "    return 0;\n"
        "}\n"
        "func despawn(scene: Scene, w: Watcher) {\n"
        "    var e: Entity? = w.entity;\n"
        "    if (e != null) {\n"
        "        scene.removeEntity(e);\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "func main() -> int {\n"
        "    var ok: int = 0;\n"
        "    var scene: Scene = Scene();\n"
        "    var w: Watcher = Watcher();\n"
        "    spawn(scene, w);\n"
        "    scene.update();\n"
        "    if (w.entity != null) { ok = ok + 1; }\n"
        "    if (w.component != null) { ok = ok + 2; }\n"
        "    despawn(scene, w);\n"
        "    if (w.entity == null) { ok = ok + 4; }\n"
        "    if (w.component == null) { ok = ok + 8; }\n"
        "    if (scene.firstEntity != null) { ok = ok + 16; }\n"
        "    return ok;\n"
        "}\n";
    EXPECT_EQ(run_llvm(src, sdl2_flags()), 31);
}

// =======================================================
// Instances returned by functions (#254)
// =======================================================

// `make` also keeps the instance in `last`, so releasing it too often or not at
// all shows up in the weak field.
TEST(ArcTest, ReturnedInstanceIsReleasedAfterItsUse) {
    const string types = R"(
import "string.h";
trait Named { func value() -> int; func name() -> string; func self() -> any Named; }
struct Pair { var a: int; var b: int; }
class K { var n: int; var text: string; var pair: Pair;
    constructor(n: int) { this.n = n; this.text = "k" + "3"; this.pair.b = 7; } }
impl Named for K {
    func value() -> int { return this.n; }
    func name() -> string { return this.text; }
    func self() -> any Named { return this; }
}
class Log { var last: K?; weak var seen: K?; constructor() { this.last = null; this.seen = null; } }
func make(log: Log) -> K { let k = K(3); log.last = k; log.seen = k; return k; }
func wrap(log: Log) -> any Named { return make(log); }
func named(log: Log) -> string { return make(log).text; }
func twice(n: int, m: int) -> int { return n + m; }
// 0 when `log` holds the only reference that is left.
func rest(log: Log) -> int {
    if (log.seen == null) return 1;
    log.last = null;
    if (log.seen != null) return 2;
    return 0;
}
func main() -> int {
    let log = Log();
)";
    for (string use : {"if (make(log).value() != 3) return 10;", "if (make(log).n != 3) return 10;",
                       "make(log).value();", "make(log).n = 4; let k: K? = log.last; if (k == null) return 10; if (k.n != 4) return 11;",
                       "if (strcmp(make(log).name(), \"k3\") != 0) return 10;", "if (strcmp(make(log).text, \"k3\") != 0) return 10;",
                       "let s = make(log).text; if (strcmp(s, \"k3\") != 0) return 10;", "if (strcmp(named(log), \"k3\") != 0) return 10;",
                       "if (make(log).pair.b != 7) return 10;", "let p = make(log).pair; if (p.b != 7) return 10;",
                       "if (wrap(log).value() != 3) return 10;", "if (wrap(log).self().self().value() != 3) return 10;",
                       "if (make(log).self().value() != 3) return 10;", "let v = wrap(log).self(); if (v.value() != 3) return 10;",
                       "if (twice(make(log).n, wrap(log).value()) != 6) return 10;",
                       "var i: int = 0; while (make(log).n > i) { i = i + 1; }",
                       "let ks = [make(log)]; if (ks[0].value() != 3) return 10;"})
        EXPECT_EQ(run_llvm(types + "    { " + use + " }\n    return rest(log);\n}\n"), 0) << use;
}
