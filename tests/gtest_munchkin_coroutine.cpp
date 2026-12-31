/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Coroutine features of the Munchkin runtime: scripted commands, drift-free
// waits, event delivery, focus and script switching.
#include <gtest/gtest.h>

#include <fstream>
#include <string>

#include "dorothy_runner.hpp"

static int run_script(const std::string &script, const std::string &body) {
  std::string escaped;
  for (char c : script) {
    if (c == '"' || c == '\\')
      escaped += '\\';
    if (c == '\n')
      escaped += ' ';
    else
      escaped += c;
  }
  return run_dorothy("import \"frameworks/munchkin/munchkin.dorothy\";\n"
                     "func num(rt: MunchkinRuntime, path: string) -> int {\n"
                     "    let v: MunchkinValue = rt.getPathValue(path, null);\n"
                     "    return v.asInt();\n"
                     "}\n"
                     "func main() -> int {\n"
                     "    var rt: MunchkinRuntime = MunchkinRuntime(Scene());\n"
                     "    registerGlindaStandardPack(rt);\n"
                     "    rt.loadSource(\"" +
                     escaped + "\");\n    var i: int = 0;\n" + body +
                     "\n    return 0;\n}\n");
}

TEST(MunchkinCoroutineTest, ScriptedCommandWaitsAndReadsArguments) {
  EXPECT_EQ(run_script(R"(
scenario lib {
    var said: string = "";
    var pause: float = 0.3;
    on command_say {
        said = arg_text(0);
        @wait arg_number(1, pause);
    }
    on command_twice { @say arg_text(0), 0.2; @say arg_text(0) + "!", 0.2; }
}
scenario main {
    var step: int = 0;
    var count: int = 0;
    on start {
        @say "a";
        step = 1;
        @twice "b";
        step = 2;
        @count_args 1, 2, 3;
    }
    on command_count_args { count = arg_count() * 10 + arg(1); }
})",
                       R"(
    rt.stepFrame(0.1);
    if (num(rt, "main.step") != 0) { return 1; }
    while (i < 3) { rt.stepFrame(0.1); i = i + 1; }
    if (num(rt, "main.step") != 1) { return 2; }
    let first: MunchkinValue = rt.getPathValue("lib.said", null);
    if (first.asString() != "b") { return 3; }
    i = 0;
    while (i < 5) { rt.stepFrame(0.1); i = i + 1; }
    let second: MunchkinValue = rt.getPathValue("lib.said", null);
    if (second.asString() != "b!") { return 4; }
    if (num(rt, "main.step") != 2) { return 5; }
    if (num(rt, "main.count") != 32) { return 6; }
    if (rt.fiberCount() != 0) { return 7; }
    if (rt.warningCount() != 0) { return 8; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, HostCommandWinsAndRecursionStops) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var ran: int = 0;
    var depth: int = 0;
    on command_wait { ran = 1; }
    on command_again { depth += 1; @again; }
    on start { @wait 0.1; @again; }
})",
                       R"(
    if (rt.warningCount() != 1) { return 1; }
    while (i < 5) { rt.stepFrame(0.1); i = i + 1; }
    if (num(rt, "main.ran") != 0) { return 2; }
    if (num(rt, "main.depth") < 10) { return 3; }
    if (num(rt, "main.depth") > 40) { return 4; }
    if (rt.warningCount() != 2) { return 5; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, HandlerVariablesBelongToOneCoroutine) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var total: int = 0;
    var next: int = 1;
    on tap {
        var mine: int = next;
        next = next * 10;
        @wait 0.2;
        total += mine;
    }
})",
                       R"(
    rt.stepFrame(0.1);
    rt.emit("tap");
    rt.stepFrame(0.1);
    rt.emit("tap");
    while (i < 6) { rt.stepFrame(0.1); i = i + 1; }
    return num(rt, "main.total") != 11;
)"),
            0);
}

// 10 waits of 0.25 s at 0.1 s per frame: 2.5 s, not 10 * 0.3 s.
TEST(MunchkinCoroutineTest, RepeatedWaitsDoNotDrift) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var ticks: int = 0;
    var short: int = 0;
    on start { while (true) { @pause; ticks += 1; } }
    on start { while (true) { @wait 0.01; short += 1; } }
    on command_pause { @wait 0.25; }
})",
                       R"(
    rt.stepFrame(0.0);
    while (i < 101) { rt.stepFrame(0.1); i = i + 1; }
    if (num(rt, "main.ticks") != 40) { return 1; }
    // A wait always takes at least one frame.
    if (num(rt, "main.short") != 101) { return 2; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, ConditionLoopsAdvanceOncePerFrame) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var open: int = 1;
    var direct: int = 0;
    var nested: int = 0;
    var both: int = 0;
    on start { while (true) { @wait_until open == 1; direct += 1; } }
    on start { while (true) { @ready; nested += 1; } }
    on start { @wait_until open == 1; @wait_until open == 1; both = 1; }
    on command_ready { @wait_until open == 1; }
})",
                       R"(
    rt.stepFrame(0.1);
    // Different waits in a row still pass in the same frame.
    if (num(rt, "main.both") != 1) { return 1; }
    while (i < 9) { rt.stepFrame(0.1); i = i + 1; }
    if (num(rt, "main.direct") != 10) { return 2; }
    if (num(rt, "main.nested") != 10) { return 3; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, EventsAreDeliveredOnceAndNotLost) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var events: int = 0;
    var signals: int = 0;
    var late: int = 0;
    var missed: int = 0;
    var got: int = 0;
    var counted: int = 0;
    on start { while (true) { @wait_event ring; events += 1; } }
    on start { while (true) { @wait_signal ring; signals += 1; } }
    on start { @wait 0.5; @wait_signal ring; late = 1; }
    on start { @wait 0.5; @wait_event ring; missed = 1; }
    on ring(value) { got = value; counted = event_count("ring"); }
})",
                       R"(
    rt.stepFrame(0.1);
    rt.stepFrame(0.1);
    let v: MunchkinValue = MunchkinValue();
    v.setInt(7);
    rt.emitWith("ring", v);
    while (i < 8) { rt.stepFrame(0.1); i = i + 1; }
    if (num(rt, "main.events") != 1) { return 1; }
    if (num(rt, "main.signals") != 1) { return 2; }
    if (num(rt, "main.late") != 1) { return 3; }
    if (num(rt, "main.missed") != 0) { return 4; }
    if (num(rt, "main.got") != 7) { return 5; }
    rt.emit("ring");
    rt.stepFrame(0.1);
    if (num(rt, "main.events") != 2) { return 6; }
    if (num(rt, "main.signals") != 2) { return 7; }
    if (num(rt, "main.missed") != 1) { return 8; }
    if (num(rt, "main.counted") != 2) { return 9; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, FocusAndPauseStopOtherFlows) {
  EXPECT_EQ(run_script(R"(
scenario world {
    var ticks: int = 0;
    var updates: int = 0;
    on start { while (true) { @wait 0.1; ticks += 1; } }
    on update(dt) { updates += 1; }
}
scenario dialog {
    var lines: int = 0;
    on start {
        @wait 0.3;
        @open;
        while (lines < 3) { @wait 0.1; lines += 1; }
        @unfocus;
    }
}
scenario commands { on command_open { @focus; } })",
                       R"(
    rt.stepFrame(0.0);
    while (i < 3) { rt.stepFrame(0.1); i = i + 1; }
    let before: int = num(rt, "world.ticks");
    let updates: int = num(rt, "world.updates");
    if (rt.focusOwner != "dialog") { return 1; }
    rt.stepFrame(0.1);
    rt.stepFrame(0.1);
    if (num(rt, "world.ticks") != before) { return 2; }
    if (num(rt, "world.updates") != updates) { return 3; }
    if (num(rt, "dialog.lines") != 2) { return 4; }
    rt.setPaused(1);
    rt.stepFrame(0.1);
    if (num(rt, "dialog.lines") != 2) { return 5; }
    rt.setPaused(0);
    rt.stepFrame(0.1);
    rt.stepFrame(0.1);
    if (num(rt, "world.ticks") <= before) { return 6; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, StopTimelineReachesScriptedCommands) {
  EXPECT_EQ(run_script(R"(
scenario lib { on command_talk { @wait 5; } }
scenario main {
    var after: int = 0;
    on start { @talk; after = 1; }
    on skip { @stop_timeline lib; }
})",
                       R"(
    rt.stepFrame(0.1);
    rt.stepFrame(0.1);
    if (num(rt, "main.after") != 0) { return 1; }
    rt.emit("skip");
    rt.stepFrame(0.1);
    if (num(rt, "main.after") != 1) { return 2; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, CommandsAndVariablesCrossRuntimes) {
  EXPECT_EQ(run_script(R"(
scenario player { var warmth: int = 5; var name: string = "a"; var extra: int = 1; }
scenario lib {
    var pause: float = 0.2;
    on command_warm { @wait pause; player.warmth += arg(0); }
})",
                       R"(
    var story: MunchkinRuntime = MunchkinRuntime(Scene());
    registerMunchkinCoroutinePack(story);
    story.importCommands(rt);
    story.loadSource("scenario player { var warmth: int = 0; var name: string = \"\"; } scenario main { var done: int = 0; on start { @warm 3; @wait_until player.warmth > 7; done = 1; } }");
    var from: MunchkinInstance? = rt.findInstance("player");
    if (from == null) { return 1; }
    if (story.syncInstance("player", from) != 2) { return 2; }
    if (story.syncInstance("player", from) != 0) { return 3; }
    while (i < 4) { story.stepFrame(0.1); i = i + 1; }
    if (num(rt, "player.warmth") != 8) { return 4; }
    if (num(story, "main.done") != 0) { return 5; }
    if (story.syncInstance("player", from) != 1) { return 6; }
    story.stepFrame(0.1);
    if (num(story, "main.done") != 1) { return 7; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, NextScriptReplacesProgramAndEntities) {
  std::string dir = ::testing::TempDir();
  std::ofstream(dir + "/mck_stage2.mck")
      << "scenario stage2 { var on_start: int = 0; on start { on_start = 1; } }";
  EXPECT_EQ(run_script(R"(
entity box { component Transform { x: 1.0 y: 2.0 } }
scenario main {
    var after: int = 0;
    var other: int = 0;
    on start { @wait 0.1; @next_script missing; after = 1; @next_script mck_stage2; after = 2; }
})",
                       "    rt.setScriptDir(\"" + dir + R"(/");
    if (rt.scene.firstEntity == null) { return 1; }
    rt.stepFrame(0.1);
    rt.stepFrame(0.1);
    // A script that cannot be read leaves the old one running.
    if (rt.warningCount() != 1) { return 2; }
    rt.stepFrame(0.1);
    if (rt.findInstance("stage2") == null) { return 3; }
    if (rt.findInstance("main") != null) { return 4; }
    if (rt.scene.firstEntity != null) { return 5; }
    rt.stepFrame(0.1);
    if (num(rt, "stage2.on_start") != 1) { return 6; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, CommandParametersAreTypedVariables) {
  EXPECT_EQ(run_script(R"(
scenario lib {
    var said: string = "";
    var sum: float = 0;
    var usual: float = 0.2;
    var resets: int = 0;
    var text: string = "outer";
    command say(text: string, seconds: number = usual, twice: float = seconds * 2) {
        said = text;
        @wait seconds;
        sum = seconds + twice;
        text = "changed";
    }
    command reset { resets += 1; }
    command again() { resets += 10; }
    command start() { resets += 100; }
    on command_old(what: string) { said = what + arg_text(0); }
}
scenario main {
    var step: int = 0;
    var command: int = 0;
    on start() {
        @say "a";
        step = 1;
        @say "b", 0.1, 5;
        step = 2;
        @reset; @again;
        @old "c";
        command = 3;
    }
})",
                       R"(
    rt.stepFrame(0.0);
    if (num(rt, "main.step") != 0) { return 1; }
    rt.stepFrame(0.2);
    if (num(rt, "main.step") != 1) { return 2; }
    let sum: MunchkinValue = rt.getPathValue("lib.sum", null);
    if ((sum.asNumber() < 0.59) + (sum.asNumber() > 0.61)) { return 3; }
    let outer: MunchkinValue = rt.getPathValue("lib.text", null);
    if (outer.asString() != "outer") { return 4; }
    rt.stepFrame(0.2);
    if (num(rt, "main.step") != 2) { return 5; }
    if (num(rt, "lib.sum") != 5) { return 6; }
    if (num(rt, "lib.resets") != 11) { return 7; }
    let said: MunchkinValue = rt.getPathValue("lib.said", null);
    if (said.asString() != "cc") { return 8; }
    if (num(rt, "main.command") != 3) { return 9; }
    // Events do not start commands.
    rt.emit("command_reset"); rt.emit("reset"); rt.emit("start");
    if (num(rt, "lib.resets") != 11) { return 10; }
    if (rt.warningCount() != 0) { return 11; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, CommandArgumentsAreCheckedWhenCalled) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var ran: int = 0;
    var text: string = "";
    var count: int = 0;
    var five: int = 5;
    command take(t: string, n: int) { ran += 1; text = t; count = n; }
    on few { @take "a"; }
    on many { @take "a", 1, 2; }
    on fine { @take "a", 2.0; }
    on wrong { @take five, 2.5; }
})",
                       R"(
    rt.emit("few");
    if (rt.warningCount() != 1) { return 1; }
    rt.emit("many");
    if (rt.warningCount() != 2) { return 2; }
    if (num(rt, "main.ran") != 0) { return 3; }
    rt.emit("fine");
    if (rt.warningCount() != 2) { return 4; }
    if (num(rt, "main.count") != 2) { return 5; }
    // One warning for each parameter, and the values are converted.
    rt.emit("wrong");
    rt.emit("wrong");
    if (rt.warningCount() != 4) { return 6; }
    if (num(rt, "main.ran") != 3) { return 7; }
    let text: MunchkinValue = rt.getPathValue("main.text", null);
    if (text.asString() != "5") { return 8; }
    if (num(rt, "main.count") != 2) { return 9; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, EventsCarrySeveralValues) {
  EXPECT_EQ(run_script(R"(
scenario main {
    var who: string = "";
    var total: int = 0;
    var short: int = 0;
    var loose: int = 0;
    on hit(target: string, amount: number, bonus: int = 10) { who = target; total = amount + bonus; }
    on hit { short += 1; }
    on hit(one) { short += 10; }
    on bare(one, two) { loose += 1; }
    on go() { @emit "hit", "door", 3; }
    on more { emit("hit", "wall", 3, 4, 5); }
    on less { @emit hit; @emit bare; }
    on tick(dt: float = 2.0) { loose += dt; }
})",
                       R"(
    rt.emit("go");
    let first: MunchkinValue = rt.getPathValue("main.who", null);
    if (first.asString() != "door") { return 1; }
    if (num(rt, "main.total") != 13) { return 2; }
    rt.emit("more");
    if (num(rt, "main.total") != 7) { return 3; }
    if (num(rt, "main.short") != 22) { return 4; }
    if (rt.warningCount() != 0) { return 5; }
    rt.emit("less");
    // Missing values are empty; parameters without a type take that quietly.
    if (rt.warningCount() != 2) { return 6; }
    if (num(rt, "main.total") != 10) { return 7; }
    rt.emit("tick");
    if (num(rt, "main.loose") != 3) { return 8; }
    let a: MunchkinValue = MunchkinValue(); a.setString("host");
    let b: MunchkinValue = MunchkinValue(); b.setInt(1);
    rt.emitAll("hit", [a, b]);
    let last: MunchkinValue = rt.getPathValue("main.who", null);
    if (last.asString() != "host") { return 9; }
    if (num(rt, "main.total") != 11) { return 10; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, ObjectParametersReachTheObject) {
  EXPECT_EQ(run_script(R"(
prefab slime {
    component Transform { x: 1.0 y: 2.0 }
    var hp: int = 5;
    on hurt_all { @heal this, 1; }
    on wave { @emit "waved", this; }
}
entity box { component Transform { x: 0.0 y: 0.0 } var hp: int = 50; }
scenario main {
    var ran: int = 0;
    var seen: int = 0;
    var x: int = 0;
    command heal(target: slime, amount: number) { ran += 1; target.hp += amount; seen = target.hp; }
    command push(target: entity) { target.Transform.x += 5; x = target.Transform.x; @tween target.Transform.y, 9.0, 0.1; }
    command relay(target: slime) { @heal target, 100; }
    on waved(who: slime) { seen = who.hp * 1000; }
    on start { @spawn slime, 1, 2; @spawn slime, 3, 4; }
    on good { @heal slime_2, 2; }
    on through { @relay "slime_2"; }
    on kind { @heal box, 2; }
    on typo { @heal "slmie_1", 2; }
    on number { @heal 3, 2; }
    on push { @push box; }
    on scene { @push main; }
    on gone { @destroy slime_1; @heal slime_1, 2; }
    on bad_event { @emit "waved", box; }
})",
                       R"(
    rt.stepFrame(0.1);
    rt.emit("good");
    if (num(rt, "slime_2.hp") != 7) { return 1; }
    if (num(rt, "slime_1.hp") != 5) { return 2; }
    if (num(rt, "main.seen") != 7) { return 3; }
    rt.emit("through");
    if (num(rt, "slime_2.hp") != 107) { return 4; }
    rt.emit("hurt_all");
    if (num(rt, "slime_1.hp") != 6) { return 5; }
    rt.emit("push");
    if (num(rt, "main.x") != 5) { return 6; }
    rt.stepFrame(0.1); rt.stepFrame(0.1);
    if (num(rt, "box.Transform.y") != 9) { return 7; }
    rt.emit("wave");
    if (num(rt, "main.seen") != 108000) { return 8; }
    if (rt.warningCount() != 0) { return 9; }
    // Anything that is not a living slime stops the command.
    let ran: int = num(rt, "main.ran");
    rt.emit("kind"); rt.emit("typo"); rt.emit("number"); rt.emit("scene"); rt.emit("gone");
    if (rt.warningCount() != 5) { return 10; }
    if (num(rt, "main.ran") != ran) { return 11; }
    if (num(rt, "box.hp") != 50) { return 12; }
    rt.emit("bad_event");
    if (rt.warningCount() < 6) { return 13; }
)"),
            0);
}

TEST(MunchkinCoroutineTest, HostTypesAndBinariesKeepParameters) {
  std::string bin = ::testing::TempDir() + "/mck_parameters.mckb";
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/munchkin/munchkin.dorothy";
class Sound {
    constructor() {}
}

impl MunchkinType for Sound {
    func accepts(value: MunchkinValue) -> int { return mck_str_eq(value.asString(), "bell"); }
}
func num(rt: MunchkinRuntime, path: string) -> int {
    let v: MunchkinValue = rt.getPathValue(path, null);
    return v.asInt();
}
func check(rt: MunchkinRuntime) -> int {
    if (rt.warningCount() != 1) { return 1; } // colour is not a type
    rt.emit("good");
    if (num(rt, "main.ran") != 6) { return 2; }
    if (rt.warningCount() != 1) { return 3; }
    rt.emit("bad");
    if (num(rt, "main.ran") != 6) { return 4; }
    if (rt.warningCount() != 2) { return 5; }
    return 0;
}
func main() -> int {
    var rt: MunchkinRuntime = MunchkinRuntime(Scene());
    registerGlindaStandardPack(rt);
    rt.registerType("sound", Sound());
    rt.loadSource("scenario main { var ran: int = 0; command ring(what: sound, n: int = 2 * 3) { ran += n; } on odd(c: colour) { } on good { @ring bell; } on bad { @ring horn; } }");
    if (rt.saveBinary(")" + bin + R"(") == 0) { return 20; }
    var first: int = check(rt);
    if (first != 0) { return first; }
    var again: MunchkinRuntime = MunchkinRuntime(Scene());
    registerGlindaStandardPack(again);
    again.registerType("sound", Sound());
    if (again.load(")" + bin + R"(") == 0) { return 21; }
    first = check(again);
    if (first != 0) { return 10 + first; }
    return 0;
}
)"),
            0);
}
