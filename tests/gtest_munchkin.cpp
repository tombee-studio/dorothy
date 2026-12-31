/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <cstdio>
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

static std::string get_sdl2_flags() {
  FILE *fp = popen("sdl2-config --libs 2>/dev/null", "r");
  if (fp) {
    char buf[512];
    if (fgets(buf, sizeof(buf), fp)) {
      std::string s(buf);
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
        s.pop_back();
      }
      pclose(fp);
      if (!s.empty()) {
        return " " + s;
      }
    } else {
      pclose(fp);
    }
  }
  return " -lSDL2";
}

static int run_munchkin_dorothy(const std::string &body_source) {
  std::string full_source =
      "import \"frameworks/munchkin/munchkin.dorothy\";\n" + body_source;

  Lexer lexer;
  SnippetParser parser;
  auto tokens = lexer.lex(full_source);
  auto program = parser.parse(tokens);

  char tmp_ll[] = "/tmp/dorothy_test_munchkin_XXXXXX.ll";
  char tmp_bin[] = "/tmp/dorothy_test_munchkin_bin_XXXXXX";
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
                    " " + std::string(tmp_ll) + get_sdl2_flags() + " >" +
                    err_file + " 2>&1";
  int compile_res = system(cmd.c_str());
  if (compile_res != 0) {
    std::ifstream efs(err_file);
    std::string err_str((std::istreambuf_iterator<char>(efs)),
                        std::istreambuf_iterator<char>());
    remove(tmp_ll);
    remove(tmp_bin);
    remove(err_file.c_str());
    throw std::runtime_error("clang compilation failed:\n" + err_str);
  }
  remove(err_file.c_str());

  int exec_res = system(tmp_bin);
  int exit_code = WEXITSTATUS(exec_res);

  remove(tmp_ll);
  remove(tmp_bin);
  return exit_code;
}

// 1. Declarative UI layout calculation, reactive binding & button click event
TEST(MunchkinTest, UILayoutAndReactiveBinding) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    rt.load("example/tutorial.mck");
    rt.stepFrame(0.016);

    // UI should be shown on start
    if (rt.isUIShown("tutorial_hud") != 1) { return 1; }

    // Verify panel -> vstack -> children coordinate layout calculation
    var panelNode: MunchkinUINodeDef? = rt.findUINode("tutorial_hud", "dialog_box");
    var badgeNode: MunchkinUINodeDef? = rt.findUINode("tutorial_hud", "step_badge");
    var msgNode: MunchkinUINodeDef? = rt.findUINode("tutorial_hud", "message_label");
    var nextBtn: MunchkinUINodeDef? = rt.findUINode("tutorial_hud", "next_btn");
    var skipBtn: MunchkinUINodeDef? = rt.findUINode("tutorial_hud", "skip_btn");

    if (panelNode == null) { return 2; }
    if (badgeNode == null) { return 3; }
    if (msgNode == null) { return 4; }
    if (nextBtn == null) { return 5; }
    if (skipBtn == null) { return 6; }

    // panel pos = [140, 420], padding = 16 -> vstack starts at (156, 436)
    if (badgeNode != null) {
        var bx: int = badgeNode.x;
        var by: int = badgeNode.y;
        if (bx != 156) { return 7; }
        if (by != 436) { return 8; }
        if (mck_str_eq(badgeNode.text, "STEP 1 / 3") != 1) { return 9; }
    }

    // step_badge height = 22, vstack spacing = 10 -> message_label y = 436 + 22 + 10 = 468
    if (msgNode != null) {
        var my: int = msgNode.y;
        if (my != 468) { return 10; }
    }

    // hstack action_row: next_btn width = 120, spacing = 12 -> skip_btn x = 156 + 120 + 12 = 288
    if (skipBtn != null) {
        var sx: int = skipBtn.x;
        if (sx != 288) { return 11; }
    }

    // Reactive visibility: next_btn is visible in step 1
    if (nextBtn != null) {
        if (nextBtn.visible != 1) { return 12; }
    }

    // Click next_btn -> triggers `on click { emit("tutorial_next_clicked"); }`
    if (rt.clickUIButton("tutorial_hud", "next_btn") != 1) { return 13; }
    rt.stepFrame(0.016);

    // Now tutorial should advance to STEP 2 and next_btn.visible becomes 0
    if (badgeNode != null) {
        if (mck_str_eq(badgeNode.text, "STEP 2 / 3") != 1) { return 14; }
    }
    if (nextBtn != null) {
        if (nextBtn.visible != 0) { return 15; }
    }

    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 2. Scenario progression: @wait_event, @wait_until, @wait, @tween, @stop_timeline
TEST(MunchkinTest, ScenarioEventsAndCoroutines) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    rt.load("example/tutorial.mck");
    rt.stepFrame(0.016);

    // Step 1 -> click next button to enter Step 2
    rt.clickUIButton("tutorial_hud", "next_btn");
    rt.stepFrame(0.016);

    var stepVal: MunchkinValue = rt.getPathValue("tutorial.step", null);
    if (stepVal.asInt() != 2) { return 1; }

    // Step 2 waits until player.Transform.x >= 500.0
    // Hold "Right" key (speed = 250 px/s) for 8 frames of 0.2s (= 1.6s -> +400px -> x = 500)
    rt.setKeyDown("Right", 1);
    var f: int = 0;
    while (f < 8) {
        rt.stepFrame(0.2);
        f = f + 1;
    }
    rt.setKeyDown("Right", 0);

    var px: MunchkinValue = rt.getPathValue("player.Transform.x", null);
    if (px.asInt() < 500) { return 2; }

    // Pass the @wait 0.5 after movement completion
    rt.stepFrame(0.3);
    rt.stepFrame(0.3);

    // Now in Step 3, tweening target_orb.Transform.x from 680.0 to 520.0 over 0.4s
    var stepVal3: MunchkinValue = rt.getPathValue("tutorial.step", null);
    if (stepVal3.asInt() != 3) { return 3; }

    rt.stepFrame(0.2);
    var orbMidX: MunchkinValue = rt.getPathValue("target_orb.Transform.x", null);
    if (orbMidX.asInt() >= 680) { return 4; }
    if (orbMidX.asInt() <= 520) { return 5; }

    rt.stepFrame(0.25);
    var orbEndX: MunchkinValue = rt.getPathValue("target_orb.Transform.x", null);
    if (orbEndX.asInt() != 520) { return 6; }

    // Highlight frame should now be visible at target_orb's position - 16
    var hlX: MunchkinValue = rt.getPathValue("ui.tutorial_hud.highlight_frame.x", null);
    if (hlX.asInt() != 504) { return 7; }

    // Emit "target_inspected" to finish Step 3
    rt.emit("target_inspected");
    rt.stepFrame(0.1);
    rt.stepFrame(0.6);

    var doneVal: MunchkinValue = rt.getPathValue("tutorial.completed", null);
    if (doneVal.asBool() != 1) { return 8; }
    if (rt.isUIShown("tutorial_hud") != 0) { return 9; }

    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 3. Arithmetic manipulation of Glinda ECS Entities, Components, Scenarios & UI
TEST(MunchkinTest, ObjectArithmeticManipulation) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    var script: string = "entity hero { component Transform { x: 10.0 y: 20.0 } component RectRenderer { w: 30 h: 40 color: [10, 20, 30, 255] } var hp: int = 100; } scenario stage { var score: int = 50; on start { hero.Transform.x += 15.0; hero.Transform.y -= 5.0; hero.Transform.x *= 2.0; hero.RectRenderer.w += 10; hero.hp /= 4; stage.score = (stage.score + 25) * 2; } }";
    rt.loadSource(script);
    rt.stepFrame(0.016);

    // hero.Transform.x = (10 + 15) * 2 = 50
    var hx: MunchkinValue = rt.getPathValue("hero.Transform.x", null);
    if (hx.asInt() != 50) { return 1; }

    // hero.Transform.y = 20 - 5 = 15
    var hy: MunchkinValue = rt.getPathValue("hero.Transform.y", null);
    if (hy.asInt() != 15) { return 2; }

    // hero.RectRenderer.w = 30 + 10 = 40
    var hw: MunchkinValue = rt.getPathValue("hero.RectRenderer.w", null);
    if (hw.asInt() != 40) { return 3; }

    // hero.hp = 100 / 4 = 25
    var hhp: MunchkinValue = rt.getPathValue("hero.hp", null);
    if (hhp.asInt() != 25) { return 4; }

    // stage.score = (50 + 25) * 2 = 150
    var sc: MunchkinValue = rt.getPathValue("stage.score", null);
    if (sc.asInt() != 150) { return 5; }

    // Verify underlying Glinda Entity in Scene was updated directly
    var heroInst: MunchkinInstance? = rt.findInstance("hero");
    if (heroInst == null) { return 6; }
    if (heroInst != null) {
        var ent: Entity? = heroInst.entity;
        if (ent == null) { return 7; }
        if (ent != null) {
            var tName: string = "Transform";
            var tc: TransformComponent? = ent.getComponent(tName) as TransformComponent;
            if (tc == null) { return 8; }
            if (tc != null) {
                var tx: int = tc.x;
                var ty: int = tc.y;
                if (tx != 50) { return 9; }
                if (ty != 15) { return 10; }
            }
        }
    }

    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 4. External Command & Function registration from Glinda outside language spec
TEST(MunchkinTest, ExternalCommandAndFunctionRegistration) {
  std::string src = R"(
class CustomShakeCmd {
    var shakeIntensity: int;
    var ticks: int;

    constructor() {
        this.shakeIntensity = 0;
        this.ticks = 0;
    }
}

impl MunchkinCommand for CustomShakeCmd {
    func onStart(ctx: CommandContext) -> int {
        this.shakeIntensity = ctx.argInt(0);
        ctx.startTimer(ctx.argFloat(1));
        this.ticks = 0;
        return 1; // yield across frames
    }

    func onUpdate(ctx: CommandContext, dt: double) -> int {
        this.ticks = this.ticks + 1;
        if (ctx.stepTimer(dt) == 1) {
            ctx.complete();
            return 0;
        }
        return 1;
    }
}

class CustomTripleFn {
    constructor() {}
}

impl MunchkinFunction for CustomTripleFn {
    func call(args: Array<MunchkinValue>, caller: MunchkinInstance?) -> MunchkinValue {
        var out: MunchkinValue = MunchkinValue();
        if (args.length > 0) {
            var v: MunchkinValue = args[0];
            out.setInt(v.asInt() * 3);
        }
        return out;
    }
}

func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    var shakeCmd: CustomShakeCmd = CustomShakeCmd();
    var tripleFn: CustomTripleFn = CustomTripleFn();
    rt.registerCommand("shake_camera", shakeCmd);
    rt.registerFunction("triple_bonus", tripleFn);

    var script: string = "scenario boss_intro { var bonus: int = 0; var finished: int = 0; on start { boss_intro.bonus = triple_bonus(14); @shake_camera 12, 0.3; boss_intro.finished = 1; } }";
    rt.loadSource(script);

    // Frame 1: onStart runs triple_bonus(14) = 42, then yields on @shake_camera
    rt.stepFrame(0.1);
    var bVal: MunchkinValue = rt.getPathValue("boss_intro.bonus", null);
    if (bVal.asInt() != 42) { return 1; }
    if (shakeCmd.shakeIntensity != 12) { return 2; }

    var fin1: MunchkinValue = rt.getPathValue("boss_intro.finished", null);
    if (fin1.asInt() != 0) { return 3; }

    // Frame 2: elapsed = 0.15 < 0.3 -> still yielding
    rt.stepFrame(0.15);
    var fin2: MunchkinValue = rt.getPathValue("boss_intro.finished", null);
    if (fin2.asInt() != 0) { return 4; }

    // Frame 3: elapsed = 0.35 >= 0.3 -> completes and sets finished = 1
    rt.stepFrame(0.2);
    var fin3: MunchkinValue = rt.getPathValue("boss_intro.finished", null);
    if (fin3.asInt() != 1) { return 5; }
    if (shakeCmd.ticks != 2) { return 6; }

    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 5. Full 2D Game in Munchkin: Breakout (prefab @spawn, collision, @destroy, when count_tag == 0)
TEST(MunchkinTest, FullGameInMunchkinBreakout) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    if (rt.load("example/breakout.mck") != 1) { return 1; }
    rt.stepFrame(0.016);

    // 2 rows x 3 cols = 6 bricks spawned
    if (rt.countTag("brick") != 6) { return 2; }

    // Test paddle movement with input
    var padX0: MunchkinValue = rt.getPathValue("paddle.Transform.x", null);
    rt.setKeyDown("Right", 1);
    rt.stepFrame(0.1);
    rt.setKeyDown("Right", 0);
    var padX1: MunchkinValue = rt.getPathValue("paddle.Transform.x", null);
    if (padX1.asInt() <= padX0.asInt()) { return 3; }

    // Move ball onto each spawned brick to trigger collision, score += 100, and @destroy
    var idx: int = 1;
    while (idx <= 6) {
        var bName: string = "brick_" + mck_int_to_str(idx);
        var bx: MunchkinValue = rt.getPathValue(bName + ".Transform.x", null);
        var by: MunchkinValue = rt.getPathValue(bName + ".Transform.y", null);
        rt.setPathValue("ball.Transform.x", null, bx);
        rt.setPathValue("ball.Transform.y", null, by);
        rt.stepFrame(0.001);
        idx = idx + 1;
    }

    // All 6 bricks should now be destroyed
    if (rt.countTag("brick") != 0) { return 4; }

    // Step one more frame so `when (count_tag("brick") == 0 && game.playing)` triggers
    rt.stepFrame(0.016);

    var scoreVal: MunchkinValue = rt.getPathValue("game.score", null);
    if (scoreVal.asInt() != 600) { return 5; }

    var clearedVal: MunchkinValue = rt.getPathValue("game.cleared", null);
    if (clearedVal.asBool() != 1) { return 6; }

    var statusNode: MunchkinUINodeDef? = rt.findUINode("game_hud", "state_label");
    if (statusNode == null) { return 7; }
    if (statusNode != null) {
        if (mck_str_eq(statusNode.text, "STAGE CLEAR!") != 1) { return 8; }
    }

    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 6. Binary Compilation (.mck -> .mckb) and Fast Binary Loading
TEST(MunchkinTest, BinaryCompileAndFastLoad) {
  std::string src = R"(
func main() -> int {
    var scene1: Scene = Scene();
    var compilerRt: MunchkinRuntime = MunchkinRuntime(scene1);
    var binPath: string = "/tmp/dorothy_tutorial_test.mckb";

    if (compilerRt.compileToFile("example/tutorial.mck", binPath) != 1) {
        return 1;
    }

    // Load compiled .mckb binary into a fresh MunchkinRuntime via `load()`
    var scene2: Scene = Scene();
    var runtimeBin: MunchkinRuntime = MunchkinRuntime(scene2);
    registerGlindaStandardPack(runtimeBin);

    if (runtimeBin.load(binPath) != 1) {
        return 2;
    }

    runtimeBin.stepFrame(0.016);
    if (runtimeBin.isUIShown("tutorial_hud") != 1) { return 3; }

    var badge: MunchkinUINodeDef? = runtimeBin.findUINode("tutorial_hud", "step_badge");
    if (badge == null) { return 4; }
    if (badge != null) {
        if (mck_str_eq(badge.text, "STEP 1 / 3") != 1) { return 5; }
    }

    // Test skip_btn in binary-loaded runtime
    if (runtimeBin.clickUIButton("tutorial_hud", "skip_btn") != 1) { return 6; }
    runtimeBin.stepFrame(0.016);

    var completedVal: MunchkinValue = runtimeBin.getPathValue("tutorial.completed", null);
    if (completedVal.asBool() != 1) { return 7; }
    if (runtimeBin.isUIShown("tutorial_hud") != 0) { return 8; }

    remove(binPath);
    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// Writes a Munchkin script to a temporary .mck file and returns its path.
static std::string write_temp_mck(const std::string &script) {
  char tmp[] = "/tmp/dorothy_test_script_XXXXXX.mck";
  int fd = mkstemps(tmp, 4);
  if (fd >= 0)
    close(fd);
  std::ofstream ofs(tmp);
  ofs << script;
  return tmp;
}

// 7. Finished fibers are dropped instead of piling up in rt.fibers (#109)
TEST(MunchkinTest, FinishedFibersAreRemoved) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    var script: string = "scenario game { var t: int = 0; var done: int = 0; on tick(n) { game.t += 1; } on update(dt) { emit(\"tick\"); } on start { @wait 0.5; game.done = 1; } }";
    rt.loadSource(script);

    // Frame 1: only the `on start` fiber waiting on @wait is still alive.
    rt.stepFrame(0.1);
    if (rt.fiberCount() != 1) { return 1; }

    var f: int = 0;
    while (f < 200) {
        rt.stepFrame(0.1);
        f = f + 1;
    }
    var t: MunchkinValue = rt.getPathValue("game.t", null);
    if (t.asInt() != 201) { return 2; }
    var done: MunchkinValue = rt.getPathValue("game.done", null);
    if (done.asInt() != 1) { return 3; }
    if (rt.fiberCount() != 0) { return 4; }

    // Events emitted by the host outside stepFrame are cleaned up too.
    rt.emit("tick");
    rt.emit("tick");
    if (rt.fiberCount() != 0) { return 5; }
    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 8. Path lookups reuse the cached split instead of allocating per call (#110)
TEST(MunchkinTest, PathSplitIsCached) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);

    var script: string = "entity hero { component Transform { x: 3.0 y: 4.0 } var hp: int = 7; } scenario game { var x: int = 5; when (game.x > 100) { game.x = 0; } }";
    rt.loadSource(script);
    rt.stepFrame(0.016);
    var before: int = rt.pathKeys.length;

    var i: int = 0;
    var sum: int = 0;
    while (i < 500) {
        var gx: MunchkinValue = rt.getPathValue("game.x", null);
        var hx: MunchkinValue = rt.getPathValue("hero.Transform.x", null);
        sum = sum + gx.asInt() + hx.asInt();
        rt.setPathValue("hero.hp", null, gx);
        rt.stepFrame(0.016);
        i = i + 1;
    }
    if (sum != 4000) { return 1; }
    // Three distinct host paths -> at most three new cache entries.
    if (rt.pathKeys.length - before > 3) { return 2; }

    var hp: MunchkinValue = rt.getPathValue("hero.hp", null);
    if (hp.asInt() != 5) { return 3; }

    // Direct instance-variable API (no path parsing)
    var v: MunchkinValue = rt.getInstanceVar("game", "x");
    if (v.asInt() != 5) { return 4; }
    var nv: MunchkinValue = MunchkinValue();
    nv.setInt(42);
    if (rt.setInstanceVar("game", "x", nv) != 1) { return 5; }
    var gx2: MunchkinValue = rt.getPathValue("game.x", null);
    if (gx2.asInt() != 42) { return 6; }
    if (rt.setInstanceVar("nobody", "x", nv) != 0) { return 7; }
    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}

// 9. String literal escape sequences (#111)
TEST(MunchkinTest, StringLiteralEscapes) {
  std::string path = write_temp_mck(R"(scenario game {
    var s: string = "a\"b\\c\nd\te";
    var q: string = "say \"hi\"";
    var odd: string = "\q";
    var after: int = 1;
}
)");
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);
    if (rt.load(")" + path + R"(") != 1) { return 1; }

    var s: MunchkinValue = rt.getPathValue("game.s", null);
    var str: string = s.asString();
    if (mck_str_len(str) != 9) { return 2; }
    if (mck_char_at(str, 0) != 97) { return 3; }
    if (mck_char_at(str, 1) != 34) { return 4; }
    if (mck_char_at(str, 3) != 92) { return 5; }
    if (mck_char_at(str, 5) != 10) { return 6; }
    if (mck_char_at(str, 7) != 9) { return 7; }
    if (mck_char_at(str, 8) != 101) { return 8; }

    var q: MunchkinValue = rt.getPathValue("game.q", null);
    var qs: string = q.asString();
    if (mck_str_len(qs) != 8) { return 9; }
    if (mck_char_at(qs, 4) != 34) { return 10; }
    if (mck_char_at(qs, 7) != 34) { return 11; }

    // Unknown escapes are kept verbatim
    var odd: MunchkinValue = rt.getPathValue("game.odd", null);
    var os: string = odd.asString();
    if (mck_str_len(os) != 2) { return 12; }
    if (mck_char_at(os, 0) != 92) { return 13; }

    // Tokens after the escaped quotes are still parsed
    var after: MunchkinValue = rt.getPathValue("game.after", null);
    if (after.asInt() != 1) { return 14; }

    // Escaped strings survive a .mckb round trip
    var binPath: string = "/tmp/dorothy_escape_test.mckb";
    if (rt.saveBinary(binPath) != 1) { return 15; }
    var scene2: Scene = Scene();
    var rt2: MunchkinRuntime = MunchkinRuntime(scene2);
    if (rt2.load(binPath) != 1) { return 16; }
    var q2: MunchkinValue = rt2.getPathValue("game.q", null);
    if (mck_str_eq(q2.asString(), qs) != 1) { return 17; }
    remove(binPath);
    return 0;
}
)";
  int rc = run_munchkin_dorothy(src);
  remove(path.c_str());
  EXPECT_EQ(rc, 0);
}

// 10. Undefined names warn (with file and line) and evaluate to empty (#112)
TEST(MunchkinTest, UndefinedNamesWarn) {
  std::string path = write_temp_mck(R"(scenario game {
    var state: string = "play";
    var r1: int = 0;
    var r2: int = 0;
    var r3: int = 0;
    on start {
        if (game.stat == "play") { game.r1 = 1; }
        if (stat == "stat") { game.r2 = 1; }
        game.r3 = nope(1);
        @show_ui some_hud;
    }
}
)");
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);
    var p: string = ")" + path + R"(";
    if (rt.load(p) != 1) { return 1; }

    // Compile-time: the two bad references
    if (rt.warningCount() != 2) { return 2; }
    var w0: string = "[munchkin] warning: " + p + ":7: undefined variable 'stat' in 'game.stat'";
    var w1: string = "[munchkin] warning: " + p + ":8: undefined name 'stat'";
    if (mck_str_eq(rt.warnings[0], w0) != 1) { return 3; }
    if (mck_str_eq(rt.warnings[1], w1) != 1) { return 4; }

    rt.stepFrame(0.016);
    rt.stepFrame(0.016);

    // Undefined names no longer evaluate to their own text
    var r1: MunchkinValue = rt.getPathValue("game.r1", null);
    if (r1.asInt() != 0) { return 5; }
    var r2: MunchkinValue = rt.getPathValue("game.r2", null);
    if (r2.asInt() != 0) { return 6; }

    // Runtime: unknown function reported once; the already-reported
    // references and the bare command argument are not reported again.
    if (rt.warningCount() != 3) { return 7; }
    var w2: string = "[munchkin] warning: " + p + ":9: unknown function 'nope'";
    if (mck_str_eq(rt.warnings[2], w2) != 1) { return 8; }

    // Host reads of undefined single names are empty too
    var miss: MunchkinValue = rt.getPathValue("stat", null);
    if (miss.kind != 0) { return 9; }
    return 0;
}
)";
  int rc = run_munchkin_dorothy(src);
  remove(path.c_str());
  EXPECT_EQ(rc, 0);
}

// 11. The bundled examples reference only defined names
TEST(MunchkinTest, ExamplesHaveNoWarnings) {
  std::string src = R"(
func main() -> int {
    var scene: Scene = Scene();
    var rt: MunchkinRuntime = MunchkinRuntime(scene);
    registerGlindaStandardPack(rt);
    if (rt.load("example/tutorial.mck") != 1) { return 1; }
    rt.stepFrame(0.016);
    rt.clickUIButton("tutorial_hud", "next_btn");
    rt.stepFrame(0.016);
    if (rt.warningCount() != 0) { return 2; }

    var scene2: Scene = Scene();
    var rt2: MunchkinRuntime = MunchkinRuntime(scene2);
    registerGlindaStandardPack(rt2);
    if (rt2.load("example/breakout.mck") != 1) { return 3; }
    var f: int = 0;
    while (f < 30) {
        rt2.stepFrame(0.016);
        f = f + 1;
    }
    if (rt2.warningCount() != 0) { return 4; }
    return 0;
}
)";
  EXPECT_EQ(run_munchkin_dorothy(src), 0);
}
