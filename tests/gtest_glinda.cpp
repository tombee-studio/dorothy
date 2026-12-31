/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#include "../include/ast.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

static int run_llvm(const std::string &source) {
  Lexer lexer;
  SnippetParser parser;
  auto tokens = lexer.lex(source);
  auto program = parser.parse(tokens);

  char tmp_ll[] = "/tmp/dorothy_test_glinda_XXXXXX.ll";
  char tmp_bin[] = "/tmp/dorothy_test_glinda_bin_XXXXXX";
  int fd_ll = mkstemps(tmp_ll, 3);
  int fd_bin = mkstemp(tmp_bin);
  if (fd_ll >= 0)
    close(fd_ll);
  if (fd_bin >= 0)
    close(fd_bin);

  std::ofstream ofs(tmp_ll);
  LLVMGenCtx ctx(ofs);
  for (auto func : program) {
    if (!func->isImport())
      ctx.defined_funcs.insert(func->getName());
  }
  for (auto func : program) {
    func->llvm_pre_register(ctx);
  }
  for (auto func : program) {
    func->llvm_emit(ctx);
  }
  ofs.close();

  std::string err_file = std::string(tmp_bin) + ".err";
  std::string cmd = "clang -Wno-override-module -o " + std::string(tmp_bin) +
                    " " + std::string(tmp_ll) + " >" + err_file + " 2>&1";
  int compile_res = system(cmd.c_str());
  if (compile_res != 0) {
    std::ifstream efs(err_file);
    std::string err_str((std::istreambuf_iterator<char>(efs)),
                        std::istreambuf_iterator<char>());
    std::ifstream lfs(tmp_ll);
    std::string ll_str((std::istreambuf_iterator<char>(lfs)),
                       std::istreambuf_iterator<char>());
    remove(tmp_ll);
    remove(tmp_bin);
    remove(err_file.c_str());
    throw std::runtime_error("clang compilation failed:\n" + err_str +
                             "\nGenerated LLVM IR:\n" + ll_str);
  }
  remove(err_file.c_str());

  int exec_res = system(tmp_bin);
  int exit_code = WEXITSTATUS(exec_res);

  remove(tmp_ll);
  remove(tmp_bin);
  return exit_code;
}

TEST(GlindaTest, KeyboardPointerReadsSingleBytes) {
  std::ifstream input("frameworks/glinda/glinda.dorothy");
  ASSERT_TRUE(input.is_open());
  std::string framework((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
  auto start = framework.find("func glinda_key_down(");
  auto end = framework.find("\n}\n", start);
  ASSERT_NE(start, std::string::npos);
  ASSERT_NE(end, std::string::npos);
  auto helper = framework.substr(start, end + 3 - start);
  EXPECT_EQ(run_llvm("import \"string.h\";\n" + helper + R"(
    func main() -> int {
      var keys: char[512];
      keys[4] = 1;
      keys[5] = 0;
      keys[511] = 1;
      var state: pointer = &keys[0];
      if (glinda_key_down(pointer.null, 4) != 0) { return 1; }
      if (glinda_key_down(state, 4) != 1) { return 2; }
      if (glinda_key_down(state, 5) != 0) { return 3; }
      if (glinda_key_down(state, 511) != 1) { return 4; }
      if (glinda_key_down(state, 512) != 0) { return 5; }
      if (glinda_key_down(state, 0 - 1) != 0) { return 6; }
      return 0;
    }
  )"), 0);
}

// The core of Glinda without SDL: what an entity is made of, in the same form
// as frameworks/glinda/glinda.dorothy.
static const char *kCore = R"(
import "string.h";
trait Component {
    func getName() -> string;
    func init(owner: Entity) {}
    func update(owner: Entity) {}
    func render(owner: Entity, ren: pointer) {}
}
class Entity {
    var active: int;
    var components: Array<any Component>;
    var next: Entity?;
    constructor() {
        this.active = 1;
        this.components = [];
        this.next = null;
    }
}
impl Entity {
    func addComponent(c: any Component) {
        c.init(this);
        this.components.push(c);
    }
    func getComponent(name: string) -> any Component? {
        var i: int = 0;
        while (i < this.components.length) {
            let c: any Component = this.components[i];
            if (c.getName() == name) { return c; }
            i = i + 1;
        }
        return null;
    }
    func update() {
        var i: int = 0;
        while (i < this.components.length) {
            let c: any Component = this.components[i];
            c.update(this);
            i = i + 1;
        }
    }
    func render(ren: pointer) {
        var i: int = 0;
        while (i < this.components.length) {
            let c: any Component = this.components[i];
            c.render(this, ren);
            i = i + 1;
        }
    }
}
)";

// 1. Componentの基本ライフサイクル（init, update, render）の動作検証
TEST(GlindaTest, ComponentLifecycle) {
  std::string src = std::string(kCore) + R"(
class MockComponent {
    var initCount: int;
    var updateCount: int;
    var renderCount: int;
    constructor() {
        this.initCount = 0;
        this.updateCount = 0;
        this.renderCount = 0;
    }
}
impl Component for MockComponent {
    func getName() -> string {
        return "Mock";
    }
    func init(owner: Entity) {
        this.initCount = this.initCount + 1;
    }
    func update(owner: Entity) {
        this.updateCount = this.updateCount + 1;
    }
    func render(owner: Entity, ren: pointer) {
        this.renderCount = this.renderCount + 1;
    }
}
func main() -> int {
    var e: Entity = Entity();
    var m: MockComponent = MockComponent();
    e.addComponent(m);
    e.update();
    e.update();
    e.render(pointer.null);
    // initCount=1, updateCount=2, renderCount=1 -> 1*100 + 2*10 + 1 = 121
    return m.initCount * 100 + m.updateCount * 10 + m.renderCount;
}
)";
  EXPECT_EQ(run_llvm(src), 121);
}

// 2. getComponent によるコンポーネント取得と操作
TEST(GlindaTest, GetComponentByName) {
  std::string src = std::string(kCore) + R"(
class PositionComponent {
    var x: int;
    var y: int;
    constructor(x: int, y: int) {
        this.x = x;
        this.y = y;
    }
}
impl Component for PositionComponent {
    func getName() -> string {
        return "Position";
    }
}
class HealthComponent {
    var hp: int;
    constructor(hp: int) {
        this.hp = hp;
    }
}
impl Component for HealthComponent {
    func getName() -> string {
        return "Health";
    }
}
func main() -> int {
    var e: Entity = Entity();
    var pos: PositionComponent = PositionComponent(100, 200);
    var hp: HealthComponent = HealthComponent(50);
    e.addComponent(pos);
    e.addComponent(hp);
    var posName = "Position";
    var hpName = "Health";
    var foundPos: PositionComponent? = e.getComponent(posName) as PositionComponent;
    var foundHp: HealthComponent? = e.getComponent(hpName) as HealthComponent;
    if(foundPos == null) { return 0; }
    if(foundHp == null) { return 0; }
    return foundPos.x + foundHp.hp; // 100 + 50 = 150
}
)";
  EXPECT_EQ(run_llvm(src), 150);
}

// 3. Component内から owner.getComponent 経由で他Componentを連携操作
TEST(GlindaTest, InterComponentAccessViaEntity) {
  std::string src = std::string(kCore) + R"(
class TransformComponent {
    var x: int;
    var y: int;
    constructor(x: int, y: int) {
        this.x = x;
        this.y = y;
    }
}
impl Component for TransformComponent {
    func getName() -> string {
        return "Transform";
    }
}
class MovementComponent {
    var speedX: int;
    var speedY: int;
    constructor(sx: int, sy: int) {
        this.speedX = sx;
        this.speedY = sy;
    }
}
impl Component for MovementComponent {
    func getName() -> string {
        return "Movement";
    }
    func update(owner: Entity) {
        var tName = "Transform";
        var t: TransformComponent? = owner.getComponent(tName) as TransformComponent;
        if (t != null) {
            t.x = t.x + this.speedX;
            t.y = t.y + this.speedY;
        }
    }
}
func main() -> int {
    var e: Entity = Entity();
    var trans: TransformComponent = TransformComponent(10, 20);
    var move: MovementComponent = MovementComponent(3, 7);
    e.addComponent(trans);
    e.addComponent(move);
    e.update();
    e.update();
    // x = 10 + 3*2 = 16, y = 20 + 7*2 = 34 -> 16 + 34 = 50
    return trans.x + trans.y;
}
)";
  EXPECT_EQ(run_llvm(src), 50);
}

// 4. Scene による複数 Entity の一括管理
TEST(GlindaTest, SceneEntityBatchExecution) {
  std::string src = std::string(kCore) + R"(
class CounterComponent {
    var val: int;
    constructor(v: int) {
        this.val = v;
    }
}
impl Component for CounterComponent {
    func getName() -> string {
        return "Counter";
    }
    func update(owner: Entity) {
        this.val = this.val + 1;
    }
}
class Scene {
    var firstEntity: Entity?;
    constructor() {
        this.firstEntity = null;
    }
}
impl Scene {
    func addEntity(e: Entity) {
        if (this.firstEntity == null) {
            this.firstEntity = e;
        } else {
            var curr: Entity = this.firstEntity;
            while (curr.next != null) {
                curr = curr.next;
            }
            curr.next = e;
        }
    }
    func update() {
        var curr: Entity? = this.firstEntity;
        while (curr != null) {
            curr.update();
            curr = curr.next;
        }
    }
    func render(ren: pointer) {}
}
func main() -> int {
    var scene: Scene = Scene();
    var e1: Entity = Entity();
    var c1: CounterComponent = CounterComponent(10);
    e1.addComponent(c1);
    var e2: Entity = Entity();
    var c2: CounterComponent = CounterComponent(20);
    e2.addComponent(c2);
    scene.addEntity(e1);
    scene.addEntity(e2);
    scene.update();
    scene.update();
    scene.update();
    // c1 = 10 + 3 = 13, c2 = 20 + 3 = 23 -> 13 + 23 = 36
    return c1.val + c2.val;
}
)";
  EXPECT_EQ(run_llvm(src), 36);
}

// 5. Nested Member Access (this.obj.field)
TEST(GlindaTest, NestedMemberAccess) {
  std::string src =
      "class Data {\n"
      "    var value: int;\n"
      "    constructor(v: int) {\n"
      "        this.value = v;\n"
      "    }\n"
      "}\n"
      "class Container {\n"
      "    var data: Data;\n"
      "    constructor(d: Data) {\n"
      "        this.data = d;\n"
      "    }\n"
      "}\n"
      "impl Container {\n"
      "    func getValue() -> int {\n"
      "        return this.data.value;\n"
      "    }\n"
      "    func addValue(extra: int) {\n"
      "        this.data.value = this.data.value + extra;\n"
      "    }\n"
      "}\n"
      "func main() -> int {\n"
      "    var d: Data = Data(42);\n"
      "    var c: Container = Container(d);\n"
      "    var v1: int = c.getValue();\n"
      "    c.addValue(8);\n"
      "    return v1 + c.data.value; // 42 + 50 = 92\n"
      "}\n";
  EXPECT_EQ(run_llvm(src), 92);
}

