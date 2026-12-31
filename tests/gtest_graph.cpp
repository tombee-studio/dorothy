#include <gtest/gtest.h>
#include "../include/graph.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {
struct Drawn { int code; std::string out, err; };

// The declarations are in s.spec.dorothy, the code is in main.dorothy.
Drawn draw(const std::string &spec, const std::string &code = "", const std::set<std::string> &focus = {}) {
    auto info = ::testing::UnitTest::GetInstance()->current_test_info();
    auto dir = std::filesystem::temp_directory_path() / (std::string("dorothy_graph_") + info->name());
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "s.spec.dorothy") << spec;
    std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    GraphOptions options;
    options.focus = focus;
    std::ostringstream out, err;
    int status = run_graph((dir / "main.dorothy").string(), options, out, err);
    std::filesystem::remove_all(dir);
    return {status, out.str(), err.str()};
}
bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

const std::string kTypes = R"(
class A { var n: int; var m: int; constructor() { this.n = 0; this.m = 0; } }
class B { var a: A; constructor(a: A) { this.a = a; } }
class C { constructor() {} }
)";
} // namespace

TEST(GraphTest, DrawsUsesAndWrites) {
    auto graph = draw(kTypes + R"(
spec A { uses only none; }
spec B {
    uses only {
        A
        printf
    }
    writes {
        A.n
        A.m
    }
}
spec C { }
spec func f(b: B) { uses only B; }
)");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_EQ(graph.out, R"(flowchart LR
    n_A["A"]
    n_B["B"]
    n_C["C"]:::unrestricted
    n_f(["f"])
    n_B --> n_A
    n_f --> n_B
    n_B -. "n, m" .-> n_A
    classDef unrestricted stroke-dasharray: 5 5
)");
}

TEST(GraphTest, ExpandsStereotypes) {
    auto graph = draw(kTypes + R"(
stereotype Domain { uses only Domain; }
spec A as Domain { }
spec B as Domain {
    uses only {
        A
        C
    }
}
spec C { uses only Domain; }
)");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_TRUE(contains(graph.out, "    subgraph s_Domain[\"Domain\"]\n        n_A[\"A\"]\n        n_B[\"B\"]\n    end\n")) << graph.out;
    EXPECT_TRUE(contains(graph.out, "n_A --> n_B"));
    EXPECT_TRUE(contains(graph.out, "n_B --> n_A"));
    EXPECT_FALSE(contains(graph.out, "n_B --> n_C")); // the stereotype does not allow it
    EXPECT_TRUE(contains(graph.out, "n_C --> n_A"));
    EXPECT_TRUE(contains(graph.out, "n_C --> n_B"));
    EXPECT_FALSE(contains(graph.out, "unrestricted"));
}

TEST(GraphTest, FocusKeepsTheNeighbours) {
    const std::string specs = kTypes + "spec A { uses only none; } spec B { uses only A; } spec C { uses only B; }";
    auto graph = draw(specs, "", {"A"});
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_EQ(graph.out, "flowchart LR\n    n_A[\"A\"]\n    n_B[\"B\"]\n    n_B --> n_A\n");
    auto unknown = draw(specs, "", {"X"});
    EXPECT_EQ(unknown.code, 1);
    EXPECT_EQ(unknown.out, "");
    EXPECT_TRUE(contains(unknown.err, "'X'")) << unknown.err;
}

TEST(GraphTest, DrawsWhatIsNotImplementedOrBreaksItsSpec) {
    auto graph = draw(kTypes + "trait T { func go() -> int; } spec trait T { }"
                               "spec A { func later() -> int; } spec B { uses only none; } spec C { uses only T; }");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_TRUE(contains(graph.out, "n_T{{\"T\"}}")) << graph.out;
    EXPECT_TRUE(contains(graph.out, "n_C --> n_T"));
}

TEST(GraphTest, ReportsSyntaxErrors) {
    auto graph = draw("spec A {");
    EXPECT_EQ(graph.code, 1);
    EXPECT_EQ(graph.out, "");
    EXPECT_TRUE(contains(graph.err, "error: ")) << graph.err;
}
