#include <gtest/gtest.h>
#include "dorothy_runner.hpp"
#include "../include/check.hpp"
#include "../include/graph.hpp"
#include <filesystem>
#include <sstream>

namespace {
// The declarations are in s.spec.dorothy, the code is in main.dorothy.
struct Project {
    std::filesystem::path dir;
    Project(const string &spec, const string &code) {
        auto info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir = std::filesystem::temp_directory_path() / (string("dorothy_flow_") + info->name());
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "s.spec.dorothy") << spec;
        std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    }
    ~Project() { std::filesystem::remove_all(dir); }
    string main() const { return (dir / "main.dorothy").string(); }
};

// What is found about flows, without what is not implemented.
string findings(const string &spec, const string &code = "") {
    Project project(spec, code);
    SnippetParser parser;
    string text, line;
    try {
        parser.parse_file(project.main());
    } catch (const std::exception &e) {
        text = e.what();
    }
    for (auto &warning : parser.getWarnings()) text += "\n" + warning;
    std::istringstream lines(text);
    string result;
    while (std::getline(lines, line))
        if (!line.empty() && line.find("unimplemented: ") == string::npos) result += line + "\n";
    return result;
}
int count(const string &text, const string &part) {
    int found = 0;
    for (size_t at = text.find(part); at != string::npos; at = text.find(part, at + 1)) found++;
    return found;
}
void found(const string &result, const string &text) { EXPECT_EQ(count(result, text), 1) << text << "\n  got: " << result; }

struct Output { int code; string out, err; };
Output check(const string &spec, const string &code, bool json) {
    Project project(spec, code);
    CheckOptions options;
    options.json = json;
    options.build = [](const string &ir, const string &exe) {
        return system(("clang -Wno-override-module -o " + exe + " " + ir).c_str()) == 0;
    };
    std::ostringstream out, err;
    int status = run_check(project.main(), options, out, err);
    return {status, out.str(), err.str()};
}
Output draw(const string &spec, const string &flow) {
    Project project(spec, "");
    GraphOptions options;
    options.flow = flow;
    std::ostringstream out, err;
    int status = run_graph(project.main(), options, out, err);
    return {status, out.str(), err.str()};
}

const string kOrderFlow = R"(
spec flow OrderFlow {
    initial Ordered;
    Ordered -> Reserved;
    Reserved -> Paid;
    Paid -> Shipped;
    Shipped -> Delivered;
    Ordered -> Cancelled;
    Reserved -> Cancelled;
    terminal Delivered;
    terminal Cancelled;
}
)";
const string kCreate = "constructor() { ensures this.status == Ordered; }\n";
string step(const string &name, const string &from, const string &to) {
    return "func " + name + "() { requires this.status == " + from + "; ensures this.status == " + to + "; }\n";
}
const string kCancel = "func cancel() { requires this.status == Ordered || this.status == Reserved; ensures this.status == Cancelled; }\n";
string order(const string &members) { return "spec class Order { var status: OrderFlow;\n" + members + "}\n"; }
const string kReserve = step("reserve", "Ordered", "Reserved"), kPay = step("pay", "Reserved", "Paid"),
             kShip = step("ship", "Paid", "Shipped"), kDeliver = step("deliver", "Shipped", "Delivered");
const string kOrder = order(kCreate + kReserve + kPay + kShip + kDeliver + kCancel);

const string kSmall = "spec flow F { initial A; A -> B; terminal B; }\n";
string small(const string &members) {
    return kSmall + "spec class T { var state: F; constructor() { ensures this.state == A; }\n" + members + "}\n";
}
const string kGo = step("go", "A", "B");
string state_step(const string &name, const string &clauses) { return "func " + name + "(n: int) -> int { " + clauses + " }\n"; }
} // namespace

// ===== The flow =====

TEST(FlowTest, AcceptsAFlowAndADesignThatFollowsIt) {
    EXPECT_EQ(findings(kOrderFlow + kOrder), "");
    EXPECT_EQ(findings(kOrder + kOrderFlow), ""); // in any order
}

TEST(FlowTest, NeedsOneInitialStateAndATerminalState) {
    found(findings("spec flow F { A -> B; terminal B; }"), "s.spec.dorothy:1:1: error[flow.initial]: F has no initial state");
    found(findings("spec flow F { initial A; initial B; A -> B; terminal B; }"), "error[flow.initial]: F already has the initial state A");
    found(findings("spec flow F { initial A; A -> B; }"), "error[flow.terminal]: F has no terminal state");
}

TEST(FlowTest, FindsStatesThatCannotBeReached) {
    auto result = findings("spec flow F {\n initial A;\n A -> B;\n C -> B;\n terminal B;\n}");
    found(result, "s.spec.dorothy:4:2: error[flow.unreachable]: C cannot be reached");
    EXPECT_EQ(count(result, "error["), 1) << result;
}

TEST(FlowTest, FindsStatesThatCannotReachATerminalState) {
    auto result = findings("spec flow F { initial A; A -> B; A -> C; C -> D; D -> C; terminal B; }");
    found(result, "error[flow.dead_end]: C cannot reach a terminal state");
    found(result, "error[flow.dead_end]: D cannot reach a terminal state");
    EXPECT_EQ(count(result, "error["), 2) << result;
}

TEST(FlowTest, FindsTransitionsFromTerminalStates) {
    auto result = findings("spec flow F { initial A; A -> B; B -> A; terminal B; }");
    found(result, "error[flow.terminal]: 'B -> A' leaves the terminal state B");
    EXPECT_EQ(count(result, "error["), 1) << result;
}

TEST(FlowTest, RejectsMistakesInTheSyntax) {
    found(findings("spec flow F { initial A; A - > B; }"), "expected '->'");
    found(findings("spec flow F { initial A; A -> B }"), "expected ';'");
    found(findings("spec flow F { initial A;"), "expected 'initial', 'terminal' or a transition");
    found(findings(kSmall + kSmall), "error[spec.duplicate]: 'F' already has a spec");
    found(findings("spec flow F { initial A; A -> B; A -> B; terminal B; }"), "error[spec.duplicate]: 'A -> B' is already written");
    found(findings(kSmall, "class F { constructor() {} }"), "redefinition of type 'F'");
    found(findings("", kSmall), "error[spec.location]: 'spec'");
    found(findings(kSmall + "spec class T { var state: F?; }"), "error[flow.state]");
}

TEST(FlowTest, WordsOfAFlowAreStillNames) {
    EXPECT_EQ(findings("spec flow flow { initial initial; initial -> terminal; terminal terminal; }\n"
                       "spec class T { var s: flow; constructor() { ensures this.s == initial; }"
                       "func f() { requires this.s == initial; ensures this.s == terminal; } }"), "");
    EXPECT_EQ(findings("spec func f(flow: int, initial: int) { requires flow > initial; }",
                       "func f(flow: int, initial: int) { return flow - initial; }"), "");
}

// ===== States in contracts =====

TEST(FlowTest, ComparisonsDecideWhichFlowAStateBelongsTo) {
    const string other = "spec flow G { initial B; B -> A; terminal A; }\n"
                         "spec class U { var state: G; constructor() { ensures this.state == B; }\n" + step("go", "B", "A") + "}\n";
    string design = small(kGo) + other;
    for (size_t at = design.find("this.status"); at != string::npos; at = design.find("this.status")) design.replace(at, 11, "this.state");
    EXPECT_EQ(findings(design), "");
    found(findings(design + "spec func f(n: int) { requires n == A; }"), "error[flow.state]: several flows have a state 'A'; write 'F.A' or 'G.A'");
    EXPECT_EQ(findings(design + "spec func f(n: int) { requires n == G.A; }"), "");
    found(findings(design + "spec func f(t: T) { requires t.state == G.A; }"), "error[flow.state]: 'A' is not a state of F");
}

TEST(FlowTest, RejectsNamesThatAreNotStates) {
    found(findings(kOrderFlow + order(step("pay", "Reserved", "Payed"))), "error[contract.name]: 'Payed' is not a parameter");
    found(findings(kOrderFlow + kSmall + order(step("pay", "Reserved", "A"))), "error[flow.state]: 'A' is not a state of OrderFlow");
    found(findings(kOrderFlow, "func main() { return OrderFlow.Payed; }"), "error[flow.state]: 'Payed' is not a state of OrderFlow");
}

TEST(FlowTest, AParameterHidesAState) {
    auto result = findings(kSmall + "spec class T { var state: F; constructor() { ensures this.state == A; }\n"
                           "func go(B: F) { requires this.state == A; ensures this.state == B; } }");
    EXPECT_GE(count(result, "warning[flow.unproved]"), 1) << result;
}

// ===== The design =====

TEST(FlowTest, FindsATransitionThatTheFlowDoesNotDefine) {
    auto result = findings(kOrderFlow + order(kCreate + kReserve + step("pay", "Ordered", "Paid") + kShip + kDeliver + kCancel));
    found(result, "error[flow.transition]: the contract of Order.pay allows this.status to go Ordered -> Paid, which OrderFlow does not allow");
    found(result, "s.spec.dorothy:5:5: error[flow.missing]: no operation takes Reserved -> Paid of OrderFlow");
    EXPECT_EQ(count(result, "error["), 2) << result;
    EXPECT_EQ(count(result, "warning["), 0) << result;
}

TEST(FlowTest, FindsARequiredTransitionWithoutAnOperation) {
    auto result = findings(kOrderFlow + order(kCreate + kReserve + kPay + kDeliver + kCancel));
    found(result, "error[flow.missing]: no operation takes Paid -> Shipped of OrderFlow");
    EXPECT_EQ(count(result, "["), 1) << result;
}

TEST(FlowTest, FindsAStateChangeAfterATerminalState) {
    found(findings(kOrderFlow + order(kCreate + kReserve + kPay + kShip + kDeliver + kCancel + step("reopen", "Cancelled", "Ordered"))),
          "allows this.status to go Cancelled -> Ordered");
}

TEST(FlowTest, ChecksTheStateAfterTheConstructor) {
    const string rest = kReserve + kPay + kShip + kDeliver + kCancel;
    found(findings(kOrderFlow + order("constructor() { ensures this.status == Reserved; }" + rest)),
          "error[flow.start]: Order.constructor allows this.status to start in Reserved");
    found(findings(kOrderFlow + order("constructor(s: OrderFlow) { ensures this.status == s; }" + rest)),
          "warning[flow.unproved]: the contract of Order.constructor does not prove that this.status starts in Ordered");
    found(findings(kOrderFlow + order(rest)), "warning[flow.unproved]: the contract of Order.constructor");
}

TEST(FlowTest, ChecksSeveralTypesTogether) {
    const string shared = kOrderFlow + order(kCreate + kReserve + kCancel);
    const string payment = R"(
spec class Payment {
    writes Order.status;
    func pay(order: Order) { requires order.status == Reserved; ensures order.status == Paid; }
}
)";
    const string delivery = R"(
spec func ship(order: Order) { writes Order.status; requires order.status == Paid; ensures order.status == Shipped; }
spec func deliver(order: Order) { writes Order.status; requires order.status == Shipped; ensures order.status == Delivered; }
)";
    EXPECT_EQ(findings(payment + delivery + shared), "");
    auto result = findings(shared + payment);
    found(result, "no operation takes Paid -> Shipped");
    found(result, "no operation takes Shipped -> Delivered");
    EXPECT_EQ(count(result, "["), 2) << result;
    string wrong = payment;
    wrong.replace(wrong.find("Reserved"), 8, "Ordered");
    found(findings(shared + wrong + delivery), "the contract of Payment.pay allows order.status to go Ordered -> Paid");
}

TEST(FlowTest, AnOperationThatOnlyCallsOthersCanTakeSeveralSteps) {
    auto caller = [](const string &from, const string &to) {
        return "spec func run(order: Order) { requires order.status == " + from + "; ensures order.status == " + to + "; }\n";
    };
    EXPECT_EQ(findings(kOrderFlow + kOrder + caller("Ordered", "Delivered")), "");
    found(findings(kOrderFlow + kOrder + caller("Paid", "Cancelled")), "allows order.status to go Paid -> Cancelled");
    // It does not stand for the operation that changes the state.
    found(findings(kOrderFlow + order(kCreate + kReserve + kShip + kDeliver + kCancel) + caller("Reserved", "Paid")),
          "error[flow.missing]: no operation takes Reserved -> Paid of OrderFlow; run promises it, but 'writes' does not allow it");
}

TEST(FlowTest, UnderstandsOldAndConditions) {
    const string head = kSmall + "spec class T { var state: F; constructor() { ensures this.state == A; }\n";
    EXPECT_EQ(findings(head + "func go() { ensures old(this.state) == A && this.state == B; } }"), "");
    // It may fail and change nothing.
    EXPECT_EQ(findings(head + "func go() -> int { requires this.state == A;"
                              "ensures (result == 1 && this.state == B) || (result == 0 && this.state == old(this.state)); } }"), "");
    EXPECT_EQ(findings(head + "func go() { requires this.state != B; ensures !(this.state == A); } }"), "");
    EXPECT_EQ(findings(head + "func go() { requires this.state == A; ensures this.state == B; }"
                              "func size(n: int) -> int { requires n > 0; ensures this.state == old(this.state); ensures result > n; } }"), "");
    // An invariant also limits the states.
    EXPECT_EQ(findings(kSmall + "spec class T { var state: F; var n: int; invariant this.state == A || this.state == B;"
                                "constructor() { ensures this.state == A; } func go() { requires this.state == A; ensures this.state == B; } }"), "");
}

TEST(FlowTest, ExcludingStatesIsAlsoAStatement) {
    found(findings(kOrderFlow + order(kCreate + kReserve + kPay + kShip + kDeliver +
                                      "func cancel() { requires this.status != Cancelled; ensures this.status == Cancelled; }")),
          "allows this.status to go Paid -> Cancelled, Shipped -> Cancelled, Delivered -> Cancelled, which");
}

// ===== What cannot be decided =====

TEST(FlowTest, AMissingStateIsNotAViolation) {
    const string rest = kCreate + kReserve + kShip + kDeliver + kCancel;
    auto before = findings(kOrderFlow + order(rest + "func pay() { ensures this.status == Paid; }"));
    found(before, "cannot decide how Order.pay changes this.status: 'requires' does not say the state before the call; it may go Ordered -> Paid");
    found(before, "warning[flow.unproved]: cannot decide whether an operation takes Reserved -> Paid; the contract is not clear enough in Order.pay");
    EXPECT_EQ(count(before, "error["), 0) << before;
    auto after = findings(kOrderFlow + order(rest + "func pay() { requires this.status == Reserved; }"));
    found(after, "cannot decide how Order.pay changes this.status: 'ensures' does not say the state after the call");
    EXPECT_EQ(count(after, "error["), 0) << after;
}

TEST(FlowTest, AConditionOnSomethingElseIsNotAViolation) {
    const string rest = kCreate + kReserve + kShip + kDeliver + kCancel;
    for (string clauses : {"requires this.status == Reserved || force == 1; ensures this.status == Paid;",
                           "requires this.status == Reserved; ensures force == 1 || this.status == Paid;"}) {
        auto result = findings(kOrderFlow + order(rest + "func pay(force: int) { " + clauses + " }"));
        found(result, "the contract depends on something other than the state");
        EXPECT_EQ(count(result, "error["), 0) << result;
    }
}

TEST(FlowTest, AnOperationThatDoesNotMentionTheStateIsReported) {
    const string text = "warning[flow.unproved]: the contract of Order.total does not say how it changes this.status";
    auto with = [&](const string &total) { return findings(kOrderFlow + order(kCreate + kReserve + kPay + kShip + kDeliver + kCancel + total)); };
    found(with("func total() -> int;"), text);
    EXPECT_EQ(with("func total() -> int { writes none; }"), "");
    // It does not hide a transition that is missing.
    found(findings(kOrderFlow + order(kCreate + kReserve + kShip + kDeliver + kCancel + "func total() -> int;")),
          "error[flow.missing]: no operation takes Reserved -> Paid");
    found(findings(kOrderFlow + kOrder + "spec func touch(order: Order) { writes Order.status; }"),
          "the contract of touch does not say how it changes order.status");
    found(findings(kOrderFlow + kOrder + "spec class Shop { writes Order.status; func close() { } }"),
          "the contract of Shop.close does not say how it changes Order.status");
    // Each object is looked at by itself.
    found(with("func merge(other: Order) { requires other.status == Paid; ensures other.status == Shipped; }"),
          "the contract of Order.merge does not say how it changes this.status");
    found(findings(kOrderFlow + kOrder + "spec func two(a: Order, b: Order) { writes Order.status;"
                                         "requires a.status == Paid; ensures a.status == Shipped; }"),
          "the contract of two does not say how it changes b.status");
}

TEST(FlowTest, AFlowThatNoTypeUsesIsReported) {
    found(findings(kOrderFlow), "s.spec.dorothy:2:1: warning[flow.unused]: no spec has a property of type OrderFlow");
}

// ===== Commands and code =====

TEST(FlowTest, CheckReportsTheDesignBeforeItIsImplemented) {
    auto result = check(kOrderFlow + order(kCreate + kReserve + step("pay", "Ordered", "Paid") + kShip + kDeliver + kCancel), "", false);
    EXPECT_EQ(result.code, 1);
    found(result.out, "error[flow.transition]");
    found(result.out, "error[flow.missing]");
    found(result.out, "unimplemented: class Order");
    auto json = check(kOrderFlow + order(kCreate + kReserve + kShip + kDeliver + kCancel + "func pay() { ensures this.status == Paid; }"), "", true);
    EXPECT_EQ(json.code, 1); // it is not implemented
    EXPECT_EQ(count(json.out, "{\"code\":\"flow.unproved\",\"severity\":\"warning\",\"target\":\"Order.pay\""), 1) << json.out;
    EXPECT_EQ(count(json.out, "\"severity\":\"error\""), 0) << json.out;
    auto unused = check(kOrderFlow, "", false);
    EXPECT_EQ(unused.code, 0) << unused.out; // only a warning
}

TEST(FlowTest, AnImplementationUsesTheStates) {
    const string spec = R"(
spec flow F { terminal Done; initial New; New -> Done; }
spec class T {
    var state: F;
    constructor() { ensures this.state == New; }
    func finish() { requires this.state == New; ensures this.state == Done; }
}
)";
    auto code = [](const string &state) {
        return "class T { var state: F; constructor() { this.state = F.New; } }\n"
               "impl T { func finish() { this.state = " + state + "; } }\n"
               "func label(s: F) -> int { if (s == F.Done) return 7; return 3; }\n"
               "func main() { let t: T = T(); let before: int = label(t.state); t.finish(); return before * 10 + label(t.state); }\n";
    };
    EXPECT_EQ(findings(spec, code("F.Done")), "");
    found(findings(spec, code("F.New")), "error[contract.ensures]");
    Project project(spec, code("F.Done"));
    SnippetParser parser;
    EXPECT_EQ(run_program(parser.parse_file(project.main())), 37);
    // The state is part of the type.
    found(findings(spec, "class T { var state: int; constructor() { this.state = 0; } } impl T { func finish() { } }"),
          "error[spec.signature]: 'var state: F' differs from 'var state: int' of T");
}

TEST(FlowTest, AnExampleUsesTheStates) {
    auto result = check(small("func finish() { requires this.state == A; ensures this.state == B; }\n"
                              "example \"it ends\" { let t: T = T(); t.finish(); expect t.state == F.B; }\n"),
                        "class T { var state: F; constructor() { this.state = F.A; } } impl T { func finish() { this.state = F.B; } }", false);
    EXPECT_EQ(result.code, 0) << result.out << result.err;
    EXPECT_EQ(count(result.err, "1 of 1 example passed"), 1) << result.err;
}

TEST(FlowTest, DrawsAStateDiagram) {
    auto graph = draw("spec flow F { A -> B; initial A; A -> end; terminal B; terminal end; } spec class T { var state: F; }", "F");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_EQ(graph.out, R"(stateDiagram-v2
    state "A" as s_A
    state "B" as s_B
    state "end" as s_end
    [*] --> s_A
    s_A --> s_B
    s_A --> s_end
    s_B --> [*]
    s_end --> [*]
)");
    // A flow with mistakes can be drawn, to find them.
    EXPECT_EQ(draw("spec flow F { initial A; B -> A; }", "F").code, 0);
    auto unknown = draw(kOrderFlow, "Order");
    EXPECT_EQ(unknown.code, 1);
    EXPECT_EQ(unknown.out, "");
    EXPECT_EQ(unknown.err, "error: 'Order' is not a flow\n");
    // Without the option, the types are drawn as before.
    EXPECT_EQ(draw(kSmall + "spec class T { var state: F; uses only none; }", "").out, "flowchart LR\n    n_T[\"T\"]\n");
}

TEST(FlowTest, StrictContracts) {
    Project project(kOrderFlow + order(kCreate + kReserve + kShip + kDeliver + kCancel + "func pay() { ensures this.status == Paid; }"), "");
    for (bool strict : {false, true}) {
        CheckOptions options;
        options.strict = strict;
        std::ostringstream out, err;
        EXPECT_EQ(run_check(project.main(), options, out, err), 1); // it is not implemented
        EXPECT_EQ(count(out.str(), strict ? "error[flow.unproved]" : "warning[flow.unproved]"), 2) << out.str();
        EXPECT_EQ(count(out.str(), strict ? "warning[flow.unproved]" : "error[flow.unproved]"), 0) << out.str();
    }
}
