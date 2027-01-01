// The specs of the examples and the frameworks. What a spec can say is tested in tests/language/.
#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/check.hpp"
#include <filesystem>
#include <sstream>

namespace {
string plain_error(const string &source) {
    try {
        SnippetParser parser;
        auto tokens = Lexer().lex(source);
        parser.parse(tokens);
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}
} // namespace

// A file follows the settings nearest to it, wherever the program is started. tests/language/spec_settings.txt
// has the rest, but always starts in the folder of the program.
TEST(SpecTest, TheCurrentFolderDoesNotMatter) {
    namespace fs = std::filesystem;
    const fs::path root = fs::weakly_canonical(fs::temp_directory_path()) / "dorothy_spec_TheCurrentFolderDoesNotMatter";
    fs::remove_all(root);
    for (string folder : {"app/.git", "app/.dorothy", "app/vendor", "lib/.git"}) fs::create_directories(root / folder);
    std::ofstream(root / "app/main.dorothy") << "import \"../lib/lib.dorothy\";\nimport \"vendor/v.dorothy\";\n";
    std::ofstream(root / "app/.dorothy/settings.json") << "{\"architecture\": {\"requireStereotype\": {\"class\": true}}}";
    std::ofstream(root / "app/vendor/v.dorothy") << "import \"v.spec.dorothy\"; class Vendored { }";
    std::ofstream(root / "app/vendor/v.spec.dorothy") << "spec class Vendored { }";
    std::ofstream(root / "lib/lib.dorothy") << "import \"lib.spec.dorothy\"; class Lib { }";
    std::ofstream(root / "lib/lib.spec.dorothy") << "spec class Lib { }";
    const fs::path before = fs::current_path();
    for (auto folder : {before, root, root / "app", root / "lib"}) {
        fs::current_path(folder);
        string error;
        try {
            Parser parser;
            parser.parse_file((root / "app/main.dorothy").string());
        } catch (const std::exception &e) {
            error = e.what();
        }
        EXPECT_NE(error.find("class Vendored requires"), string::npos) << folder << error;
        EXPECT_EQ(error.find("class Lib "), string::npos) << folder << error;
    }
    fs::current_path(before);
    fs::remove_all(root);
}

// The examples show code that compiles, so they have a spec too.
TEST(SpecTest, ExamplesHaveSpecs) {
    for (auto &entry : std::filesystem::recursive_directory_iterator("example")) {
        string file = entry.path().generic_string();
        if (entry.path().extension() != ".dorothy" || entry.path().stem().extension() == ".spec") continue;
        Parser parser;
        EXPECT_NO_THROW(parser.parse_file(file)) << file;
    }
}

// Every class and function of the frameworks has a spec, and its contracts are proved.
TEST(SpecTest, FrameworksFollowTheirDesigns) {
    for (string module : {"glinda/audio", "glinda/raster", "glinda/region", "munchkin/check", "munchkin/screen"}) {
        Parser parser;
        EXPECT_NO_THROW(parser.parse_file("frameworks/" + module + ".dorothy")) << module;
        for (auto &warning : parser.getWarnings()) EXPECT_EQ(warning, "") << module;
    }
}

// Games refer to these properties of the frameworks, so the specs must list them.
TEST(SpecTest, FrameworksShowWhatGamesUse) {
    EXPECT_EQ(plain_error(R"(
import "frameworks/glinda/audio.dorothy";
import "frameworks/glinda/raster.dorothy";
import "frameworks/glinda/region.dorothy";
import "frameworks/munchkin/check.dorothy";
import "frameworks/munchkin/screen.dorothy";
func raster(r: GlindaRaster) {
    let math: GlindaMath = r.math; let width: int = r.width; let height: int = r.height;
    let pixels: pointer = r.pixels; let depth: pointer = r.depth; let beam: pointer = r.beam;
    let camX: double = r.camX; let camY: double = r.camY; let camZ: double = r.camZ;
    let cy: double = r.cy; let sy: double = r.sy; let cp: double = r.cp; let sp: double = r.sp;
    let focal: double = r.focal; let near: double = r.near;
}
func model(m: GlindaModel) {
    let math: GlindaMath = m.math; let points: GlindaBuffer = m.points;
    let materials: Array<GlindaMaterial> = m.materials;
    let flipZ: int = m.flipZ; let tones: Array<double> = m.tones;
}
func audio(a: GlindaAudio) {
    let rate: int = a.rate; let samples: Array<pointer> = a.samples; let bus: pointer = a.bus;
}
func region(r: GlindaRegionMap) { let math: GlindaMath = r.math; }
func text(t: GlindaText) {
    let words: Array<string> = t.words; let keys: Array<int> = t.keys; let textures: Array<pointer> = t.textures;
}
func checker(c: MunchkinScriptChecker) {
    let names: Array<string> = c.names; let event: string = c.event;
    let paramNames: Array<string> = c.paramNames; let paramTypes: Array<string> = c.paramTypes;
    let setOwners: Array<string> = c.setOwners; let setKeys: Array<string> = c.setKeys;
    let setLines: Array<int> = c.setLines;
}
func runtime(r: MunchkinRuntime) {
    let cmdNames: Array<string> = r.cmdNames; let scriptCmdNames: Array<string> = r.scriptCmdNames;
    let handlers: Array<any MunchkinCommand> = r.scriptCmdHandlers; let pending: string = r.pendingScript;
}
func command(c: CommandContext) { let i: int = c.stateInt; let f: double = c.stateFloat; }
func program(p: MunchkinProgramImage) { let codeLine: Array<int> = p.codeLine; }
func value(v: MunchkinValue) { let intVal: int = v.intVal; }
func main() -> int { return 0; }
)"), "");
}

TEST(SpecTest, TheExampleHasOnlyWarnings) {
    SnippetParser parser;
    ASSERT_NO_THROW(parser.parse_file("example/spec_demo/shop.dorothy"));
    EXPECT_EQ(parser.getWarnings().size(), 3u);
    CheckOptions options;
    options.build = [](const string &ir, const string &exe) {
        return system(("clang -Wno-override-module -o " + exe + " " + ir).c_str()) == 0;
    };
    std::ostringstream out, err;
    EXPECT_EQ(run_check("example/spec_demo/shop.dorothy", options, out, err), 0) << out.str() << err.str();
}
