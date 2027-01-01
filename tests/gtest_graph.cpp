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

TEST(GraphTest, UsedOnlyByLimitsTheUsers) {
    auto graph = draw(kTypes + R"(
stereotype Store { used only by Service; }
stereotype Service { }
spec class A as Store { uses only none; var n: int; }
spec class B as Service { uses only A; }
spec class C { uses only A; writes A.n; }
)");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_TRUE(contains(graph.out, "n_B --> n_A")) << graph.out;
    EXPECT_FALSE(contains(graph.out, "n_C --") || contains(graph.out, "n_C -.")) << graph.out;
}

TEST(GraphTest, DrawsUsesAndWrites) {
    auto graph = draw(kTypes + R"(
spec class A { uses only none; }
spec class B {
    uses only {
        A
        printf
    }
    writes {
        A.n
        A.m
    }
}
spec class C { }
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
spec class A as Domain { }
spec class B as Domain {
    uses only {
        A
        C
    }
}
spec class C { uses only Domain; }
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
    const std::string specs = kTypes + "spec class A { uses only none; } spec class B { uses only A; } spec class C { uses only B; }";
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
                               "spec class A { func later() -> int; } spec class B { uses only none; } spec class C { uses only T; }");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_TRUE(contains(graph.out, "n_T{{\"T\"}}")) << graph.out;
    EXPECT_TRUE(contains(graph.out, "n_C --> n_T"));
}

TEST(GraphTest, DrawsTypesThatOnlyHaveASpec) {
    auto graph = draw("spec class A { var b: B; uses only B; } spec struct B { uses only none; }");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_EQ(graph.out, "flowchart LR\n    n_A[\"A\"]\n    n_B[\"B\"]\n    n_A --> n_B\n");
}

TEST(GraphTest, ReportsSyntaxErrors) {
    auto graph = draw("spec class A {");
    EXPECT_EQ(graph.code, 1);
    EXPECT_EQ(graph.out, "");
    EXPECT_TRUE(contains(graph.err, "error: ")) << graph.err;
}
