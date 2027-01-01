/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// The optional Glinda modules: math, model, region, raster, gpu, text and audio.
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
static int run_gpu(const std::string &body) {
  setenv("SDL_VIDEODRIVER", "offscreen", 1);
  int code = run_dorothy(R"(
import "stdlib.h";
import "string.h";
import "frameworks/glinda/gpu.dorothy";
import "frameworks/glinda/raster.dorothy";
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
                         false, kOpenGL);
  unsetenv("SDL_VIDEODRIVER");
  return code;
}

// On CI, missing OpenGL is a failure, so that these tests cannot vanish unseen.
#define EXPECT_GPU(body)                                     \
  do {                                                       \
    int code = run_gpu(body);                                \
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

TEST(GlindaLibraryTest, GpuReportsMissingOpenGL) {
  setenv("SDL_VIDEODRIVER", "dummy", 1);
  ::testing::internal::CaptureStdout();
  int code = run_dorothy(R"(
import "frameworks/glinda/gpu.dorothy";
func main() -> int {
    let gpu: GlindaGpu = GlindaGpu(160, 120);
    let model: GlindaModel = GlindaModel();
    if (gpu.open("test") != 0) { return 1; }
    gpu.begin(); gpu.drawMesh(model); gpu.present(); gpu.close();
    if (SDL_WasInit(32) != 0) { return 2; }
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
  std::string font = ::testing::TempDir() + "missing.ttf";
  for (const char *path : {"/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf"}) {
    if (access(path, R_OK) == 0) {
      font = path;
      break;
    }
  }
  if (command_output("pkg-config --libs SDL2_ttf").empty() ||
      access(font.c_str(), R_OK) != 0)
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
    let textures: Array<pointer> = t.textures; var i: int = 0; var n: int = 0;
    while (i < textures.length) { if (textures[i] != pointer.null) { n = n + 1; } i = i + 1; }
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
