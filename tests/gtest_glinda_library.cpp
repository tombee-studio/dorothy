/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The optional Glinda modules: math, model, region, raster, gpu, light, text and audio.
#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <string>

#include "dorothy_runner.hpp"

static std::string write_file(const std::string &name,
                              const std::string &content) {
  std::string dir = ::testing::TempDir();
  if (dir.empty() || dir.back() != '/')
    dir += '/';
  std::ofstream(dir + name, std::ios::binary) << content;
  return dir;
}

// The path of a font for GlindaText, or "" if it or SDL2_ttf is not installed.
static std::string test_font() {
  if (command_output("pkg-config --libs SDL2_ttf").empty())
    return "";
  for (const char *path : {"/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf"}) {
    if (access(path, R_OK) == 0)
      return path;
  }
  return "";
}

TEST(GlindaLibraryTest, MathMatchesLibm) {
  EXPECT_EQ(run_dorothy(R"(
import "stdio.h";
import "frameworks/glinda/math.dorothy";
class Check {
    var math: GlindaMath; var failed: int;
    constructor() { this.math = GlindaMath(); this.failed = 0; }
}
impl Check {
    func near(id: int, got: double, want: double) {
        let scale: double = this.math.max(1.0, this.math.abs(want));
        if (this.math.abs(got - want) > (scale * 0.000000001)) {
            printf("case %d: %.12f, expected %.12f\n", id, got, want);
            this.failed = id;
        }
    }
}
func main() -> int {
    let c: Check = Check();
    let m: GlindaMath = c.math;
    c.near(1, m.sin(0.5), 0.479425538604203);
    c.near(2, m.sin(1.5707963267948966), 1.0);
    c.near(3, m.sin(-20.0), -0.912945250727628);
    c.near(4, m.cos(2.0), -0.416146836547142);
    c.near(5, m.atan2(1.0, 1.0), 0.785398163397448);
    c.near(6, m.atan2(-3.0, -2.0), -2.158798930342464);
    c.near(7, m.atan2(0.3, 5.0), 0.059928155121208);
    c.near(8, m.exp(1.0), 2.718281828459045);
    c.near(9, m.exp(-12.0), 0.000006144212353);
    c.near(10, m.exp(10.0), 22026.465794806718);
    c.near(11, m.sqrt(2.0), 1.414213562373095);
    c.near(12, m.sqrt(1000000000000.0), 1000000.0);
    c.near(13, m.sqrt(0.000000000001) * 1000000.0, 1.0);
    c.near(14, m.hypot(3.0, 4.0), 5.0);
    c.near(15, m.floor(-1.5), -2.0);
    c.near(16, m.mod(-1.0, 3.0), 2.0);
    c.near(17, m.lerp(2.0, 6.0, 0.25), 3.0);
    let a: GlindaRandom = GlindaRandom(11);
    let b: GlindaRandom = GlindaRandom(11);
    var i: int = 0; var v: double = 0.0; var sum: double = 0.0;
    while (i < 2000) {
        v = a.unit();
        if (v != b.unit()) { return 20; }
        if ((v < 0.0) + (v >= 1.0)) { return 21; }
        sum = sum + v;
        i = i + 1;
    }
    if ((sum < 900.0) + (sum > 1100.0)) { return 22; }
    i = 0;
    while (i < 200) {
        let n: int = a.below(3);
        if ((n < 0) + (n > 2)) { return 23; }
        i = i + 1;
    }
    return c.failed;
}
)"),
            0);
}

// A lit square (y = 0) with a glowing, unshaded triangle, and named regions.
static std::string write_model() {
  write_file("glinda_test.mtl",
             "newmtl grey\nKd 0.4 0.4 0.4\n"
             "newmtl lamp_flat\nKd 1 0.5 0\nKe 1 0.5 0\n");
  return write_file("glinda_test.obj",
                    "mtllib glinda_test.mtl\n"
                    "o walk_floor.001\nusemtl grey\n"
                    "v 0 1 0\nv 4 1 0\nv 4 3 -4\nv 0 3 -4\n"
                    "f 1/1 2/2 3/3 4/4\n"
                    "o area_far\nusemtl lamp_flat\n"
                    "v 10 0 0\nv 12 0 0\nv 10 0 -2\n"
                    "f -3 -2 -1\n");
}

TEST(GlindaLibraryTest, ModelAndRegions) {
  std::string dir = write_model();
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/region.dorothy";
func main() -> int {
    let map: GlindaRegionMap = GlindaRegionMap();
    let lists: Array<int> = [];
    if (map.loadRegions(")" + dir + R"(", "glinda_test.obj") == 0) { return 1; }
    let f: GlindaBuffer = map.model.faces;
    if (map.model.count() != 3) { return 2; }
    // z is flipped: the far edge is at +4
    if (f.get(8) != 4.0) { return 3; }
    // The flat material keeps its colour and glows
    if (f.get(35) != 255.0) { return 4; }
    if (f.get(38) != 1.0) { return 5; }
    if (map.regions.length != 2) { return 6; }
    let floor: GlindaRegion = map.regions[0];
    if (floor.name != "walk_floor") { return 7; }
    if (floor.x != 2.0) { return 8; }
    if (map.contains(0, 1.0, 2.0) == 0) { return 9; }
    // Half way up the slope from 1 to 3
    if ((map.ground < 1.999) + (map.ground > 2.001)) { return 10; }
    if (map.contains(0, 5.0, 2.0)) { return 11; }
    if (map.nameAfter(1, 5) != "far") { return 12; }
    if (map.find("area_") != 1) { return 13; }
    if (map.find("door") != -1) { return 14; }
    map.collect(lists, "area_"); map.collect(lists, "walk_");
    if (map.firstAt(lists, 10.5, 0.5) != 0) { return 15; }
    if (map.any(lists, 30.0, 0.0)) { return 16; }
    if (map.nearest(lists, 1.0, 1.0) != 1) { return 17; }
    if (map.loadRegions("/nonexistent/", "x.obj")) { return 18; }
    return 0;
}
)"),
            0);
}

// The tone of a face that points up is 1.13.
TEST(GlindaLibraryTest, ModelColorsStayInRange) {
  std::string dir = testing::TempDir();
  std::ofstream(dir + "glinda_range.mtl")
      << "newmtl white\nKd 1 1 1\nnewmtl orange\nKd 1 0.5 0\nnewmtl glow_flat\nKd 2 0.2 -1\nKe 4 4 4\n";
  std::ofstream(dir + "glinda_range.obj")
      << "mtllib glinda_range.mtl\nv 0 0 0\nv 0 0 1\nv 1 0 0\n"
         "usemtl white\nf 1 2 3\nf 3 2 1\nusemtl orange\nf 1 2 3\nusemtl glow_flat\nf 1 2 3\n";
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/model.dorothy";
func wrong(m: GlindaModel, face: int, r: double, g: double, b: double) -> int {
    let at: int = (face * 13) + 9;
    return (m.faces.get(at) != r) + (m.faces.get(at + 1) != g) + (m.faces.get(at + 2) != b);
}
func main() -> int {
    let m: GlindaModel = GlindaModel();
    if (m.load(")" + dir + R"(", "glinda_range.obj") == 0) { return 1; }
    if (m.count() != 4) { return 2; }
    if (wrong(m, 0, 255.0, 255.0, 255.0)) { return 3; }
    // From below the tone is 0.60
    if (wrong(m, 1, 153.0, 153.0, 153.0)) { return 4; }
    if (wrong(m, 2, 255.0, 144.0, 0.0)) { return 5; }
    if (wrong(m, 3, 255.0, 51.0, 0.0)) { return 6; }
    if (m.faces.get(51) != 2.0) { return 7; }
    return 0;
}
)"),
            0);
}

// Both files name their material "paint" and count their vertices from 1.
TEST(GlindaLibraryTest, LoadReplacesTheModel) {
  write_file("glinda_first.mtl", "newmtl paint\nKd 1 0 0\n");
  write_file("glinda_first.obj",
             "mtllib glinda_first.mtl\no walk_old\nusemtl paint\n"
             "v 1 0 0\nv 2 0 0\nv 1 0 -1\nv 2 0 -1\nf 1 2 3\nf 2 4 3\n");
  write_file("glinda_second.mtl", "newmtl paint\nKd 0 0 1\n");
  std::string dir = write_file(
      "glinda_second.obj",
      "mtllib glinda_second.mtl\no area_new\nusemtl paint\n"
      "v 10 0 0\nv 12 0 0\nv 10 0 -2\nf 1 2 3\n");
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/region.dorothy";
func main() -> int {
    let dir: string = ")" + dir + R"(";
    let m: GlindaModel = GlindaModel();
    let f: GlindaBuffer = m.faces;
    m.setFlipZ(0);
    if (m.load(dir, "glinda_first.obj") == 0) { return 1; }
    if (m.count() != 2) { return 2; }
    if (m.load(dir, "glinda_second.obj") == 0) { return 3; }
    if (m.count() != 1) { return 4; }
    // The vertices and the colour of the second file, with the same settings
    if (f.get(0) != 10.0) { return 5; }
    if (f.get(3) != 12.0) { return 6; }
    if (f.get(8) != -2.0) { return 7; }
    if (f.get(9) != 0.0) { return 8; }
    if (f.get(11) <= 0.0) { return 9; }
    if (m.groupNames.length != 1) { return 10; }
    if (m.groupStarts[0] != 0) { return 11; }
    // A load that fails leaves nothing of the model before it.
    if (m.load(dir, "glinda_none.obj")) { return 12; }
    if (m.count() != 0) { return 13; }

    let map: GlindaRegionMap = GlindaRegionMap();
    if (map.loadRegions(dir, "glinda_first.obj") == 0) { return 14; }
    if (map.loadRegions(dir, "glinda_second.obj") == 0) { return 15; }
    if (map.regions.length != 1) { return 16; }
    if (map.find("walk_") != -1) { return 17; }
    if (map.contains(0, 10.5, 0.5) == 0) { return 18; }
    if (map.loadRegions(dir, "glinda_none.obj")) { return 19; }
    if (map.regions.length != 0) { return 20; }
    return 0;
}
)"),
            0);
}

// The names end in spaces, tabs, LF or CRLF, or at the end of the file.
TEST(GlindaLibraryTest, MaterialNamesMayHaveSpaces) {
  write_file("glinda my colours.mtl",
             "newmtl Red metal \t\r\nKd 1 0 0\r\n"
             "\tnewmtl  Red wood_flat\nKd 0 1 0\n");
  std::string dir =
      write_file("glinda_names.obj", "mtllib glinda my colours.mtl \r\n"
                                     "v 0 0 0\r\nv 1 0 0\r\nv 0 0 -1\r\n"
                                     "usemtl Red wood_flat\t \r\nf 1 2 3\r\n"
                                     "usemtl\tRed metal\nf 1 2 3\n"
                                     "usemtl Red wood_flat\nf 1 2 3\n");
  write_file("glinda_unknown.obj", "mtllib glinda my colours.mtl\n"
                                   "v 0 0 0\nv 1 0 0\nv 0 0 -1\n"
                                   "usemtl Red\nf 1 2 3\n");
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/model.dorothy";
func main() -> int {
    let dir: string = ")" + dir + R"(";
    let m: GlindaModel = GlindaModel();
    let f: GlindaBuffer = m.faces;
    if (m.load(dir, "glinda_names.obj") == 0) { return 1; }
    if (m.count() != 3) { return 2; }
    if (m.materials[1].name != "Red metal") { return 3; }
    if (m.materials[2].name != "Red wood_flat") { return 4; }
    if ((f.get(9) != 0.0) + (f.get(10) != 255.0)) { return 5; }
    if ((f.get(22) <= 0.0) + (f.get(23) != 0.0)) { return 6; }
    if ((f.get(35) != 0.0) + (f.get(36) != 255.0)) { return 7; }
    // Part of a name is not the name.
    if (m.load(dir, "glinda_unknown.obj")) { return 8; }
    return 0;
}
)"),
            0);
}

// `mtllib` may also list several files. Only the first one is read.
TEST(GlindaLibraryTest, FirstOfSeveralMaterialFilesIsRead) {
  write_file("glinda_list.mtl", "newmtl blue_flat\nKd 0 0 1\n");
  std::string dir = write_file("glinda_list.obj",
                               "mtllib glinda_list.mtl glinda_other.mtl\n"
                               "v 0 0 0\nv 1 0 0\nv 0 0 -1\n"
                               "usemtl blue_flat\nf 1 2 3\n");
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/model.dorothy";
func main() -> int {
    let m: GlindaModel = GlindaModel();
    if (m.load(")" + dir + R"(", "glinda_list.obj") == 0) { return 1; }
    if (m.faces.get(11) != 255.0) { return 2; }
    return 0;
}
)"),
            0);
}

TEST(GlindaLibraryTest, RegionNamesMayHaveSpaces) {
  std::string dir = write_file(
      "glinda_places.obj", "v 0 0 0\nv 1 0 0\nv 0 0 -1\n"
                           "o area_north gate.001 \r\nf 1 2 3\n"
                           "o area_north hall\nf 1 2 3\n");
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/region.dorothy";
func main() -> int {
    let map: GlindaRegionMap = GlindaRegionMap();
    let list: Array<int> = [];
    if (map.loadRegions(")" + dir + R"(", "glinda_places.obj") == 0) { return 1; }
    if (map.regions.length != 2) { return 2; }
    if (map.regions[0].name != "area_north gate") { return 3; }
    if (map.nameAfter(1, 5) != "north hall") { return 4; }
    if (map.find("area_north hall") != 1) { return 5; }
    // A prefix without the space still finds both.
    map.collect(list, "area_north");
    if (list.length != 2) { return 6; }
    return 0;
}
)"),
            0);
}

// Images are listed next to the triangles, which stay as they are without them.
TEST(GlindaLibraryTest, ModelReadsTextureCoordinates) {
  const std::string colors = "newmtl pic\nKd 1 1 1\nmap_Kd my pic.bmp \r\n"
                             "newmtl same\nKd 0 1 0\nmap_Kd my pic.bmp\n"
                             "newmtl plain\nKd 0 0 1\n"
                             "newmtl unused\nmap_Kd unused.bmp\n";
  write_file("glinda_uv.mtl", colors);
  std::string dir = write_file(
      "glinda_uv.obj",
      "mtllib glinda_uv.mtl\n"
      "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
      "vt 0 0\nvt 1 0 0\nvt 1 0.75\nvt 0.25\nvn 0 0 1\n"
      "usemtl plain\nf 1/1 2/2 3/3\n"
      "usemtl pic\nf 1/1 2/2 3/3 4/4\nf -4/-4/-1 -3/-3/-1 -2/-2/-1\n"
      "f 1 2 3\nf 1//1 2//1 3//1\nf 1/1 2 3/3\n"
      "usemtl same\nf 1/4/1 2/3/1 3/2/1\n");
  // The same file without images
  std::string plain = colors;
  for (size_t at; (at = plain.find("map_Kd")) != std::string::npos;)
    plain[at] = '#';
  write_file("glinda_uv_plain.mtl", plain);
  write_file("glinda_uv_plain.obj",
             "mtllib glinda_uv_plain.mtl\n"
             "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
             "usemtl plain\nf 1 2 3\nusemtl pic\nf 1 2 3 4\nf 1 2 3\n"
             "f 1 2 3\nf 1 2 3\nf 1 2 3\nusemtl same\nf 1 2 3\n");
  write_file("glinda_uv_lost.obj", "mtllib glinda_uv.mtl\n"
                                   "v 0 0 0\nv 1 0 0\nv 1 1 0\nvt 0 0\n"
                                   "usemtl pic\nf 1/1 2/2 3/-2\n");
  ::testing::internal::CaptureStdout();
  int code = run_dorothy(R"(
import "frameworks/glinda/model.dorothy";
// 0 if entry `at` is this triangle and image, with these corners
func wrong(m: GlindaModel, at: int, face: int, u1: double, v1: double, u2: double, v2: double, u3: double, v3: double) -> int {
    let t: GlindaBuffer = m.imageFaces; let i: int = at * 8;
    return (t.get(i) != face) + (t.get(i + 1) != 0.0) + (t.get(i + 2) != u1) + (t.get(i + 3) != v1)
        + (t.get(i + 4) != u2) + (t.get(i + 5) != v2) + (t.get(i + 6) != u3) + (t.get(i + 7) != v3);
}
func main() -> int {
    let dir: string = ")" + dir + R"(";
    let m: GlindaModel = GlindaModel(); let p: GlindaModel = GlindaModel();
    var i: int = 0;
    if (m.load(dir, "glinda_uv.obj") == 0) { return 1; }
    if (m.count() != 8) { return 2; }
    // One image, although two materials show it and another one is not used
    if (m.images.length != 1) { return 3; }
    if (m.images[0] != (dir + "my pic.bmp")) { return 4; }
    if (m.imageFaces.length != 32) { return 5; }
    if (wrong(m, 0, 1, 0.0, 0.0, 1.0, 0.0, 1.0, 0.75)) { return 6; }
    if (wrong(m, 1, 2, 0.0, 0.0, 1.0, 0.75, 0.25, 0.0)) { return 7; }
    if (wrong(m, 2, 3, 0.0, 0.0, 1.0, 0.0, 1.0, 0.75)) { return 8; }
    if (wrong(m, 3, 7, 0.25, 0.0, 1.0, 0.75, 1.0, 0.0)) { return 9; }
    if (p.load(dir, "glinda_uv_plain.obj") == 0) { return 10; }
    if (p.images.length + p.imageFaces.length) { return 11; }
    if (p.faces.length != m.faces.length) { return 12; }
    while (i < m.faces.length) {
        if (m.faces.get(i) != p.faces.get(i)) { return 13; }
        i = i + 1;
    }
    // A missing vt line costs only the image, and load() drops the old ones.
    if (m.load(dir, "glinda_uv_lost.obj") == 0) { return 14; }
    if ((m.count() != 1) + (m.imageFaces.length != 0)) { return 15; }
    return 0;
}
)");
  std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_EQ(code, 0) << out;
  EXPECT_NE(out.find("glinda_uv_lost.obj: faces that refer to a missing vt"),
            std::string::npos)
      << out;
}

TEST(GlindaLibraryTest, RasterDepthAndLight) {
  std::string dir = write_file(
      "glinda_raster.obj", "mtllib glinda_raster.mtl\nusemtl near_flat\n"
                           "v -1 -1 -2\nv 1 -1 -2\nv 1 1 -2\nv -1 1 -2\n"
                           "f 1 2 3 4\nusemtl far_flat\n"
                           "v -9 -9 -6\nv 9 -9 -6\nv 9 9 -6\nv -9 9 -6\n"
                           "f 5 6 7 8\n");
  write_file("glinda_raster.mtl",
             "newmtl near_flat\nKd 1 0 0\nnewmtl far_flat\nKd 0 0 1\n");
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/raster.dorothy";
func main() -> int {
    var r: GlindaRaster = GlindaRaster(64, 48);
    let m: GlindaModel = GlindaModel();
    if (m.load(")" + dir + R"(", "glinda_raster.obj") == 0) { return 1; }
    r.setCamera(0.0, 0.0, 0.0, 0.0, 0.0);
    r.begin();
    r.drawMesh(m);
    // The near red square hides the far blue one, although it is drawn first.
    if (r.pixel(32, 24) != -65536) { return 2; }
    if (r.pixel(2, 2) != -16776961) { return 3; }
    if (r.pixel(64, 0) != 0) { return 4; }
    // Behind the viewer: only the background is left.
    r.setCamera(0.0, 0.0, 0.0, 3.14159265, 0.0);
    r.begin();
    r.drawMesh(m);
    if (r.pixel(32, 24) != -16777216) { return 5; }
    // Without ambient light only the spotlight shows anything.
    r.setCamera(0.0, 0.0, 0.0, 0.0, 0.0);
    r.setAmbient(0.0, 1.0);
    r.setSpotlight(32.0, 24.0, 6.0, 6.0, 0.0);
    r.begin();
    r.drawMesh(m);
    if (r.pixel(32, 24) == -16777216) { return 6; }
    if (r.pixel(2, 2) != -16777216) { return 7; }
    return 0;
}
)"),
            0);
}

#ifdef __APPLE__
static const char *const kOpenGL = "-framework OpenGL";
#else
// The libraries come before the program on the command line.
static const char *const kOpenGL = "-Wl,--no-as-needed -lGL";
#endif

// Runs main() with a window of 160 x 120 that nobody sees, drawn by the software
// OpenGL of Mesa where there is no GPU. `gpu` is open, and check() returns 0 if
// it shows the same as a GlindaRaster that draws `model` with the same settings.
// `extra` holds imports and classes.
static int run_gpu(const std::string &body, const std::string &extra = "",
                   bool with_ttf = false) {
  setenv("SDL_VIDEODRIVER", "offscreen", 1);
  int code = run_dorothy(R"(
import "stdlib.h";
import "string.h";
import "frameworks/glinda/gpu.dorothy";
import "frameworks/glinda/raster.dorothy";
)" + extra + R"(
// Pixels that differ; those on the edge of a triangle may.
func differences(raster: GlindaRaster) -> int {
    let pixels: pointer = calloc(160 * 120, 4);
    var x: int = 0; var y: int = 0; var got: int = 0; var n: int = 0;
    if (pixels == null) { return 99999; }
    // GL_BGRA, GL_UNSIGNED_BYTE; the lowest row comes first
    glReadPixels(0, 0, 160, 120, 32993, 5121, pixels);
    while (y < 120) {
        x = 0;
        while (x < 160) {
            memcpy(&got, pixels + ((((119 - y) * 160) + x) * 4), 4);
            if (((got - raster.pixel(x, y)) % 16777216) != 0) { n = n + 1; }
            x = x + 1;
        }
        y = y + 1;
    }
    free(pixels);
    return n;
}
func check(raster: GlindaRaster, model: GlindaModel) -> int {
    raster.begin();
    raster.drawMesh(model);
    let n: int = differences(raster);
    if (n > 20) { printf("%d pixels differ\n", n); return 1; }
    return glGetError() != 0;
}
func main() -> int {
    let gpu: GlindaGpu = GlindaGpu(160, 120);
    let raster: GlindaRaster = GlindaRaster(160, 120);
    let model: GlindaModel = GlindaModel();
    let other: GlindaModel = GlindaModel();
    if (gpu.open("test") == 0) { return 77; }
    )" + body + R"(
    gpu.close();
    return 0;
}
)",
                         with_ttf, kOpenGL);
  unsetenv("SDL_VIDEODRIVER");
  return code;
}

// On CI, missing OpenGL is a failure, so that these tests cannot vanish unseen.
#define EXPECT_GPU(...)                                      \
  do {                                                       \
    int code = run_gpu(__VA_ARGS__);                         \
    if (code == 77 && !getenv("CI"))                         \
      GTEST_SKIP() << "no OpenGL without a screen";          \
    EXPECT_EQ(code, 0);                                      \
  } while (0)

// A shaded box that is closed, in front of a glowing triangle and a floor.
// Every corner goes through x, y, z -> move + scale * turned by 90 degrees.
static std::string write_scene(const std::string &name, bool moved) {
  write_file("glinda_gpu.mtl", "newmtl floor_flat\nKd 0.3 0.4 0.5\n"
                               "newmtl box_flat\nKd 0.9 0.2 0.1\n"
                               "newmtl side_flat\nKd 0.1 0.8 0.3\n"
                               "newmtl lamp_flat\nKd 0.8 0.5 0.2\nKe 0.4 0.2 0.1\n");
  std::string out = "mtllib glinda_gpu.mtl\n";
  const double corners[][3] = {
      {-3, -1, 3},  {3, -1, 3},  {3, -1, -3},  {-3, -1, -3},  // floor
      {-1, -1, 1},  {0, -1, 1},  {0, 1, 1},    {-1, 1, 1},    // box
      {-1, -1, -1}, {0, -1, -1}, {0, 1, -1},   {-1, 1, -1},
      {-2, 0, -2},  {2, 0, -2},  {1, 2, -2}};                 // lamp
  for (const auto &c : corners) {
    double x = c[0], y = c[1], z = c[2];
    if (moved) {
      // In the file z points the other way: yaw 90 takes +z (ahead) to +x.
      x = 0.5 + 0.75 * -c[2];
      y = 0.25 + 0.75 * c[1];
      z = -(6.0 + 0.75 * -c[0]);
    }
    out += "v " + std::to_string(x) + " " + std::to_string(y) + " " +
           std::to_string(z) + "\n";
  }
  return write_file(name, out + "usemtl floor_flat\nf 1 2 3 4\n"
                                "usemtl box_flat\nf 5 6 7 8\nf 10 9 12 11\n"
                                "usemtl side_flat\nf 6 10 11 7\nf 9 5 8 12\n"
                                "f 8 7 11 12\nf 9 10 6 5\n"
                                "usemtl lamp_flat\nf 13 14 15\n");
}

TEST(GlindaLibraryTest, GpuShowsTheSameAsRaster) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  write_file("glinda_shaded.mtl", "newmtl grey\nKd 0.6 0.6 0.6\n");
  write_file("glinda_shaded.obj", "mtllib glinda_shaded.mtl\nusemtl grey\n"
                                  "v -2 -1 -4\nv 2 -1 -4\nv 1 2 -7\nf 1 2 3\n");
  EXPECT_GPU(R"(
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    gpu.setBackground(-15654349); raster.setBackground(-15654349);
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 2; }
    // Inside the scene, where faces cross the near plane
    gpu.setLens(60.0, 0.5); raster.setLens(60.0, 0.5);
    gpu.setCamera(1.0, 0.5, -1.5, -0.6, -0.5); raster.setCamera(1.0, 0.5, -1.5, -0.6, -0.5);
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 3; }
    // Shading, and a file whose z is not flipped, seen from its other side
    other.setFlipZ(0);
    if (other.load(")" + dir + R"(", "glinda_shaded.obj") == 0) { return 4; }
    gpu.setCamera(0.0, 0.0, 0.0, 3.141592653589793, 0.0); raster.setCamera(0.0, 0.0, 0.0, 3.141592653589793, 0.0);
    gpu.begin(); gpu.drawMesh(other);
    if (check(raster, other)) { return 5; }
    if (raster.pixel(80, 60) == -15654349) { return 6; }
    // That side is its front, so nothing changes without the backs
    gpu.setCulling(1);
    gpu.begin(); gpu.drawMesh(other);
    if (check(raster, other)) { return 7; }
)");
}

TEST(GlindaLibraryTest, GpuCullsOnlyTheBacks) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  EXPECT_GPU(R"(
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    gpu.setCulling(1);
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 2; }
    // From behind, the single face of the lamp disappears
    gpu.setCamera(0.0, 1.0, 6.0, 3.141592653589793, 0.0); raster.setCamera(0.0, 1.0, 6.0, 3.141592653589793, 0.0);
    gpu.begin(); gpu.drawMesh(model);
    raster.begin(); raster.drawMesh(model);
    if (differences(raster) < 200) { return 3; }
    gpu.setCulling(0);
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 4; }
)");
}

TEST(GlindaLibraryTest, GpuMovesTurnsAndScalesModels) {
  write_scene("glinda_gpu.obj", false);
  std::string dir = write_scene("glinda_gpu_moved.obj", true);
  EXPECT_GPU(R"(
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    if (other.load(")" + dir + R"(", "glinda_gpu_moved.obj") == 0) { return 2; }
    gpu.setCamera(0.5, 2.0, 0.0, 0.1, -0.2); raster.setCamera(0.5, 2.0, 0.0, 0.1, -0.2);
    gpu.begin();
    gpu.drawMeshAt(model, 0.5, 0.25, 6.0, 1.5707963267948966, 0.75);
    if (check(raster, other)) { return 3; }
    // Two in one picture hide each other by distance, not by order
    gpu.setCamera(0.5, 2.0, -6.0, 0.1, -0.2); raster.setCamera(0.5, 2.0, -6.0, 0.1, -0.2);
    gpu.begin();
    gpu.drawMesh(model);
    gpu.drawMeshAt(model, 0.5, 0.25, 6.0, 1.5707963267948966, 0.75);
    raster.begin();
    raster.drawMesh(other);
    raster.drawMesh(model);
    if (differences(raster) > 20) { return 4; }
    // Nothing is drawn with a scale of 0
    gpu.begin();
    gpu.drawMeshAt(model, 0.5, 0.25, 6.0, 0.0, 0.0);
    raster.begin();
    if (differences(raster) != 0) { return 5; }
)");
}

TEST(GlindaLibraryTest, GpuFollowsReloadsAndFreesLists) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  write_scene("glinda_gpu_moved.obj", true);
  EXPECT_GPU(R"(
    gpu.setCamera(0.5, 2.0, -6.0, 0.1, -0.2); raster.setCamera(0.5, 2.0, -6.0, 0.1, -0.2);
    model.load(")" + dir + R"(", "glinda_gpu.obj");
    gpu.begin(); gpu.drawMesh(model); gpu.drawMesh(model);
    if (gpu.meshes.length != 1) { return 1; }
    model.load(")" + dir + R"(", "glinda_gpu_moved.obj");
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 2; }
    if (gpu.meshes.length != 1) { return 3; }
    let list: int = gpu.meshes[0].list;
    if (glIsList(list) == 0) { return 4; }
    gpu.release(model);
    gpu.release(model);
    if (glIsList(list) != 0) { return 5; }
    gpu.drawMesh(model);
    gpu.present();
    gpu.close();
    if (gpu.meshes.length != 0) { return 6; }
    if (SDL_GL_GetCurrentContext() != pointer.null) { return 7; }
    if (SDL_WasInit(32) != 0) { return 8; }
    // Closed: nothing happens
    gpu.close(); gpu.begin(); gpu.drawMesh(model); gpu.present();
    if (gpu.open("again") == 0) { return 9; }
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 10; }
)");
}

// Reads the window with 2D on it, and compares it with what it should show.
static const char *const kOverlayView = R"(
class View {
    var ren: pointer; var pixels: pointer; var first: pointer;
    constructor(ren: pointer) {
        this.ren = ren; this.pixels = calloc(160 * 120, 4); this.first = calloc(160 * 120, 4);
    }
}
impl View {
    // 372645892: SDL_PIXELFORMAT_ARGB8888
    func read() -> int { return SDL_RenderReadPixels(this.ren, null, 372645892, this.pixels, 640); }
    func keep() { memcpy(this.first, this.pixels, 76800); }
    func changed() -> int { return memcmp(this.first, this.pixels, 76800) != 0; }
    func at(x: int, y: int) -> int {
        let p: pointer = this.pixels;
        var c: int = 0;
        if (p == null) { return -1; }
        memcpy(&c, p + (((y * 160) + x) * 4), 4);
        return ((c % 16777216) + 16777216) % 16777216;
    }
    func want(raster: GlindaRaster, x: int, y: int) -> int {
        return ((raster.pixel(x, y) % 16777216) + 16777216) % 16777216;
    }
    // Pixels from (x, y) to (right, bottom) that are not as the 3D picture.
    func covered(raster: GlindaRaster, x: int, y: int, right: int, bottom: int) -> int {
        var n: int = 0; var i: int = 0;
        while (y < bottom) {
            i = x;
            while (i < right) { if (this.at(i, y) != this.want(raster, i, y)) { n = n + 1; } i = i + 1; }
            y = y + 1;
        }
        return n;
    }
}
)";

TEST(GlindaLibraryTest, GpuKeeps2DAndTextOverThePicture) {
  std::string font = test_font();
  if (font.empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  std::string dir = write_scene("glinda_gpu.obj", false);
  EXPECT_GPU(R"(
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    let text: GlindaText = GlindaText();
    text.addFont("body", ")" + font + R"(");
    if (text.open() == 0) { return 2; }
    let ren: pointer = gpu.overlay();
    if (ren == pointer.null) { return 3; }
    if (gpu.overlay() != ren) { return 4; }
    let view: View = View(ren);
    var i: int = 0; var x: int = 0; var bad: int = 0; var c: int = 0; var w: int = 0;
    gpu.setVsync(0);
    gpu.setBackground(-15654349); raster.setBackground(-15654349);
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    SDL_SetRenderDrawBlendMode(ren, 1);
    while (i < 200) {
        gpu.begin();
        gpu.drawMesh(model);
        SDL_SetRenderDrawColor(ren, 200, 30, 40, 255);
        box(ren, 10, 5, 40, 20);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 128);
        box(ren, 60, 50, 50, 30);
        text.draw(ren, 10, 90, "Hello", "body", 20, 255, 255, 255, 0);
        // Outside the window: textures come and go while 3D is drawn
        text.draw(ren, 400, 0, words(i), "body", 12, 255, 255, 255, 0);
        // The display list is made again with 2D on its way
        if ((i % 50) == 49) { gpu.release(model); }
        if (view.read() != 0) { return 5; }
        if (i == 0) { view.keep(); }
        if (view.changed()) { printf("frame %d changed\n", i); return 6; }
        gpu.present();
        i = i + 1;
    }
    raster.begin(); raster.drawMesh(model);
    // Around the shapes the 3D picture is as without them
    if (view.covered(raster, 0, 25, 160, 50) > 10) { return 7; }
    if (view.covered(raster, 0, 80, 160, 90) > 10) { return 8; }
    if (view.covered(raster, 110, 0, 160, 120) > 10) { return 9; }
    // Opaque, half transparent, text
    if (view.at(10, 5) != 13114920) { return 10; }
    if (view.at(49, 24) != 13114920) { return 11; }
    x = 60;
    while (x < 110) {
        c = view.at(x, 65) % 256; w = view.want(raster, x, 65) % 256;
        if (((c * 2) > (w + 3)) + ((c * 2) < (w - 3))) { bad = bad + 1; }
        x = x + 1;
    }
    if (bad > 2) { return 12; }
    c = view.covered(raster, 10, 90, 80, 120);
    if ((c < 50) + (c > 1000)) { return 13; }
    // 3D may also be drawn over 2D, and the order of the calls counts
    gpu.begin();
    SDL_SetRenderDrawColor(ren, 200, 30, 40, 255);
    box(ren, 0, 0, 160, 120);
    gpu.drawMesh(model);
    view.read();
    // The red box shows only where the picture is empty
    bad = 0; i = 0;
    while (i < 19200) {
        w = view.want(raster, i % 160, i / 160);
        if (w == 1122867) { w = 13114920; } else { x = x + 1; }
        if (view.at(i % 160, i / 160) != w) { bad = bad + 1; }
        i = i + 1;
    }
    if (bad > 20) { return 14; }
    if (x < 2000) { return 15; }
    if (glGetError() != 0) { return 16; }
)",
             std::string("import \"frameworks/glinda/text.dorothy\";") + kOverlayView + R"(
func box(ren: pointer, x: int, y: int, w: int, h: int) {
    var rect: int[4];
    rect[0] = x; rect[1] = y; rect[2] = w; rect[3] = h;
    SDL_RenderFillRect(ren, rect);
}
func words(n: int) -> string {
    var out: string = "a";
    while (n > 0) { if ((n % 2) == 1) { out = out + "b"; } else { out = out + "c"; } n = n / 2; }
    return out;
}
)",
             true);
}

// An app with one component that draws 3D and one that only knows SDL_Renderer.
TEST(GlindaLibraryTest, GpuWindowRunsAnApp) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  EXPECT_GPU(R"(
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    raster.begin(); raster.drawMesh(model);
    let app: GlindaApp = GlindaApp(160, 120);
    if (app.useWindow(gpu.window, pointer.null) != 1) { return 2; }
    if (app.useWindow(gpu.window, gpu.overlay()) != 0) { return 3; }
    let world: World = World(gpu, model);
    let hud: Hud = Hud(app, View(gpu.overlay()), raster);
    let entity: Entity = Entity();
    let scene: Scene = Scene();
    entity.addComponent(world);
    entity.addComponent(hud);
    scene.addEntity(entity);
    app.setScene(scene);
    app.setFrameDelay(0);
    app.run();
    if (hud.frames != 30) { return 4; }
    if (hud.bad != 0) { return 5; }
    // The app leaves the window to gpu, however often it cleans up
    app.cleanup();
    if (SDL_WasInit(32) == 0) { return 6; }
    gpu.begin(); gpu.drawMesh(model); gpu.present();
    gpu.close();
    if (SDL_WasInit(32) != 0) { return 7; }
    if (gpu.overlay() != pointer.null) { return 8; }
    // Everything works again in a new window
    if (gpu.open("again") == 0) { return 9; }
    let view: View = View(gpu.overlay());
    gpu.begin(); gpu.drawMesh(model);
    glinda_draw_rect(gpu.overlay(), 0, 0, 20, 20, 200, 30, 40, 255);
    view.read();
    if (view.at(19, 19) != 13114920) { return 10; }
    if (view.covered(raster, 20, 20, 160, 120) > 20) { return 11; }
)",
             std::string("import \"frameworks/glinda/glinda.dorothy\";") + kOverlayView + R"(
class World {
    var gpu: GlindaGpu; var model: GlindaModel;
    constructor(gpu: GlindaGpu, model: GlindaModel) { this.gpu = gpu; this.model = model; }
}
impl Component for World {
    func getName() -> string { return "World"; }
    func render(owner: Entity, ren: pointer) { this.gpu.begin(); this.gpu.drawMesh(this.model); }
}
class Hud {
    var app: GlindaApp; var view: View; var raster: GlindaRaster; var frames: int; var bad: int;
    constructor(app: GlindaApp, view: View, raster: GlindaRaster) {
        this.app = app; this.view = view; this.raster = raster; this.frames = 0; this.bad = 0;
    }
}
impl Component for Hud {
    func getName() -> string { return "Hud"; }
    func render(owner: Entity, ren: pointer) {
        glinda_draw_rect(ren, 0, 0, 160, 30, 200, 30, 40, 255);
        this.view.read();
        if (this.view.at(80, 29) != 13114920) { this.bad = this.bad + 1; }
        if (this.view.covered(this.raster, 0, 30, 160, 120) > 20) { this.bad = this.bad + 1; }
        this.frames = this.frames + 1;
        if (this.frames == 30) { this.app.stop(); }
    }
}
)");
}

// A BMP of 24 bits. Its quarters are red and green above, blue and white below.
static std::string bmp(int width, int height) {
  auto le = [](uint32_t v, int n) {
    std::string s;
    for (int i = 0; i < n; i++)
      s += static_cast<char>((v >> (8 * i)) & 255);
    return s;
  };
  std::string data;
  // The lowest row comes first, and each one fills a multiple of 4 bytes.
  for (int y = height - 1; y >= 0; y--) {
    for (int x = 0; x < width; x++) {
      bool left = x < width / 2, top = y < height / 2;
      data += le(top ? (left ? 0xff0000 : 0x00ff00)
                     : (left ? 0x0000ff : 0xffffff), 3);
    }
    data.append((4 - width * 3 % 4) % 4, '\0');
  }
  return "BM" + le(54 + data.size(), 4) + le(0, 4) + le(54, 4) + le(40, 4) +
         le(width, 4) + le(height, 4) + le(1, 2) + le(24, 2) + le(0, 4) +
         le(data.size(), 4) + le(2835, 4) + le(2835, 4) + le(0, 8) + data;
}

// Two squares side by side, seen from (0, 0, 0) with setLens(40, 0.1): one with
// the image from x = 10 to 70, and a plain one from 90 to 150, both from y = 30
// to 90. `image` is the face of the first one.
static std::string write_picture(const std::string &name,
                                 const std::string &image,
                                 const std::string &file = "glinda_pic.bmp") {
  write_file("glinda_pic.bmp", bmp(50, 38));
  write_file(name + ".mtl", "newmtl pic_flat\nKd 1 1 1\nmap_Kd " + file +
                                "\nnewmtl plain_flat\nKd 0.2 0.4 0.6\n"
                                "newmtl half_flat\nKd 0.4 0.4 0.4\nmap_Kd " +
                                file + "\n");
  return write_file(
      name + ".obj",
      "mtllib " + name + ".mtl\n"
      "v -1.75 -0.75 -1\nv -0.25 -0.75 -1\nv -0.25 0.75 -1\nv -1.75 0.75 -1\n"
      "v 0.25 -0.75 -1\nv 1.75 -0.75 -1\nv 1.75 0.75 -1\nv 0.25 0.75 -1\n"
      "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvt 2 0\nvt 2 1\nvn 0 0 1\n" +
          image + "usemtl plain_flat\nf 5/1 6/2 7/3 8/4\n");
}

// at() gives a pixel of the picture as 0xRRGGBB, counted from the upper left.
static const char *const kPixel = R"(
func at(x: int, y: int) -> int {
    var c: int = 0;
    glReadPixels(x, 119 - y, 1, 1, 32993, 5121, &c);
    return ((c % 16777216) + 16777216) % 16777216;
}
// 0 if the middles of the quarters have these colours and the plain square its own
func wrong(a: int, b: int, c: int, d: int) -> int {
    let bad: int = (at(25, 45) != a) + (at(55, 45) != b) + (at(25, 75) != c) + (at(55, 75) != d) + (at(120, 60) != 3368601);
    if (bad) { printf("%06x %06x %06x %06x %06x\n", at(25, 45), at(55, 45), at(25, 75), at(55, 75), at(120, 60)); }
    return bad + (glGetError() != 0);
}
)";

TEST(GlindaLibraryTest, GpuShowsImagesTheRightWayUp) {
  std::string dir =
      write_picture("glinda_pic1", "usemtl pic_flat\nf 1/1 2/2 3/3 4/4\n");
  write_picture("glinda_pic2",
                "usemtl pic_flat\nf -8/-6/-1 -7/-5/-1 -6/-4/-1 -5/-3/-1\n");
  // Twice from left to right, and darker by the colour of the material
  write_picture("glinda_pic3", "usemtl pic_flat\nf 1/1 2/5 3/6 4/4\n");
  write_picture("glinda_pic4", "usemtl half_flat\nf 1/1 2/2 3/3 4/4\n");
  // The image starts with its right side: 90 degrees to the left
  write_picture("glinda_pic5", "usemtl pic_flat\nf 1/4 2/1 3/2 4/3\n");
  write_picture("glinda_pic6", "usemtl half_flat\nf 1//1 2//1 3//1 4//1\n");
  EXPECT_GPU(R"(
    let dir: string = ")" + dir + R"(";
    gpu.setLens(40.0, 0.1); raster.setLens(40.0, 0.1);
    if (model.load(dir, "glinda_pic1.obj") == 0) { return 1; }
    if (gpu.loadImages(model) == 0) { return 2; }
    gpu.begin(); gpu.drawMesh(model);
    if (wrong(16711680, 65280, 255, 16777215)) { return 3; }
    // Only the front is left, which is the side that was seen
    gpu.setCulling(1);
    // v/vt/vn with negative numbers, and an image that is read when it is drawn
    if (model.load(dir, "glinda_pic2.obj") == 0) { return 4; }
    gpu.begin(); gpu.drawMesh(model);
    if (wrong(16711680, 65280, 255, 16777215)) { return 5; }
    if (gpu.loadImages(model) == 0) { return 6; }
    if (model.load(dir, "glinda_pic3.obj") == 0) { return 7; }
    gpu.begin(); gpu.drawMesh(model);
    if ((at(17, 45) != 16711680) + (at(32, 45) != 65280) + (at(47, 45) != 16711680) + (at(62, 45) != 65280)) { return 8; }
    if (model.load(dir, "glinda_pic4.obj") == 0) { return 9; }
    gpu.begin(); gpu.drawMesh(model);
    if (wrong(6684672, 26112, 102, 6710886)) { return 10; }
    if (model.load(dir, "glinda_pic5.obj") == 0) { return 11; }
    gpu.begin(); gpu.drawMesh(model);
    if (wrong(65280, 16777215, 16711680, 255)) { return 12; }
    // No vt: the colour of the material, as GlindaRaster shows it
    if (model.load(dir, "glinda_pic6.obj") == 0) { return 13; }
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 14; }
    // So are models without images after one that has them
    other.load(dir, "glinda_pic1.obj");
    gpu.begin(); gpu.drawMesh(other);
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 15; }
)",
             kPixel);
}

TEST(GlindaLibraryTest, GpuNamesImagesItCannotRead) {
  std::string dir =
      write_picture("glinda_lost", "usemtl half_flat\nf 1/1 2/2 3/3 4/4\n",
                    "no such.bmp");
  write_file("glinda_not.bmp", "\x89PNG, not a BMP file");
  write_picture("glinda_not", "usemtl half_flat\nf 1/1 2/2 3/3 4/4\n",
                "glinda_not.bmp");
  ::testing::internal::CaptureStdout();
  int code = run_gpu(R"(
    gpu.setLens(40.0, 0.1); raster.setLens(40.0, 0.1);
    // The model itself can be read, for GlindaRaster
    if (model.load(")" + dir + R"(", "glinda_lost.obj") == 0) { return 1; }
    if (gpu.loadImages(model) != 0) { return 2; }
    if (gpu.loadImages(model) != 0) { return 3; }
    gpu.begin(); gpu.drawMesh(model);
    if (check(raster, model)) { return 4; }
    if (model.load(")" + dir + R"(", "glinda_not.obj") == 0) { return 5; }
    if (gpu.loadImages(model) != 0) { return 6; }
    gpu.close();
    if (gpu.loadImages(model) != 0) { return 7; }
)");
  std::string out = ::testing::internal::GetCapturedStdout();
  if (code == 77 && !getenv("CI"))
    GTEST_SKIP() << "no OpenGL without a screen";
  EXPECT_EQ(code, 0) << out;
  std::string message = "Could not read the image " + dir + "no such.bmp: ";
  size_t at = out.find(message);
  EXPECT_NE(at, std::string::npos) << out;
  // Once, not in every frame
  EXPECT_EQ(out.find(message, at + 1), std::string::npos) << out;
  EXPECT_NE(out.find("Could not read the image " + dir + "glinda_not.bmp: "),
            std::string::npos)
      << out;
  EXPECT_NE(out.find("Images can be loaded after open()"), std::string::npos)
      << out;
}

// SDL_Renderer has textures of its own, in the same window.
TEST(GlindaLibraryTest, GpuKeepsImagesApartFrom2D) {
  std::string dir =
      write_picture("glinda_pic1", "usemtl pic_flat\nf 1/1 2/2 3/3 4/4\n");
  EXPECT_GPU(R"(
    let dir: string = ")" + dir + R"(";
    let ren: pointer = gpu.overlay();
    if (ren == pointer.null) { return 1; }
    let view: View = View(ren);
    let image: pointer = SDL_LoadBMP_RW(SDL_RWFromFile(dir + "glinda_pic.bmp", "rb"), 1);
    if (image == null) { return 2; }
    let sprite: pointer = SDL_CreateTextureFromSurface(ren, image);
    var rect: int[4];
    var i: int = 0;
    rect[0] = 30; rect[1] = 100; rect[2] = 50; rect[3] = 16;
    SDL_SetTextureColorMod(sprite, 128, 128, 128);
    gpu.setLens(40.0, 0.1); gpu.setVsync(0);
    model.load(dir, "glinda_pic1.obj");
    while (i < 60) {
        gpu.begin();
        // 2D before and after the 3D picture, and images that are read in between
        SDL_RenderCopy(ren, sprite, null, rect);
        if ((i % 20) == 10) { gpu.release(model); }
        gpu.drawMesh(model);
        SDL_SetRenderDrawColor(ren, 200, 30, 40, 255);
        SDL_RenderDrawLine(ren, 0, 2, 159, 2);
        if (view.read() != 0) { return 3; }
        if (i == 0) { view.keep(); }
        if (view.changed()) { printf("frame %d changed\n", i); return 4; }
        gpu.present();
        i = i + 1;
    }
    if (view.at(25, 45) != 16711680) { return 5; }
    if (view.at(55, 45) != 65280) { return 6; }
    if (view.at(25, 75) != 255) { return 7; }
    if (view.at(55, 75) != 16777215) { return 8; }
    if (view.at(120, 60) != 3368601) { return 9; }
    // The sprite: the same image, half as bright
    if (view.at(40, 103) != 8388608) { return 10; }
    if (view.at(70, 112) != 8421504) { return 11; }
    if (view.at(80, 2) != 13114920) { return 12; }
    // Textures go with the model
    let texture: int = gpu.meshes[0].textures[0];
    gpu.begin();
    if (glIsTexture(texture) == 0) { return 13; }
    gpu.release(model);
    if (glIsTexture(texture) != 0) { return 14; }
    if (glGetError() != 0) { return 15; }
)",
             kOverlayView);
}

static const char *const kLight = R"(
import "frameworks/glinda/light.dorothy";
func far(a: int, b: int) -> int {
    var x: int = (a % 16777216) + 16777216; var y: int = (b % 16777216) + 16777216;
    var i: int = 0;
    while (i < 3) {
        if (abs((x % 256) - (y % 256)) > 1) { return 1; }
        x = x / 256; y = y / 256;
        i = i + 1;
    }
    return 0;
}
// 0 if the picture is the one of `raster`. Single precision may change a colour by
// 1, and the edges of the triangles may be one pixel away.
func unlike(raster: GlindaRaster, model: GlindaModel) -> int {
    let pixels: pointer = calloc(160 * 120, 4);
    var x: int = 0; var y: int = 0; var got: int = 0; var n: int = 0;
    raster.begin(); raster.drawMesh(model);
    if (pixels == null) { return 1; }
    glReadPixels(0, 0, 160, 120, 32993, 5121, pixels);
    while (y < 120) {
        x = 0;
        while (x < 160) {
            memcpy(&got, pixels + ((((119 - y) * 160) + x) * 4), 4);
            n = n + far(got, raster.pixel(x, y));
            x = x + 1;
        }
        y = y + 1;
    }
    free(pixels);
    if (n > 20) { printf("%d pixels differ\n", n); return 1; }
    n = glGetError();
    if (n != 0) { printf("OpenGL error %d\n", n); }
    return n != 0;
}
)";

TEST(GlindaLibraryTest, GpuLightShowsTheSameAsRaster) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  EXPECT_GPU(R"(
    let light: GlindaGpuLight = GlindaGpuLight(gpu);
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    if (light.open() != 1) { return 2; }
    gpu.setBackground(-15654349); raster.setBackground(-15654349);
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    // The first settings: as without a shader
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 3; }
    // The lamp alone, in colour and not in the middle
    light.setAmbient(0.0, 0.0); raster.setAmbient(0.0, 0.0);
    light.setLamp(7.0, 3.0, 1.0, 0.8, 0.5); raster.setLamp(7.0, 3.0, 1.0, 0.8, 0.5);
    light.setSpotlight(70.0, 50.0, 60.0, 35.0, 0.0); raster.setSpotlight(70.0, 50.0, 60.0, 35.0, 0.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 4; }
    if (raster.pixel(70, 50) == -15654349) { return 5; }
    // Ambient light and glow
    light.setAmbient(0.3, 2.0); raster.setAmbient(0.3, 2.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 6; }
    // Haze, below its limit and at it
    light.setHaze(0.06, 0.9, 30.0, 60.0, 90.0); raster.setHaze(0.06, 0.9, 30.0, 60.0, 90.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 7; }
    light.setHaze(0.5, 0.7, 30.0, 60.0, 90.0); raster.setHaze(0.5, 0.7, 30.0, 60.0, 90.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 8; }
    // Scattered light and grain
    light.setScatter(0.12, 90.0); raster.setScatter(0.12, 90.0);
    light.setSpotlight(70.0, 50.0, 60.0, 35.0, 9.0); raster.setSpotlight(70.0, 50.0, 60.0, 35.0, 9.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 9; }
    // It stays on, also across the near plane
    gpu.setLens(60.0, 0.5); raster.setLens(60.0, 0.5);
    gpu.setCamera(1.0, 0.5, -1.5, -0.6, -0.5); raster.setCamera(1.0, 0.5, -1.5, -0.6, -0.5);
    gpu.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 10; }
    // A radius of 0 turns the spotlight off
    light.setSpotlight(70.0, 50.0, 0.0, 35.0, 9.0); raster.setSpotlight(70.0, 50.0, 0.0, 35.0, 9.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 11; }
    // Plain colours again after end()
    light.end();
    gpu.begin(); gpu.drawMesh(model);
    if (unlike(raster, model) == 0) { return 12; }
    raster.setAmbient(1.0, 1.0); raster.setHaze(0.0, 1.0, 0.0, 0.0, 0.0); raster.setLamp(10.0, 1.65, 1.0, 1.0, 1.0);
    if (unlike(raster, model)) { return 13; }
    // The shader goes with the window, and open() makes a new one
    gpu.close();
    light.begin(); light.end(); light.close();
    if (gpu.open("again") == 0) { return 14; }
    light.begin();
    gpu.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 15; }
    light.setAmbient(0.5, 1.0); raster.setAmbient(0.5, 1.0);
    light.setHaze(0.0, 1.0, 0.0, 0.0, 0.0); light.setLamp(10.0, 1.65, 1.0, 1.0, 1.0);
    if (light.open() != 1) { return 16; }
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (unlike(raster, model)) { return 17; }
    light.close();
)",
             kLight);
}

// The spotlight keeps its place in the picture when the window has another size.
TEST(GlindaLibraryTest, GpuLightFollowsTheSizeOfTheWindow) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  EXPECT_GPU(R"(
    let light: GlindaGpuLight = GlindaGpuLight(gpu);
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    if (light.open() != 1) { return 2; }
    // Without a screen, OpenGL has no more pixels than at first
    SDL_SetWindowSize(gpu.window, 80, 60);
    // The floor from above
    gpu.setCamera(0.0, 3.0, 0.0, 0.0, -1.5707963267948966);
    light.setAmbient(0.0, 0.0);
    light.setSpotlight(40.0, 30.0, 12.0, 12.0, 0.0);
    gpu.begin(); light.begin(); gpu.drawMesh(model);
    if (bright(20, 15) == 0) { return 3; }
    if (bright(16, 15) == 0) { return 4; }
    if (bright(20, 19) == 0) { return 5; }
    if (bright(12, 15) + bright(28, 15) + bright(20, 7) + bright(20, 23) + bright(40, 30)) { return 6; }
    light.end();
    gpu.begin(); gpu.drawMesh(model);
    if (bright(12, 15) * bright(28, 15) * bright(20, 7) * bright(20, 23) * bright(40, 30) == 0) { return 7; }
)",
             std::string(kLight) + R"(
func bright(x: int, y: int) -> int {
    var c: int = 0;
    glReadPixels(x, 59 - y, 1, 1, 32993, 5121, &c);
    return (c % 16777216) != 0;
}
)");
}

TEST(GlindaLibraryTest, GpuLightKeepsImagesAnd2D) {
  std::string dir =
      write_picture("glinda_pic1", "usemtl pic_flat\nf 1/1 2/2 3/3 4/4\n");
  write_file("glinda_glow.mtl", "newmtl glow_flat\nKd 0.4 0.4 0.4\nKe 0.2 0.2 0.2\n"
                                "map_Kd glinda_pic.bmp\n");
  write_file("glinda_glow.obj",
             "mtllib glinda_glow.mtl\nusemtl glow_flat\n"
             "v -1.75 -0.75 -1\nv -0.25 -0.75 -1\nv -0.25 0.75 -1\nv -1.75 0.75 -1\n"
             "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nf 1/1 2/2 3/3 4/4\n");
  EXPECT_GPU(R"(
    let dir: string = ")" + dir + R"(";
    let light: GlindaGpuLight = GlindaGpuLight(gpu);
    let ren: pointer = gpu.overlay();
    if (ren == pointer.null) { return 1; }
    // 2D has just been drawn, in the other context
    SDL_RenderClear(ren);
    if (light.open() != 1) { return 2; }
    let view: View = View(ren);
    var i: int = 0;
    gpu.setLens(40.0, 0.1); gpu.setVsync(0);
    light.setAmbient(0.5, 1.0);
    model.load(dir, "glinda_pic1.obj");
    while (i < 60) {
        gpu.begin();
        light.begin();
        glinda_box(ren, 30, 100, 50, 16);
        if ((i % 20) == 10) { gpu.release(model); }
        gpu.drawMesh(model);
        glinda_box(ren, 0, 2, 160, 1);
        if (view.read() != 0) { return 3; }
        if (i == 0) { view.keep(); }
        if (view.changed()) { printf("frame %d changed\n", i); return 4; }
        gpu.present();
        i = i + 1;
    }
    // Half as bright as the image; the light leaves 2D alone
    if (view.at(25, 45) != 8323072) { return 5; }
    if (view.at(55, 45) != 32512) { return 6; }
    if (view.at(25, 75) != 127) { return 7; }
    if (view.at(55, 75) != 8355711) { return 8; }
    if (view.at(120, 60) != 1651532) { return 9; }
    if (view.at(40, 103) != 13114920) { return 10; }
    if (view.at(80, 2) != 13114920) { return 11; }
    // 102 * (0.5 * 1 + 1)
    other.load(dir, "glinda_glow.obj");
    light.setAmbient(1.0, 1.0);
    gpu.begin(); light.begin(); gpu.drawMesh(other);
    view.read();
    if (view.at(25, 45) != 10027008) { return 12; }
    gpu.useContext();
    if (glGetError() != 0) { return 13; }
)",
             std::string(kLight) + kOverlayView + R"(
func glinda_box(ren: pointer, x: int, y: int, w: int, h: int) {
    var rect: int[4];
    rect[0] = x; rect[1] = y; rect[2] = w; rect[3] = h;
    SDL_SetRenderDrawColor(ren, 200, 30, 40, 255);
    SDL_RenderFillRect(ren, rect);
}
)");
}

TEST(GlindaLibraryTest, GpuLightShowsWhyAShaderIsRefused) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  ::testing::internal::CaptureStdout();
  int code = run_gpu(R"(
    let light: GlindaGpuLight = GlindaGpuLight(gpu);
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    light.setAmbient(0.1, 0.0);
    light.setShaders("", "void main() { gl_FragColor = no_such_name; }");
    if (light.open() != 0) { return 2; }
    // Everything goes on without the light
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    gpu.begin(); light.begin(); gpu.drawMesh(model); light.end();
    if (unlike(raster, model)) { return 3; }
    // Each half is right, but they do not fit together
    light.setShaders("varying vec2 a; void main() { a = vec2(0.0); gl_Position = ftransform(); }",
                     "varying vec4 a; void main() { gl_FragColor = a; }");
    if (light.open() != 0) { return 4; }
    light.setShaders("", "");
    if (light.open() != 1) { return 5; }
    light.close();
    gpu.close();
    if (light.open() != 0) { return 6; }
)",
                     kLight);
  std::string out = ::testing::internal::GetCapturedStdout();
  if (code == 77 && !getenv("CI"))
    GTEST_SKIP() << "no OpenGL without a screen";
  EXPECT_EQ(code, 0) << out;
  size_t at = out.find("Glinda: OpenGL refused the fragment shader:\n");
  ASSERT_NE(at, std::string::npos) << out;
  EXPECT_NE(out.find("no_such_name", at), std::string::npos) << out;
  EXPECT_NE(out.find("Glinda: OpenGL refused the program shader:\n"), std::string::npos) << out;
  EXPECT_NE(out.find("The light can be opened after the window"), std::string::npos) << out;
}

#ifndef __APPLE__
// Mesa can pretend to be older than it is.
TEST(GlindaLibraryTest, GpuDrawsWithoutTheLightWhereShadersAreMissing) {
  std::string dir = write_scene("glinda_gpu.obj", false);
  setenv("MESA_GL_VERSION_OVERRIDE", "1.4", 1);
  ::testing::internal::CaptureStdout();
  int code = run_gpu(R"(
    let light: GlindaGpuLight = GlindaGpuLight(gpu);
    if (atoi(glGetString(7938)) >= 2) { return 78; }
    // SDL asks such a version for something it does not know
    glGetError();
    if (model.load(")" + dir + R"(", "glinda_gpu.obj") == 0) { return 1; }
    light.setAmbient(0.1, 0.0);
    if (light.open() != 0) { return 2; }
    gpu.setCamera(0.7, 1.5, -6.0, -0.1, -0.2); raster.setCamera(0.7, 1.5, -6.0, -0.1, -0.2);
    gpu.begin(); light.begin(); gpu.drawMesh(model); light.end(); light.close();
    if (unlike(raster, model)) { return 3; }
)",
                     kLight);
  std::string out = ::testing::internal::GetCapturedStdout();
  unsetenv("MESA_GL_VERSION_OVERRIDE");
  if ((code == 77 || code == 78) && !getenv("CI"))
    GTEST_SKIP() << "no OpenGL that can be made older";
  EXPECT_EQ(code, 0) << out;
  EXPECT_NE(out.find(" has no shaders; models are drawn without the light\n"), std::string::npos) << out;
}
#endif

TEST(GlindaLibraryTest, GpuReportsMissingOpenGL) {
  setenv("SDL_VIDEODRIVER", "dummy", 1);
  ::testing::internal::CaptureStdout();
  int code = run_dorothy(R"(
import "frameworks/glinda/gpu.dorothy";
func main() -> int {
    let gpu: GlindaGpu = GlindaGpu(160, 120);
    let model: GlindaModel = GlindaModel();
    if (gpu.open("test") != 0) { return 1; }
    gpu.begin(); gpu.drawMesh(model); gpu.setVsync(0); gpu.present(); gpu.close();
    if (SDL_WasInit(32) != 0) { return 2; }
    if (gpu.overlay() != pointer.null) { return 3; }
    return 0;
}
)",
                         false, kOpenGL);
  std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_EQ(code, 0);
  EXPECT_NE(out.find("Glinda: Failed to create a window for OpenGL: "),
            std::string::npos)
      << out;
}

static std::string wav(int rate, int channels, int frames) {
  auto le = [](uint32_t v, int n) {
    std::string s;
    for (int i = 0; i < n; i++)
      s += static_cast<char>((v >> (8 * i)) & 255);
    return s;
  };
  std::string data;
  for (int i = 0; i < frames * channels; i++)
    data += le(16384, 2);
  return "RIFF" + le(36 + data.size(), 4) + "WAVEfmt " + le(16, 4) + le(1, 2) +
         le(channels, 2) + le(rate, 4) + le(rate * channels * 2, 4) +
         le(channels * 2, 2) + le(16, 2) + "data" + le(data.size(), 4) + data;
}

TEST(GlindaLibraryTest, AudioMixesAndPans) {
  std::string dir = write_file("glinda_test.wav", wav(44100, 2, 4410));
  setenv("SDL_AUDIODRIVER", "dummy", 1);
  EXPECT_EQ(run_dorothy(R"(
import "string.h";
import "frameworks/glinda/audio.dorothy";
class Peek {
}
impl Peek {
    func at(audio: GlindaAudio, i: int) -> double {
        let out: pointer = audio.output;
        var f: float = 0.0; var v: double = 0.0;
        if (out == null) { return 0.0; }
        memcpy(&f, out + (i * 4), 4);
        v = f;
        return v;
    }
}
class Hum { var calls: int; constructor() { this.calls = 0; } }
impl GlindaAmbient for Hum {
    func fill(audio: GlindaAudio, bus: pointer, frames: int) {
        var i: int = 0; var v: double = 0.25;
        this.calls = this.calls + 1;
        if (bus == pointer.null) { return 0; }
        while (i < (frames * 2)) { memcpy(bus + (i * 8), &v, 8); i = i + 1; }
    }
}
func main() -> int {
    let hum: Hum = Hum();
    var a: GlindaAudio = GlindaAudio();
    let p: Peek = Peek();
    // Without a device nothing plays and nothing breaks.
    a.play("bell", 0.0);
    a.pump();
    if (a.open() == 0) { return 1; }
    if (a.loadWav("bell", ")" + dir + R"(glinda_test.wav") == 0) { return 2; }
    if (a.loadWav("none", "/nonexistent.wav")) { return 3; }
    // 44.1 kHz stereo becomes 22.05 kHz mono
    if (a.lengths[0] != 2205) { return 4; }
    a.addImpact("knock", 470.0, 20.0, 0.01, 0.5, 1.0, 3);
    a.play("nothing", 0.0);
    if (a.playing() != 0) { return 5; }
    a.play("bell", 1.0);
    a.mix(1000);
    if (p.at(a, 1001) < 0.4) { return 6; }
    if (p.at(a, 1000) > (p.at(a, 1001) * 0.5)) { return 7; }
    a.play("knock", 0.0);
    if (a.playing() != 2) { return 8; }
    a.mix(2000);
    if (a.playing() != 0) { return 9; }
    a.play("bell", 0.0);
    a.stop("bell");
    if (a.playing() != 0) { return 10; }
    a.mix(1000);
    if (p.at(a, 500) != 0.0) { return 11; }
    a.setAmbient(hum);
    a.mix(1000);
    if (hum.calls != 1) { return 12; }
    if (p.at(a, 500) < 0.1) { return 13; }
    a.pump();
    a.close();
    return 0;
}
)"),
            0);
}

TEST(GlindaLibraryTest, TextIsCachedAndDrawn) {
  std::string font = test_font();
  if (font.empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  EXPECT_EQ(run_dorothy(R"(
import "string.h";
import "frameworks/glinda/text.dorothy";
func ink(surface: pointer) -> int {
    var pixels: pointer = pointer.null; var i: int = 0; var n: int = 0; var px: int = 0;
    if (surface == null) { return 0; }
    memcpy(&pixels, surface + 32, 8);
    if (pixels == null) { return 0; }
    while (i < 6400) { memcpy(&px, pixels + (i * 4), 4); if ((px % 256) != 0) { n = n + 1; } i = i + 1; }
    return n;
}
func cached(t: GlindaText) -> int {
    let surfaces: Array<pointer> = t.surfaces; var i: int = 0; var n: int = 0;
    while (i < surfaces.length) { if (surfaces[i] != pointer.null) { n = n + 1; } i = i + 1; }
    return n;
}
func main() -> int {
    let t: GlindaText = GlindaText();
    let surface: pointer = SDL_CreateRGBSurfaceWithFormat(0, 160, 40, 32, 372645892);
    let ren: pointer = SDL_CreateSoftwareRenderer(surface);
    t.addFont("body", ")" + font + R"(");
    if (t.open() == 0) { return 1; }
    if (t.fontIndex("none") != -1) { return 2; }
    t.draw(ren, 4, 4, "Hello", "none", 20, 255, 255, 255, 0);
    if (ink(surface) != 0) { return 3; }
    t.draw(ren, 4, 4, "Hello", "body", 20, 255, 255, 255, 0);
    SDL_RenderFlush(ren);
    if (ink(surface) < 50) { return 4; }
    if (cached(t) != 1) { return 7; }
    t.draw(ren, 80, 4, "Hello", "body", 20, 255, 0, 0, 1);
    if (cached(t) != 1) { return 5; }
    t.draw(ren, 80, 4, "Hello", "body", 21, 255, 0, 0, 2);
    if (cached(t) != 2) { return 6; }
    return 0;
}
)",
                        true),
            0);
}

// One GlindaText draws with several SDL_Renderers, also with one made after another was
// destroyed. That one often gets the address of the old one; the loop goes on until it does.
TEST(GlindaLibraryTest, TextIsDrawnWithEveryRenderer) {
  std::string font = test_font();
  if (font.empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  EXPECT_EQ(run_dorothy(R"(
import "stdio.h";
import "string.h";
import "frameworks/glinda/text.dorothy";
func canvas() -> pointer { return SDL_CreateRGBSurfaceWithFormat(0, 160, 40, 32, 372645892); }
// Draws "Hello" and returns the sum of the pixels
func drawn(t: GlindaText, ren: pointer, surface: pointer) -> long {
    var pixels: pointer = pointer.null; var i: int = 0; var sum: long = 0; var px: int = 0;
    if (surface == null) { return 0; }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    t.draw(ren, 4, 4, "Hello", "body", 20, 255, 255, 255, 0);
    SDL_RenderFlush(ren);
    memcpy(&pixels, surface + 32, 8);
    if (pixels == null) { return 0; }
    while (i < 6400) { memcpy(&px, pixels + (i * 4), 4); sum = sum + (((px % 256) + 256) % 256); i = i + 1; }
    return sum;
}
func main() -> int {
    let t: GlindaText = GlindaText();
    let a: pointer = canvas(); let b: pointer = canvas();
    let first: pointer = SDL_CreateSoftwareRenderer(a);
    let second: pointer = SDL_CreateSoftwareRenderer(b);
    var old: pointer = pointer.null; var ren: pointer = pointer.null;
    var want: long = 0; var i: int = 0; var reused: int = 0;
    t.addFont("body", ")" + font + R"(");
    if (t.open() == 0) { return 1; }
    want = drawn(t, first, a);
    if (want < 5000) { return 2; }
    if (drawn(t, second, b) != want) { return 3; }
    if (drawn(t, first, a) != want) { return 4; }
    SDL_DestroyRenderer(first);
    if (drawn(t, second, b) != want) { return 5; }
    old = second;
    while (i < 100 && reused < 3) {
        SDL_DestroyRenderer(old);
        ren = SDL_CreateSoftwareRenderer(a);
        if (ren == old) { reused = reused + 1; }
        if (drawn(t, ren, a) != want) { return 6; }
        old = ren;
        i = i + 1;
    }
    if (reused == 0) { printf("no SDL_Renderer had the address of an earlier one\n"); }
    return 0;
}
)",
                        true),
            0);
}

// The same for a window that is closed and opened again.
TEST(GlindaLibraryTest, TextIsDrawnAfterTheWindowIsOpenedAgain) {
  std::string font = test_font();
  if (font.empty())
    GTEST_SKIP() << "SDL2_ttf or a test font is not installed";
  EXPECT_GPU(R"(
    let text: GlindaText = GlindaText();
    var i: int = 0; var x: int = 0; var y: int = 0; var ink: int = 0;
    text.addFont("body", ")" + font + R"(");
    if (text.open() == 0) { return 1; }
    while (i < 3) {
        let ren: pointer = gpu.overlay();
        if (ren == pointer.null) { return 2; }
        let view: View = View(ren);
        gpu.setBackground(0);
        gpu.begin();
        text.draw(ren, 10, 10, "Hello", "body", 20, 255, 255, 255, 0);
        if (view.read() != 0) { return 3; }
        ink = 0; y = 0;
        while (y < 40) { x = 0; while (x < 100) { if ((view.at(x, y) % 256) != 0) { ink = ink + 1; } x = x + 1; } y = y + 1; }
        if (ink < 50) { printf("window %d: %d\n", i, ink); return 4; }
        gpu.present();
        gpu.close();
        if (gpu.open("again") == 0) { return 5; }
        i = i + 1;
    }
)",
             std::string("import \"frameworks/glinda/text.dorothy\";") + kOverlayView, true);
}

// Runs an app that sends itself one event in frame 2 and calls stop() in frame 6.
// Frame 3 reads the event, and is still drawn when the event ends the app.
// `setup` changes the app before it runs. Returns the number of frames that ran
// plus 10 for each call of the close handler, or 99 if SDL could not start.
static int run_app(const std::string &setup, int event_type, int keycode) {
  setenv("SDL_VIDEODRIVER", "dummy", 1);
  return run_dorothy(R"(
import "frameworks/glinda/glinda.dorothy";
class Driver {
    var app: GlindaApp; var frames: int; var asked: int;
    constructor(app: GlindaApp) { this.app = app; this.frames = 0; this.asked = 0; }
}
impl Component for Driver {
    func getName() -> string { return "Driver"; }
    func update(owner: Entity) {
        this.frames = this.frames + 1;
        if (this.frames == 2) {
            var event: int[24];
            memset(event, 0, 96);
            event[0] = )" + std::to_string(event_type) + R"(;
            event[5] = )" + std::to_string(keycode) + R"(;
            SDL_PushEvent(event);
        }
        if (this.frames == 6) { this.app.stop(); }
    }
}
class Answer {
    var driver: Driver; var allow: int; var stops: int;
    constructor(driver: Driver, allow: int, stops: int) {
        this.driver = driver; this.allow = allow; this.stops = stops;
    }
}
impl GlindaCloseHandler for Answer {
    func allowsClose(app: GlindaApp) -> int {
        this.driver.asked = this.driver.asked + 1;
        if (this.stops == 1) { app.stop(); }
        return this.allow;
    }
}
func main() -> int {
    let app: GlindaApp = GlindaApp(64, 48);
    if (app.initSDL("test") != 0) { return 99; }
    app.setFrameDelay(0);
    let driver: Driver = Driver(app);
    let e: Entity = Entity();
    e.addComponent(driver);
    let scene: Scene = Scene();
    scene.addEntity(e);
    app.setScene(scene);
    )" + setup + R"(
    app.run();
    return driver.frames + (driver.asked * 10);
}
)");
}

static const int kSdlQuit = 256, kSdlKeyDown = 768, kEsc = 27;

TEST(GlindaLibraryTest, EscAndCloseEndTheAppByDefault) {
  EXPECT_EQ(run_app("", kSdlKeyDown, kEsc), 3);
  EXPECT_EQ(run_app("", kSdlQuit, 0), 3);
  EXPECT_EQ(run_app("", kSdlKeyDown, 'a'), 6);
}

TEST(GlindaLibraryTest, EscCanBeLeftToTheApp) {
  EXPECT_EQ(run_app("app.setQuitOnEscape(0);", kSdlKeyDown, kEsc), 6);
  EXPECT_EQ(run_app("app.setQuitOnEscape(0);", kSdlQuit, 0), 3);
  EXPECT_EQ(run_app("app.setQuitOnEscape(0); app.setQuitOnEscape(1);",
                    kSdlKeyDown, kEsc), 3);
}

TEST(GlindaLibraryTest, CloseHandlerDecidesWhetherToEnd) {
  EXPECT_EQ(run_app("app.setCloseHandler(Answer(driver, 0, 0));", kSdlQuit, 0), 16);
  EXPECT_EQ(run_app("app.setCloseHandler(Answer(driver, 1, 0));", kSdlQuit, 0), 13);
  // stop() inside the handler wins over its answer.
  EXPECT_EQ(run_app("app.setCloseHandler(Answer(driver, 0, 1));", kSdlQuit, 0), 13);
  // The handler is not asked about Esc.
  EXPECT_EQ(run_app("app.setCloseHandler(Answer(driver, 0, 0));", kSdlKeyDown, kEsc), 3);
}

// Removing an Entity that has components from a Scene frees both: a component
// is given its entity when it is called, and does not keep it.
TEST(GlindaLibraryTest, EntityWithComponentsIsFreedWhenRemoved) {
  EXPECT_EQ(run_dorothy(R"(
import "frameworks/glinda/glinda.dorothy";
class Probe { }
impl Component for Probe {
    func getName() -> string { return "Probe"; }
}
class Watcher {
    weak var entity: Entity?;
    weak var component: Probe?;
    constructor() {
        this.entity = null;
        this.component = null;
    }
}
func spawn(scene: Scene, w: Watcher) {
    var e: Entity = Entity();
    var c: Probe = Probe();
    e.addComponent(c);
    scene.addEntity(e);
    scene.addEntity(Entity());
    w.entity = e;
    w.component = c;
    return 0;
}
func despawn(scene: Scene, w: Watcher) {
    var e: Entity? = w.entity;
    if (e != null) {
        scene.removeEntity(e);
    }
    return 0;
}
func main() -> int {
    var ok: int = 0;
    var scene: Scene = Scene();
    var w: Watcher = Watcher();
    spawn(scene, w);
    scene.update();
    if (w.entity != null) { ok = ok + 1; }
    if (w.component != null) { ok = ok + 2; }
    despawn(scene, w);
    if (w.entity == null) { ok = ok + 4; }
    if (w.component == null) { ok = ok + 8; }
    if (scene.firstEntity != null) { ok = ok + 16; }
    return ok;
}
)"), 31);
}
