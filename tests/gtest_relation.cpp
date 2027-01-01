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
        dir = std::filesystem::temp_directory_path() / (string("dorothy_relation_") + info->name());
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "s.spec.dorothy") << spec;
        std::ofstream(dir / "main.dorothy") << "import \"s.spec.dorothy\";\n" << code;
    }
    ~Project() { std::filesystem::remove_all(dir); }
    string main() const { return (dir / "main.dorothy").string(); }
};

// What is found about relations, without what is not implemented.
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
// The only finding.
void only(const string &result, const string &text) {
    EXPECT_EQ(count(result, text), 1) << text << "\n  got: " << result;
    EXPECT_EQ(count(result, "\n"), 1) << result;
}
void includes(const string &result, const string &text) { EXPECT_EQ(count(result, text), 1) << text << "\n  got: " << result; }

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
Output draw(const string &spec, const string &relation) {
    Project project(spec, "");
    GraphOptions options;
    options.relation = relation;
    std::ostringstream out, err;
    int status = run_graph(project.main(), options, out, err);
    return {status, out.str(), err.str()};
}

string relation(const string &items) { return "spec relation R { " + items + " }\n"; }
string type(const string &name, const string &items) { return "spec class " + name + " { " + items + " }\n"; }
const string kAB = type("A", "") + type("B", "");

// Order has the references, and OrderItem is a value, so nothing is left to prove.
const string kItem = "spec struct Item { var n: int; }\n";
string items(const string &multiplicity, const string &order) {
    return relation("Order 1 -> " + multiplicity + " Item;") + kItem + type("Order", "var items: Item[];\n" + order);
}
const string kSome = "invariant this.items.length >= 1;\n";
// A customer can have any number of orders, so only the reference matters.
string customer(const string &multiplicity, const string &order) {
    return relation("Customer " + multiplicity + " -> 0..* Order;") + type("Customer", "") + type("Order", order);
}
} // namespace

// ===== The relations =====

TEST(RelationTest, AcceptsADesignThatFollowsTheRelations) {
    const string relations = relation("Customer 1 -> 0..* Order; Order 1 -> 1..* Item;");
    const string types = type("Customer", "") + kItem + type("Order", "var customer: Customer; var items: Item[];" + kSome);
    EXPECT_EQ(findings(relations + types), "");
    EXPECT_EQ(findings(types + relations), ""); // in any order
    // The words are not reserved.
    EXPECT_EQ(findings("", "func main() { let relation: int = 1; let unique: int = 2; let by: int = 3; return relation + unique + by; }"), "");
}

TEST(RelationTest, TheSyntax) {
    for (auto &wrong : vector<pair<string, string>>{{"A 1 -> B;", "expected a multiplicity"},
                                                     {"A -> 1 B;", "expected a multiplicity"},
                                                     {"A 0.1 -> 1 B;", "expected a multiplicity"},
                                                     {"A 0.. -> 1 B;", "expected a number or '*' after '..'"},
                                                     {"A * -> 1 B;", "expected a multiplicity"},
                                                     {"A 1 -> 1 B", "expected ';'"},
                                                     {"A 1 -> 1 B by C.x;", "expected a property of A or B"},
                                                     {"A 1 -> 1 B by A.x, A.y;", "at most one property for each end"},
                                                     {"A 1 -> 1 B by A;", "expected '.'"},
                                                     {"invariant A.x;", "expected 'unique'"},
                                                     {"invariant unique A;", "expected '.'"},
                                                     {"", "'R' has no relation"}})
        only(findings(relation(wrong.first) + kAB), wrong.second);
    only(findings(relation("A 1 -> 1 A by B.x;") + kAB), "expected a property of A\n");
    only(findings(relation("A 1 -> 0..* B;") + relation("A 1 -> 0..* B;") + kAB), "error[spec.duplicate]: 'R' already has a spec at");
    includes(findings("spec relation A { A 1 -> 0..* B; }" + type("A", "") + type("B", "var a: A;")), "error[spec.duplicate]: 'A' already has a spec at");
    only(findings("", "spec relation R { A 1 -> 0..* B; }"), "error[spec.location]");
}

TEST(RelationTest, FindsTypesThatAreNotDefined) {
    auto result = findings(relation("A 1 -> 0..* Missing;") + kAB);
    only(result, "s.spec.dorothy:1:31: error[relation.unknown]: 'Missing' is not a class or struct");
    only(findings(relation("A 1 -> 0..* T;") + kAB, "trait T { func f(); }"), "'T' is not a class or struct");
    only(findings(relation("A 1 -> 0..* C;") + kAB, "class C { var a: A; constructor(a: A) { this.a = a; } }"), "'C' has no spec; write 'spec class C'");
    only(findings(relation("invariant unique Missing.id;")), "error[relation.unknown]: 'Missing' is not a class or struct");
}

TEST(RelationTest, FindsBoundsThatAreUpsideDown) {
    only(findings(relation("A 1 -> 3..2 B;") + type("A", "var b: B;") + type("B", "")),
         "s.spec.dorothy:1:19: error[relation.bounds]: '3..2' of B has a lower bound above its upper bound");
    only(findings(relation("A 0 -> 1 B;") + type("A", "var b: B;") + type("B", "")), "error[relation.bounds]: '0..0' of A allows no object");
    EXPECT_EQ(findings(relation("A 1..1 -> 2..2 B;") + type("A", "var b: V[]; invariant this.b.length == 2;") +
                       "spec struct V { var n: int; }\n" + type("B", "var a: A;")).find("relation.bounds"), string::npos);
}

TEST(RelationTest, FindsRelationsThatContradictEachOther) {
    const string types = type("A", "") + type("B", "var a: A; var other: A;");
    const string conflict = "error[relation.conflict]: 'A 0..1 -> 0..* B' contradicts 'A 1 -> 0..* B' at ";
    includes(findings(relation("A 1 -> 0..* B by B.a; A 0..1 -> 0..* B;") + types), conflict);
    // It is the same relation in the other direction, and in another block.
    includes(findings(relation("A 1 -> 0..* B by B.a; B 0..1 -> 1 A;") + types), "error[relation.conflict]");
    includes(findings(relation("A 1 -> 0..* B by B.a;") + "spec relation S { A 0..1 -> 0..* B by B.a; }" + types), conflict);
    includes(findings(relation("A 1 -> 0..* B by B.a; B 0..* -> 1 A;") + types), "error[spec.duplicate]: 'B 0..* -> 1 A' is already written");
    // Two relations between the same types.
    EXPECT_EQ(findings(relation("A 1 -> 0..* B by B.a; A 1 -> 0..* B by B.other;") + types), "");
}

// ===== Finding the properties =====

TEST(RelationTest, FindsThePropertyOfARelation) {
    only(findings(customer("1", "var n: int;")),
         "error[relation.missing]: no property of Customer or Order holds the references for 'Customer 1 -> 0..* Order' of R");
    only(findings(customer("1", "var buyer: Customer; var receiver: Customer;")),
         "error[relation.ambiguous]: several properties can be 'Customer 1 -> 0..* Order' of R: Order.buyer, Order.receiver; write 'by Order.buyer'");
    const string types = type("Customer", "") + type("Order", "var buyer: Customer; var id: int;");
    EXPECT_EQ(findings(relation("Customer 1 -> 0..* Order by Order.buyer;") + types), "");
    only(findings(relation("Customer 1 -> 0..* Order by Order.receiver;") + types),
         "s.spec.dorothy:1:47: error[relation.missing]: Order has no property 'receiver' in its spec");
    only(findings(relation("Customer 1 -> 0..* Order by Order.id;") + types),
         "s.spec.dorothy:3:41: error[relation.type]: Order.id is 'int', which does not refer to Customer for 'Customer 1 -> 0..* Order' of R at ");
    // A stereotype also gives a type its properties.
    EXPECT_EQ(findings(relation("Customer 1 -> 0..* Order;") + type("Customer", "") +
                       "stereotype Bought { var buyer: Customer; }\nspec class Order as Bought { }"), "");
}

TEST(RelationTest, ATypeCanBeRelatedToItself) {
    EXPECT_EQ(findings(relation("Staff 0..1 -> 0..* Staff;") + type("Staff", "var boss: Staff?;")), "");
    only(findings(relation("Staff 1 -> 0..* Staff;") + type("Staff", "var boss: Staff?;")), "error[relation.null]: Staff.boss can be null");
    only(findings(relation("Staff 0..1 -> 0..* Staff;") + type("Staff", "var boss: Staff?; var team: Staff[];")),
         "warning[relation.unproved]: cannot decide whether Staff.team and Staff.boss always agree");
    only(findings(relation("Staff 0..1 -> 0..* Staff;") + type("Staff", "var boss: Staff?; var mentor: Staff?;")), "error[relation.ambiguous]");
    EXPECT_EQ(findings(relation("Staff 0..1 -> 0..* Staff by Staff.boss;") + type("Staff", "var boss: Staff?; var mentor: Staff?;")), "");
}

// ===== The properties =====

TEST(RelationTest, ComparesNullWithTheLowerBound) {
    EXPECT_EQ(findings(customer("1", "var customer: Customer;")), "");
    EXPECT_EQ(findings(customer("0..1", "var customer: Customer?;")), "");
    only(findings(customer("1", "var customer: Customer?;")),
         "error[relation.null]: Order.customer can be null, but each Order has 1 Customer in 'Customer 1 -> 0..* Order' of R at ");
    only(findings(customer("0..1", "var customer: Customer;")), "error[relation.null]: Order.customer cannot be null");
    // An invariant can take the place of the type.
    EXPECT_EQ(findings(customer("1", "var customer: Customer?; invariant this.customer != null;")), "");
    only(findings(customer("0..1", "var customer: Customer?; invariant this.customer != null;")), "cannot hold 0 Customer because of the invariants of Order");
    only(findings(customer("1", "var customer: Customer?; var open: int; invariant this.open == 1 || this.customer != null;")),
         "warning[relation.unproved]: the invariants of Order do not decide whether Order.customer can be null");
}

TEST(RelationTest, ComparesOneObjectWithAnArray) {
    only(findings(customer("1", "var customer: Customer[];")), "error[relation.count]: Order.customer is an array, but each Order has 1 Customer");
    only(findings(customer("0..1", "var customer: Customer[];")), "error[relation.count]");
    const string many = relation("Order 1 -> 0..* Item;") + kItem;
    only(findings(many + type("Order", "var item: Item?;")), "error[relation.count]: Order.item holds at most one object, but each Order has 0..* Item");
    EXPECT_EQ(findings(many + type("Order", "var items: Item[];")), "");
    only(findings(many + type("Order", "var items: Array<Item>?;")), "error[relation.null]: Order.items can be null instead of an empty array");
    only(findings(relation("Order 0..* -> 0..* Customer;") + type("Customer", "") + type("Order", "var all: Customer?[];")),
         "error[relation.null]: Order.all can contain null");
}

TEST(RelationTest, ComparesTheLengthWithTheInvariants) {
    EXPECT_EQ(findings(items("1..*", kSome)), "");
    EXPECT_EQ(findings(items("1..*", "invariant this.items.length > 0;")), "");
    EXPECT_EQ(findings(items("1..*", "invariant !(this.items.length == 0);")), "");
    only(findings(items("1..*", "")), "warning[relation.unproved]: cannot decide whether Order.items always has 1..* Item; "
                                      "write 'invariant this.items.length >= 1;' in the spec of Order");
    only(findings(items("2..*", kSome)), "write 'invariant this.items.length >= 2;'");
    EXPECT_EQ(findings(items("2..*", "invariant this.items.length >= 2;")), "");
    // Both bounds, exactly.
    EXPECT_EQ(findings(items("1..3", kSome + "invariant this.items.length <= 3;")), "");
    only(findings(items("1..3", "")), "write 'invariant this.items.length >= 1;' and 'invariant this.items.length <= 3;'");
    only(findings(items("1..3", kSome + "invariant this.items.length <= 4;")), "write 'invariant this.items.length <= 3;' in");
    only(findings(items("1..3", kSome + "invariant this.items.length <= 2;")), "error[relation.count]: Order.items cannot hold 3 Item because of the invariants");
    only(findings(items("0..*", kSome)), "error[relation.count]: Order.items cannot hold 0 Item");
    only(findings(items("1..*", "invariant this.items.length == 0;")), "never holds the right number");
    // It depends on something else.
    only(findings(items("1..*", "var open: int; invariant this.open == 1 || this.items.length >= 1;")), "warning[relation.unproved]");
}

// ===== The other end =====

TEST(RelationTest, OneReferenceDoesNotProveThatItIsNotShared) {
    const string payment = type("Payment", "");
    only(findings(relation("Order 1 -> 0..1 Payment;") + payment + type("Order", "var payment: Payment?;")),
         "warning[relation.unproved]: cannot decide whether each Payment has 1 Order from Order.payment alone: "
         "several Order can refer to the same Payment, and some Payment may have no Order");
    EXPECT_EQ(findings(relation("Order 0..* -> 0..1 Payment;") + payment + type("Order", "var payment: Payment?;")), "");
    only(findings(relation("Order 1..* -> 0..1 Payment;") + payment + type("Order", "var payment: Payment?;")), "alone: some Payment may have no Order");
    only(findings(relation("Order 1 -> 0..1 Payment;") + type("Payment", "var order: Order;") + type("Order", "var payment: Payment?;")),
         "warning[relation.unproved]: cannot decide whether Order.payment and Payment.order always agree");
    // A value is a part of one object.
    EXPECT_EQ(findings(items("0..*", "")), "");
    only(findings(relation("Order 2 -> 0..* Item;") + kItem + type("Order", "var items: Item[];")), "error[relation.count]: Order.items holds a value");
}

// ===== Operations =====

TEST(RelationTest, FindsAnOperationThatLeavesTooFew) {
    const string clear = "func clear() { ensures this.items.length == 0; }";
    only(findings(items("1..*", kSome + clear)),
         "error[relation.count]: the contract of Order.clear lets this.items have 0 Item when it had 1, but each Order has 1..* Item in "
         "'Order 1 -> 1..* Item' of R at ");
    includes(findings(items("1..*", clear)), "error[relation.count]: the contract of Order.clear"); // without the invariant too
    const string remove = "ensures this.items.length == old(this.items.length) - 1; }";
    only(findings(items("1..*", kSome + "func remove() { " + remove)), "lets this.items have 0 Item when it had 1");
    EXPECT_EQ(findings(items("1..*", kSome + "func remove() { requires this.items.length > 1; " + remove)), "");
    only(findings(items("2..*", "invariant this.items.length >= 2; func remove() { requires this.items.length > 1; " + remove)), "have 1 Item when it had 2");
    only(findings(items("0..3", "invariant this.items.length <= 3; func add() { ensures this.items.length == old(this.items.length) + 1; }")),
         "have 4 Item when it had 3");
    only(findings(items("1..*", kSome + "constructor() { ensures this.items.length == 0; }")), "the contract of Order.constructor lets this.items have 0 Item,");
    only(findings(items("1..*", kSome) + "spec func reset(order: Order) { writes Order.items; ensures order.items.length == 0; }"),
         "the contract of reset lets order.items have 0 Item");
    EXPECT_EQ(findings(items("0..*", clear)), "");
}

TEST(RelationTest, AnOutcomeThatTheInvariantRulesOutIsAllowed) {
    const string remove = "func remove() -> int { ensures (result == 1 && this.items.length == old(this.items.length) - 1) || "
                          "(result == 0 && this.items.length == old(this.items.length)); }";
    EXPECT_EQ(findings(items("1..*", kSome + remove)), "");
    includes(findings(items("1..*", remove)), "error[relation.count]: the contract of Order.remove");
    EXPECT_EQ(findings(items("1..*", kSome + "func trim() { ensures this.items.length <= 10; }")), "");
    // These cannot happen together.
    EXPECT_EQ(findings(items("1..*", kSome + "func trim(all: int) { requires all == 0; ensures all != 1 || this.items.length == 0; }")), "");
}

TEST(RelationTest, AConditionOnSomethingElseIsNotAViolation) {
    auto with = [](const string &requires_) {
        return findings(items("1..*", kSome + "var size: int; func remove(n: int) { requires " + requires_ +
                                          "; ensures this.items.length == old(this.items.length) - 1; }"));
    };
    only(with("this.size > 1"), "warning[relation.unproved]: cannot decide whether the contract of Order.remove lets this.items have 0 Item");
    only(with("n > 1"), "error[relation.count]");
}

TEST(RelationTest, FindsAnOperationThatRemovesARequiredReference) {
    const string order = "var customer: Customer?; invariant this.customer != null; func leave() { ensures this.customer == null; }";
    only(findings(customer("1", order)), "error[relation.count]: the contract of Order.leave lets this.customer be null");
    EXPECT_EQ(findings(customer("0..1", "var customer: Customer?; func leave() { ensures this.customer == null; }")), "");
    EXPECT_EQ(findings(customer("1", "var customer: Customer?; invariant this.customer != null; "
                                     "func move(to: Customer) { ensures this.customer == to; }")), "");
}

TEST(RelationTest, FindsAnOperationThatSharesAnObject) {
    auto pay = [](const string &multiplicity, const string &clauses) {
        return findings(relation("Order 1 -> " + multiplicity + " Payment;") + type("Order", "") + type("Payment", "var order: Order;") +
                        "spec func pay(order: Order, a: Payment, b: Payment) { writes Payment.order; " + clauses + " }");
    };
    const string twice = "ensures a.order == order; ensures b.order == order;";
    const string found = "error[relation.unique]: the contract of pay lets a.order and b.order refer to the same Order, but it has 0..1 Payment in";
    includes(pay("0..1", "requires a != b; " + twice), found);
    includes(pay("0..1", "requires a != b; ensures a.order == b.order;"), found);
    EXPECT_EQ(pay("0..*", "requires a != b; " + twice), "");
    // They may be one payment, so this is only not proved.
    only(pay("0..1", twice), "warning[relation.unproved]");
    only(pay("0..1", "requires a != b; ensures a.order == order; ensures b.order != order;"), "warning[relation.unproved]");

    auto share = [](const string &clauses) {
        return findings(relation("Order 0..1 -> 0..1 Payment;") + type("Payment", "") +
                        type("Order", "var payment: Payment?; func copy(other: Order, payment: Payment) { requires this != other; " + clauses + " }"));
    };
    includes(share("ensures this.payment == payment && other.payment == payment;"), "error[relation.unique]: the contract of Order.copy");
    only(share("ensures this.payment == other.payment;"), "warning[relation.unproved]"); // both can be null
    only(share("ensures this.payment == null && other.payment == null;"), "warning[relation.unproved]");
}

// ===== Unique =====

TEST(RelationTest, AUniquePropertyNeedsASet) {
    const string customers = type("Customer", "var email: string;");
    const string unique = relation("invariant unique Customer.email;");
    only(findings(unique + customers), "s.spec.dorothy:1:19: warning[relation.unproved]: cannot decide whether Customer.email is unique: "
                                       "no property is an array of Customer, so the set is not known");
    only(findings(unique + customers + type("Shop", "var all: Customer[];")),
         "cannot decide whether Customer.email is unique in Shop.all: the contracts do not tell which objects are in Shop.all after an update");
    const string two = type("Shop", "var all: Customer[]; var vip: Customer[];");
    only(findings(unique + customers + two), "it can be in Shop.all, Shop.vip, so the set is not known; write 'in Type.property'");
    only(findings(relation("invariant unique Customer.email in Shop.vip;") + customers + two), "is unique in Shop.vip: ");
    // One object is unique.
    EXPECT_EQ(findings(unique + customers + type("Shop", "var all: Customer[]; invariant this.all.length <= 1;")), "");
    only(findings(unique + customers + type("Shop", "var all: Customer[]; invariant this.all.length <= 2;")), "warning[relation.unproved]");
}

TEST(RelationTest, FindsMistakesInAUniqueProperty) {
    const string types = type("Customer", "var email: string; var score: double; var tags: int[]; var at: Point;") +
                         "spec struct Point { var x: int; }\n" + type("Shop", "var all: Customer[]; var first: Customer;");
    only(findings(relation("invariant unique Customer.name;") + types), "error[relation.missing]: Customer has no property 'name'");
    for (string key : {"score", "tags", "at"}) only(findings(relation("invariant unique Customer." + key + ";") + types), "error[relation.key]: Customer." + key);
    only(findings(relation("invariant unique Customer.email in Shop.first;") + types), "error[relation.type]: Shop.first is 'Customer', but");
    only(findings(relation("invariant unique Customer.email in Shop.none;") + types), "error[relation.missing]: Shop has no property 'none'");
    only(findings(relation("invariant unique Customer.email in Store.all;") + types), "error[relation.unknown]: 'Store'");
    includes(findings(relation("invariant unique Customer.email; invariant unique Customer.email;") + types), "error[spec.duplicate]");
}

TEST(RelationTest, AUniqueReferenceLimitsTheOtherEnd) {
    const string types = type("Order", "") + type("Payment", "var order: Order;") + type("Shop", "var payments: Payment[];");
    // The missing proof is reported once.
    only(findings(relation("Order 1 -> 0..1 Payment; invariant unique Payment.order in Shop.payments;") + types), "cannot decide whether Payment.order is unique");
    EXPECT_EQ(count(findings(relation("Order 1 -> 1 Payment; invariant unique Payment.order;") + types), "warning[relation.unproved]"), 2);
}

// ===== Removing and changing what is referred to =====

TEST(RelationTest, AReferenceOutlivesTheRemovalFromASet) {
    const string spec = relation("Product 1 -> 0..* Item;") + R"(
spec class Product { var price: int; constructor(price: int) { ensures this.price == price; } func change(price: int) { ensures this.price == price; } }
spec struct Item { var product: Product; var price: int; }
spec class Shop { var products: Product[]; constructor() {} func sell(product: Product); func discontinue(product: Product); }
example "an item keeps its product" {
    let shop: Shop = Shop();
    let product: Product = Product(100);
    shop.sell(product);
    let item: Item = Item(product, product.price);
    shop.discontinue(product);
    product.change(200);
    expect shop.products.length == 0;
    expect item.product.price == 200;
    expect item.price == 100;
}
)";
    const string code = R"(
class Product { var price: int; constructor(price: int) { this.price = price; } }
impl Product { func change(price: int) { this.price = price; } }
struct Item { var product: Product; var price: int; constructor(product: Product, price: int) { this.product = product; this.price = price; } }
class Shop { var products: Product[]; constructor() { this.products = []; } }
impl Shop {
    func sell(product: Product) { this.products.push(product); }
    func discontinue(product: Product) { this.products.remove(product); }
}
)";
    auto result = check(spec, code, false);
    EXPECT_EQ(result.code, 0) << result.out << result.err;
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(count(result.err, "1 of 1 example passed"), 1) << result.err;
}

TEST(RelationTest, AWeakReferenceIsNotARequiredOne) {
    only(findings(customer("1", "weak var customer: Customer?;")), "error[relation.null]: Order.customer is weak and becomes null when the object is destroyed");
    only(findings(customer("1", "weak var customer: Customer?; invariant this.customer != null;")), "error[relation.null]");
    EXPECT_EQ(findings(customer("0..1", "weak var customer: Customer?;")), "");
}

// ===== Commands =====

TEST(RelationTest, CheckTellsTheKindsOfFindingsApart) {
    const string spec = relation("Customer 1 -> 0..* Order; Order 1 -> 0..1 Payment; Order 1 -> 1..* Item;") + type("Customer", "") +
                        type("Payment", "") + kItem + type("Order", "var customer: Customer?;\nvar items: Item[];");
    auto text = check(spec, "", false);
    EXPECT_EQ(text.code, 1);
    includes(text.out, "error[relation.null]");
    includes(text.out, "error[relation.missing]");
    includes(text.out, "warning[relation.unproved]");
    includes(text.out, "unimplemented: class Order");
    auto json = check(spec, "", true);
    includes(json.out, "{\"code\":\"relation.null\",\"severity\":\"error\",\"target\":\"R\"");
    includes(json.out, "{\"code\":\"relation.missing\",\"severity\":\"error\",\"target\":\"R\"");
    includes(json.out, "{\"code\":\"relation.unproved\",\"severity\":\"warning\",\"target\":\"R\"");
    EXPECT_EQ(count(json.out, "s.spec.dorothy:1:19\"]}"), 1) << json.out; // the relation of the property
}

TEST(RelationTest, TheImplementationIsComparedWithTheInvariants) {
    const string spec = items("1..*", kSome + "constructor(item: Item) {} func clear();") ;
    auto code = [](const string &body) {
        return "struct Item { var n: int; constructor(n: int) { this.n = n; } }\n"
               "class Order { var items: Item[]; constructor(item: Item) { this.items = []; this.items.push(item); } }\n"
               "impl Order { func clear() { " + body + " } }\n";
    };
    EXPECT_EQ(findings(spec, code("")), "");
    includes(findings(spec, code("this.items = [];")), "error[contract.invariant]");
}

TEST(RelationTest, TheExampleHasOnlyWarnings) {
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

TEST(RelationTest, DrawsAnEntityRelationshipDiagram) {
    auto graph = draw(relation("A 1 -> 0..* B; A 0..1 -> 1..* end by A.ends; A 2..5 -> 0..1 B by A.b; invariant unique A.id; invariant unique end.a;") +
                      type("A", "var id: int;") + type("end", "var a: A?;"), "R");
    EXPECT_EQ(graph.code, 0) << graph.err;
    EXPECT_EQ(graph.out, R"(erDiagram
    n_A["A"] {
        int id UK
    }
    n_B["B"]
    n_end["end"] {
        A a UK
    }
    n_A ||--o{ n_B : "1 -> 0..*"
    n_A |o--|{ n_end : "0..1 -> 1..* by A.ends"
    n_A }|--o| n_B : "2..5 -> 0..1 by A.b"
)");
    auto unknown = draw(kAB, "R");
    EXPECT_EQ(unknown.code, 1);
    EXPECT_EQ(unknown.out, "");
    EXPECT_EQ(unknown.err, "error: 'R' is not a relation\n");
}
