/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The optional Munchkin modules: script checker and screens.
#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "dorothy_runner.hpp"

static std::string temp_dir() {
  std::string dir = ::testing::TempDir();
  if (dir.empty() || dir.back() != '/')
    dir += '/';
  return dir;
}

static void write_file(const std::string &name, const std::string &content) {
  std::ofstream(temp_dir() + name) << content;
}

// Each script is checked in one program; error is what the first message must
// contain, or "" if the script is fine.
static void expect_checks(
    const std::vector<std::pair<std::string, std::string>> &cases,
    const std::string &setup) {
  std::string body;
  int n = 0;
  for (auto &c : cases) {
    n++;
    // Named after the test, so that tests can run in parallel.
    std::string file =
        std::string("mck_") +
        ::testing::UnitTest::GetInstance()->current_test_info()->name() + "_" +
        std::to_string(n) + ".mck";
    write_file(file, c.first);
    body += "    failed = failed + expect(" + std::to_string(n) + ", \"" +
            temp_dir() + file + "\", \"" + c.second + "\");\n";
  }
  EXPECT_EQ(run_dorothy(R"(
import "stdio.h";
import "string.h";
import "frameworks/munchkin/check.dorothy";
func expect(n: int, path: string, want: string) -> int {
    let table: MunchkinCommandTable = MunchkinCommandTable(MunchkinStandardMessages());
    let source: string = mck_read_file_text(path);
    var check: MunchkinScriptChecker = MunchkinScriptChecker(path, table);
    table.declareStandard();
    if (table.collect(source, path) == 0) { return want != "collect"; }
    if (table.settle() == 0) { return want != "settle"; }
)" + setup + R"(
    check.run(source);
    if (want == "") {
        if (check.failed) { printf("case %d should be fine\n", n); }
        return check.failed;
    }
    if (strstr(check.error, want) == null) { printf("case %d: '%s' is not in '%s'\n", n, want, check.error); return 1; }
    return 0;
}
func main() -> int {
    var failed: int = 0;
)" + body + "    return failed;\n}\n"),
            0);
}

TEST(MunchkinCheckTest, AcceptsTheWholeLanguage) {
  std::ifstream tutorial("example/tutorial.mck"), breakout("example/breakout.mck");
  std::string a((std::istreambuf_iterator<char>(tutorial)), {});
  std::string b((std::istreambuf_iterator<char>(breakout)), {});
  ASSERT_FALSE(a.empty());
  ASSERT_FALSE(b.empty());
  expect_checks(
      {{a, ""},
       {b, ""},
       {"scenario a { var n: int = 0; on start { for (var i: int = 0; i < 3; i "
        "+= 1) { n += i; } if (n > 2) { @wait 1; } else if (n == 1) { emit(\"x\"); } "
        "else { a.n = 2; } } when (n > 5) { @focus; } }",
        ""},
       {"scenario a { on start { while (true) { @talk \"hi\"; } } on "
        "command_talk { @pause arg_number(1, 2); } on command_pause { @wait "
        "arg(0); } }",
        ""}},
      "");
}

TEST(MunchkinCheckTest, HostsAddRulesAndMessages) {
  EXPECT_EQ(run_dorothy(R"(
import "stdio.h";
import "string.h";
import "frameworks/munchkin/check.dorothy";
class Rules { var seen: string; constructor() { this.seen = ""; } }
impl MunchkinCheckerHooks for Rules {
    func allowsName(checker: MunchkinScriptChecker, name: string) -> int { return name != "taken"; }
    func allowsEvent(checker: MunchkinScriptChecker, name: string) -> int { return name != "never"; }
    func allowsFunction(checker: MunchkinScriptChecker, name: string) -> int { return name == "mine"; }
    func onParameter(checker: MunchkinScriptChecker) { this.seen = this.seen + "p"; }
    func onScenarioEnd(checker: MunchkinScriptChecker, name: string, handlers: int) { if (handlers == 2) { this.seen = this.seen + "s"; } }
    func onCommand(checker: MunchkinScriptChecker, name: string, first: int, given: int) {
        if (name == "wait") { this.seen = this.seen + "c"; }
        if (given > 0) { if (name == "emit") { checker.failText(7, "talk is off"); } }
    }
    func onEnd(checker: MunchkinScriptChecker) { this.seen = this.seen + "e"; }
}
class Short {}
impl MunchkinMessages for Short {
    func text(code: int, detail: string) -> string { return "NG " + detail; }
}
func ask(rules: Rules, source: string) -> string {
    let table: MunchkinCommandTable = MunchkinCommandTable(Short());
    table.declareStandard();
    if (table.collect(source, "a") == 0) { return "collect"; }
    if (table.settle() == 0) { return "settle"; }
    var check: MunchkinScriptChecker = MunchkinScriptChecker("a", table);
    check.setHooks(rules);
    check.run(source);
    return check.error;
}
func main() -> int {
    let rules: Rules = Rules();
    if (ask(rules, "scenario a { on start { @wait mine(); } on hit(n: int) { @wait 1; } }") != "") { return 1; }
    if (rules.seen != "cpcse") { printf("%s\n", rules.seen); return 2; }
    if (ask(rules, "scenario taken { }") != "a:1: NG taken") { return 3; }
    if (ask(rules, "scenario a { on never { } }") != "a:1: NG never") { return 4; }
    if (ask(rules, "scenario a { on start { @wait abs(1); } }") != "a:1: NG abs") { return 5; }
    if (ask(rules, "scenario a { on start { @emit \"x\"; } }") != "a:7: talk is off") { return 6; }
    return 0;
}
)"),
            0);
}

TEST(MunchkinCheckTest, ReportsTheLineOfTheMistake) {
  expect_checks(
      {{"scenario a {\n on start {\n  @wait 1\n  @wait 2;\n }\n}", ":3: ';' is missing"},
       {"scenario a {\n on start {\n  @wiat 1;\n }\n}", ":3: unknown command '@wiat'"},
       {"scenario a { on start { @wait; } }", "wrong number of arguments for @wait"},
       {"scenario a { on start { if (x = 1) { } } }", "use =="},
       {"scenario a { on start { while (true) { emit(\"x\"); } } }", "never waits"},
       {"scenario a { on start { wait 1; } }", "commands start with @"},
       {"scenario a { on start { @wait 1; }", "'}' is missing"},
       {"scenario a { } scenario a { }", "defined twice"},
       {"scenaro a { }", "only ui, scenario"},
       {"scenario a { on start { var x: float = nope(1); } }", "unknown function 'nope'"},
       {"scenario a { on start { @wait arg(0); } }", "only be used in on command_"},
       {"scenario a { on command_go { @wait arg_number(0); } on start { @go; } }", "arguments for @go"},
       {"scenario a { on command_go { @wait arg_number(0); } on start { @go \"x\"; } }", "needs a number"},
       {"scenario a { on command_wait { } }", "collect"},
       {"scenario a { on command_x { } on command_x { } }", "collect"},
       {"scenario a { on command_x { @y; } on command_y { @x; } }", "settle"},
       {"", "there is no scenario"}},
      "");
}

TEST(MunchkinCheckTest, ReadsParametersAndTypes) {
  const std::string slime = "prefab slime { component Transform { x: 1 } var hp: int = 1; } entity box { var w: int = 1; } ";
  const std::string heal = slime + "scenario a { command heal(target: slime, n: number = clamp(1, 0, 2)) { target.hp += n; target.Transform.x = target.hp; } ";
  const std::string say = "scenario a { command say(text: string, n: int = 1) { @wait n; } ";
  expect_checks(
      {{say + "on start() { while (true) { @say \"a\"; @say \"a\", 2; } } on hit(a, b: number, c: bool = true) { } command none { } }", ""},
       {heal + "on start { @heal slime_1; @heal \"slime_2\", 3; } on up { @heal this; } on x(who: entity) { @heal who; who.any = 1; } }", ""},
       {"scenario a { command play(v: voice) { } on start { @play \"x\"; } }", ""},
       {say + "on start { @say; } }", "arguments for @say"},
       {say + "on start { @say \"a\", 1, 2; } }", "arguments for @say"},
       {say + "on start { @say 5; } }", "@say needs a text"},
       {say + "on start { @say \"a\", \"b\"; } }", "@say needs a number"},
       {say + "on start { @say \"a\", 1.5; } }", "@say needs a whole number"},
       {"scenario a { command x(t: strin) { } }", "unknown type 'strin'"},
       {"scenario a { on x(t: strin) { } }", "unknown type 'strin'"},
       {"scenario a { command x(t) { } }", "'t' needs a type"},
       {"scenario a { command x(t: int, t: int) { } }", "'t' is defined twice"},
       {"scenario a { command x(t: int = 1, u: int) { } }", "'u' needs a value after ="},
       {"scenario a { command x(t: int = ) { } }", "of 't' is missing"},
       {"scenario a { command x(t: int = \"a\") { } }", "t needs a number"},
       {"scenario a { on x(1) { } }", "the parameter has no name"},
       {"scenario a { command x(t: int { } }", "')' is missing"},
       {"scenario a { command x(t: int) { @wait arg(1); } }", "does not have"},
       {"scenario a { command x() { } on command_x { } }", "collect"},
       {"scenario a { command x() { @x; } }", "settle"},
       {heal + "on start { @heal box; } }", "'box' is not one"},
       {heal + "on start { @heal \"slmie_1\"; } }", "'slmie_1' is not one"},
       {heal + "on start { @heal slime; } }", "'slime' is not one"},
       {slime + "scenario a { on x(t: slime) { t.hq = 1; } }", "'hq' in slime"},
       {slime + "scenario a { on x(t: slime) { @wait 1 + t.hq; } }", "'hq' in slime"}},
      "    table.declareType(\"voice\", 4);");
}

TEST(MunchkinCheckTest, SeveralParametersCanBeLeftOut) {
  const std::string page = "scenario a { command page(name: string = \"\", n: int = 1, k: int = 2) { @wait n + k; } ";
  const std::string move = "scenario a { command move(x: int, y: int = 1, z: int = clamp(1, 0, 2)) { @wait x + y + z; } ";
  expect_checks(
      {{page + "on start { @page; @page \"a\"; @page \"a\", 1; @page \"a\", 1, 2; } }", ""},
       {page + "on start { @page \"a\", 1, 2, 3; } }", "arguments for @page"},
       {move + "on start { @move 1; @move 1, 2; @move 1, 2, 3; } }", ""},
       {move + "on start { @move; } }", "arguments for @move"},
       {"scenario a { command two(x: int, y: int, z: int = 1) { } on start { @two 1, 2; } }", ""},
       {"scenario a { command two(x: int, y: int, z: int = 1) { } on start { @two 1; } }", "arguments for @two"}},
      "");
}

TEST(MunchkinCheckTest, HostsCanTightenTheRules) {
  expect_checks(
      {{"scenario a { on start { @say \"hi\"; } on command_say { @wait arg_number(1, 1); emit_text = arg_text(0); } }", ""},
       {"entity a { }", "only ui, scenario"},
       {"scenario a { when (x) { } }", "only var, on"},
       {"scenario a { on start { while (x < 3) { x += 1; } } }", "never waits"},
       {"scenario a { on start { @say hi; } on command_say { x = arg_text(0); } }", "must be in"},
       {"scenario a { on start { x = \"one\ntwo\"; } }", "continues on the next line"}},
      "    check.setScenariosOnly(1); check.setEveryLoopWaits(1); "
      "check.setQuotedText(1); check.setOneLineStrings(1);");
}

static std::string test_font() {
  for (const char *path : {"/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf"}) {
    if (access(path, R_OK) == 0)
      return path;
  }
  return "";
}

// Counts what is drawn on a 200x100 software surface.
static const char *kCanvas = R"(
import "string.h";
import "frameworks/munchkin/screen.dorothy";
class Canvas {
    var surface: pointer; var ren: pointer; var text: GlindaText;
    constructor(font: string) {
        this.surface = SDL_CreateRGBSurfaceWithFormat(0, 200, 100, 32, 372645892);
        this.ren = SDL_CreateSoftwareRenderer(this.surface);
        this.text = GlindaText();
        this.text.addFont("body", font);
    }
}
impl Canvas {
    func clear() { SDL_SetRenderDrawColor(this.ren, 0, 0, 0, 255); SDL_RenderClear(this.ren); }
    // Pixels of the rectangle that are not black
    func ink(x0: int, y0: int, x1: int, y1: int) -> int {
        let surface: pointer = this.surface;
        var pixels: pointer = pointer.null; var x: int = 0; var y: int = y0; var n: int = 0; var px: int = 0;
        SDL_RenderFlush(this.ren);
        if (surface == null) { return 0; }
        memcpy(&pixels, surface + 32, 8);
        if (pixels == null) { return 0; }
        while (y < y1) {
            x = x0;
            while (x < x1) { memcpy(&px, pixels + (((y * 200) + x) * 4), 4); if ((px % 16777216) != 0) { n = n + 1; } x = x + 1; }
            y = y + 1;
        }
        return n;
    }
}
)";

TEST(MunchkinScreenTest, DrawsAndFollowsVariables) {
  std::string font = test_font();
  if (font.empty() || command_output("pkg-config --libs SDL2_ttf").empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  write_file("mck_hud.mck",
             "scenario mck_hud { var warmth: int = 100; var note: string = \"\"; }\n"
             "ui mck_hud {\n"
             "  panel bar { x: 0 y: 0 width: warmth height: 10 color: [255, 0, 0, 255] }\n"
             "  label words { x: 100 y: 40 height: 20 text: note font: \"body\" align: \"center\" color: [255, 255, 255, 255] }\n"
             "  fade shade { x: 0 y: 80 width: 200 height: 10 color: [0, 0, 255, 255] distance: 100 strip: 2 }\n"
             "}\n");
  write_file("mck_stripe.mck",
             "scenario mck_stripe { var size: int = 5; }\n"
             "ui mck_stripe {\n"
             "  stripe a { x: 0 y: 0 width: size height: 10 color: [255, 0, 0, 255] }\n"
             "  box b { x: 0 y: 20 width: 5 height: 10 color: [255, 0, 0, 255] }\n"
             "}\n");
  write_file("mck_bad.mck",
             "scenario mck_bad { var a: int = 0; }\n"
             "ui mck_bad { label words { font: \"none\" } }\n");
  EXPECT_EQ(run_dorothy(std::string(kCanvas) + R"(
class Stripes { var binds: int; constructor() { this.binds = 0; } }
impl MunchkinScreenHooks for Stripes {
    func knowsWidget(screen: MunchkinScreen, kind: string) -> int {
        if (kind == "stripe") { return 1; }
        return screen.knowsStandardWidget(kind);
    }
    func drawWidget(screen: MunchkinScreen, node: MunchkinUINodeDef, style: MunchkinStyle) {
        if (node.widgetType == "stripe") { screen.fill(node, node.x, node.y, node.width, node.height, 255); return 0; }
        screen.drawStandardWidget(node, style);
    }
    func bind(screen: MunchkinScreen) { this.binds = this.binds + 1; screen.setNumber("size", 30.0); }
}
class StripeMaker { var hooks: Stripes; constructor(hooks: Stripes) { this.hooks = hooks; } }
impl MunchkinScreenMaker for StripeMaker {
    func make(screens: MunchkinScreens, name: string) -> MunchkinScreen {
        var screen: MunchkinScreen = MunchkinScreen(screens.directory, name, screens.text);
        screen.setHooks(this.hooks);
        return screen;
    }
}
func hooked(c: Canvas) -> int {
    let hooks: Stripes = Stripes();
    var screens: MunchkinScreens = MunchkinScreens(")" + temp_dir() + R"(", c.text);
    if (screens.open("mck_stripe")) { return 1; }
    screens.setMaker(StripeMaker(hooks));
    if (screens.open("mck_stripe") == 0) { return 2; }
    let s: MunchkinScreen = screens.current();
    c.clear(); s.draw(c.ren);
    if (hooks.binds != 1) { return 3; }
    if (c.ink(0, 0, 200, 10) != 300) { return 4; }
    if (c.ink(0, 20, 200, 30) != 50) { return 5; }
    return 0;
}
func main() -> int {
    let c: Canvas = Canvas(")" + font + R"(");
    if (c.text.open() == 0) { return 1; }
    if (hooked(c) != 0) { return 20 + hooked(c); }
    let screens: MunchkinScreens = MunchkinScreens(")" + temp_dir() + R"(", c.text);
    if (screens.open("mck_hud") == 0) { return 2; }
    if (screens.open("mck_bad")) { return 3; }
    if (screens.open("mck_none")) { return 4; }
    if (screens.show("mck_none")) { return 5; }
    if (screens.show("mck_hud") == 0) { return 6; }
    let s: MunchkinScreen = screens.current();
    c.clear(); s.draw(c.ren);
    if (c.ink(0, 0, 200, 10) != 1000) { return 7; }
    if (c.ink(0, 40, 200, 70) != 0) { return 8; }
    if (c.ink(0, 80, 60, 90) != 600) { return 9; }
    if (c.ink(120, 80, 200, 90) != 0) { return 10; }
    s.setNumber("warmth", 40.0);
    s.setText("note", "Cold");
    s.setNumber("unknown", 1.0);
    c.clear(); s.draw(c.ren);
    if (c.ink(0, 0, 200, 10) != 400) { return 11; }
    if (c.ink(50, 40, 150, 70) < 50) { return 12; }
    // Centred on x = 100
    if (c.ink(50, 40, 100, 70) == 0) { return 13; }
    if (s.number("warmth", 0.0) != 40.0) { return 14; }
    screens.restore();
    if (s.number("warmth", 0.0) != 100.0) { return 15; }
    if (s.words("note") != "") { return 16; }
    return 0;
}
)",
                        true),
            0);
}

TEST(MunchkinScreenTest, TextBridgeDrawsLabelsAndButtons) {
  std::string font = test_font();
  if (font.empty() || command_output("pkg-config --libs SDL2_ttf").empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  EXPECT_EQ(run_dorothy(std::string(kCanvas) + R"(
func main() -> int {
    let c: Canvas = Canvas(")" + font + R"(");
    if (c.text.open() == 0) { return 1; }
    let rt: MunchkinRuntime = MunchkinRuntime(Scene());
    registerGlindaStandardPack(rt);
    rt.loadSource("ui hud { label a { x: 10 y: 10 height: 20 text: \"Hello\" color: [255, 255, 255, 255] } } scenario s { on start { @wait 1; @show_ui hud; } }");
    let owner: Entity = Entity();
    let bridge: MunchkinTextBridgeComponent = MunchkinTextBridgeComponent(rt, c.text, "body");
    c.clear(); bridge.update(owner); bridge.render(owner, c.ren);
    if (c.ink(0, 0, 200, 100) != 0) { return 2; }
    rt.stepFrame(1.0);
    rt.stepFrame(1.0);
    c.clear(); bridge.render(owner, c.ren);
    if (c.ink(0, 0, 200, 100) < 50) { return 3; }
    return 0;
}
)",
                        true),
            0);
}
