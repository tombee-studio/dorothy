/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
#include "../include/condition_text.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>

#include "../include/ast.hpp"
#include "../include/linear_prover.hpp"
#include "../include/syntax_dump.hpp"
#include "../include/z3_prover.hpp"

namespace proof {

using std::istream;
using std::ostream;

std::ostream *condition_log = nullptr;

static const char *const kRealNames[] = {"none", "any", "constant", "integer", "rounded", "add", "sub", "mul", "div"};
static const char *const kOpNames[] = {"eq", "lt", "le"};
static const char *const kAccessNames[] = {"read", "write", "lose"};

// ===== Writing =====

namespace {
class Writer {
    ostream &out;
    const vector<Atom> &atoms;
    std::map<int, int> numbers; // of the atoms that are written

    void use(int id) {
        if (id < 0 || !numbers.insert({id, 0}).second) return;
        for (int factor : atoms[id].factors) use(factor);
        use(atoms[id].real.a); use(atoms[id].real.b);
        use(atoms[id].real.integer);
    }
    void use(const Lin &l) { for (auto &term : l.terms) use(term.first); }
    void use(const Facts &facts) {
        for (auto list : {&facts.le, &facts.ne}) for (auto &l : *list) use(l);
    }
    void use(const Accesses &accesses) {
        for (auto &access : accesses) { use(access.array); use(access.index); use(access.value); }
    }

    string text(const Lin &l) const {
        string text = std::to_string(l.constant);
        for (auto &term : l.terms) text += "," + std::to_string(numbers.at(term.first)) + ":" + std::to_string(term.second);
        return text;
    }
    static string text(double value) {
        if (std::isnan(value)) return "nan";
        if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
        char digits[40];
        std::snprintf(digits, sizeof(digits), "%.17g", value);
        return digits;
    }
    void ids(const char *name, const std::set<int> &ids, bool all = true) {
        if (ids.empty()) return;
        out << name;
        for (int id : ids) if (all || numbers.count(id)) out << " " << numbers.at(id);
        out << "\n";
    }
    void rows(const char *name, const vector<Lin> &rows) { for (auto &l : rows) out << name << " " << text(l) << "\n"; }
    void access(const char *before, const ElementAccess &access) {
        out << before << kAccessNames[access.kind] << " " << access.memory << " " << text(access.array);
        if (access.kind != ElementAccess::LOSE) out << " " << text(access.index) << " " << text(access.value);
        out << "\n";
    }
    void atom(const Atom &atom) {
        auto limit = [&](long long n, bool known) { out << " " << (known ? std::to_string(n) : "-"); };
        auto &real = atom.real;
        if (!atom.factors.empty()) {
            out << "product";
            for (int factor : atom.factors) out << " " << numbers.at(factor);
        } else if (real.kind != Real::NONE) {
            out << "real " << kRealNames[real.kind];
            if (real.kind == Real::ANY || real.kind == Real::INTEGER) out << (real.single ? " float" : " double");
            if (real.kind == Real::CONSTANT) out << " " << text(real.value);
            if (real.kind == Real::INTEGER) out << " " << text(real.integer);
            if (real.a >= 0) out << " " << numbers.at(real.a);
            if (real.b >= 0) out << " " << numbers.at(real.b);
        } else {
            out << "atom";
            limit(atom.low, atom.low > kNoLow);
            limit(atom.high, atom.high < kNoHigh);
            limit(atom.least, atom.least != LLONG_MIN);
            limit(atom.greatest, atom.greatest != LLONG_MAX);
        }
        if (!atom.tag.empty()) out << " " << quoted(atom.tag);
        out << "\n";
    }
    void universal(const Assumption &assumption) {
        auto &fact = *assumption.fact;
        int first = 0;
        for (auto &entry : numbers) first += entry.first < fact.first;
        out << "universal " << assumption.position << (assumption.usable ? " usable " : " unusable ") << first << "\n";
        ids(" outer", fact.outer);
        for (size_t i = 0; i < fact.bound.size(); ++i)
            out << " bound " << numbers.at(fact.bound[i]) << " " << text(fact.ranges[i].first) << " " << text(fact.ranges[i].second) << "\n";
        for (auto &one : fact.never) {
            out << " case\n";
            rows("  le", one.le); rows("  ne", one.ne);
            for (auto &read : one.reads) access("  ", read);
        }
    }

public:
    Writer(ostream &out, const vector<Atom> &atoms) : out(out), atoms(atoms) {}
    void write(const Condition &c) {
        use(c.known); use(c.against);
        for (auto &fact : c.known.reals) { use(fact.a); use(fact.b); }
        if (c.known.elements) use(*c.known.elements);
        for (auto &assumption : c.known.universals) {
            auto &fact = *assumption.fact;
            for (int id : fact.outer) use(id);
            for (int id : fact.bound) use(id);
            for (auto &range : fact.ranges) { use(range.first); use(range.second); }
            for (auto &one : fact.never) {
                for (auto list : {&one.le, &one.ne}) for (auto &l : *list) use(l);
                use(one.reads);
            }
        }
        if (c.range) use(c.range->e);
        for (auto set : {&c.subject, &c.shown}) for (int id : *set) use(id);
        int count = 0;
        for (auto &entry : numbers) entry.second = count++;

        out << "condition";
        for (auto part : {&c.origin.location, &c.origin.target, &c.origin.text}) if (!part->empty()) out << " " << quoted(*part);
        out << "\n";
        for (auto &entry : numbers) atom(atoms[entry.first]);
        rows("le", c.known.le); rows("ne", c.known.ne);
        for (auto &fact : c.known.reals)
            out << (fact.holds ? "holds " : "fails ") << kOpNames[fact.op] << " " << numbers.at(fact.a) << " " << numbers.at(fact.b) << "\n";
        if (c.known.elements) for (auto &one : *c.known.elements) access("", one);
        for (auto &assumption : c.known.universals) universal(assumption);
        rows("against-le", c.against.le); rows("against-ne", c.against.ne);
        if (c.range) out << "range " << c.range->low << " " << c.range->high << " " << text(c.range->e) << "\n";
        ids("subject", c.subject);
        ids("shown", c.shown);
        if (c.replaced) ids("replaced", *c.replaced, false);
        if (!c.wants_example) out << "no-example\n";
        if (c.ignores_universals) out << "ignores-universals\n";
        if (c.brief) out << "brief\n";
        if (!c.vague.empty()) out << "vague " << quoted(c.vague) << "\n";
        if (!c.doubt.empty()) out << "doubt " << quoted(c.doubt) << "\n";
    }
    void write(const vector<Lin> &le, const vector<Lin> &ne) {
        for (auto list : {&le, &ne}) for (auto &l : *list) for (auto &term : l.terms) numbers.insert({term.first, 0});
        int count = 0;
        for (auto &entry : numbers) entry.second = count++;
        out << "rows\n";
        rows("le", le); rows("ne", ne);
    }
};
} // namespace

void write_condition(ostream &out, const Condition &c) { Writer(out, c.atoms).write(c); }
void write_rows(ostream &out, const vector<Lin> &rows, const vector<Lin> &different) { Writer(out, {}).write(rows, different); }

// ===== Reading =====

namespace {
[[noreturn]] void wrong(const string &line) { throw CompileError(("not a line of a condition: " + line).c_str()); }

// The fields of a line, which are separated by spaces. A text is in double quotes.
class Fields {
    const string &line;
    size_t at;

public:
    explicit Fields(const string &line) : line(line), at(line.find_first_not_of(' ')) {}
    bool more() const { return at < line.size(); }
    string word() {
        if (!more()) wrong(line);
        const size_t end = std::min(line.find(' ', at), line.size());
        const string word = line.substr(at, end - at);
        at = end + 1;
        return word;
    }
    bool text_follows() const { return more() && line[at] == '"'; }
    string text() {
        if (!text_follows()) return "";
        string text;
        if (line.find('"', at + 1) == string::npos) wrong(line);
        for (++at; line[at] != '"'; ++at) {
            if (line[at] != '\\') { text += line[at]; continue; }
            text += (char)std::stoi(line.substr(at + 1, 2), nullptr, 16);
            at += 2;
        }
        at += 2;
        return text;
    }
    long long number(const string &word) const {
        char *end;
        errno = 0;
        const long long n = std::strtoll(word.c_str(), &end, 10);
        if (word.empty() || *end || errno) wrong(line);
        return n;
    }
    long long number() { return number(word()); }
    long long limit(long long none) {
        const string text = word();
        return text == "-" ? none : number(text);
    }
    Lin lin() {
        const string text = word();
        Lin l;
        for (size_t at = 0, end; at <= text.size(); at = end + 1) {
            end = std::min(text.find(',', at), text.size());
            const string part = text.substr(at, end - at);
            const size_t colon = part.find(':');
            if (at && colon == string::npos) wrong(line);
            if (at) l.terms[(int)number(part.substr(0, colon))] = number(part.substr(colon + 1));
            else l.constant = number(part);
        }
        return l;
    }
};
int place_in(const char *const *names, int count, const string &name) {
    for (int i = 0; i < count; ++i) if (name == names[i]) return i;
    return -1;
}

struct Question {
    bool only_rows;
    vector<Atom> atoms;
    Facts known;
    Accesses elements;
    vector<std::shared_ptr<Universal>> universals;
    std::set<int> replaced;
    Condition c{atoms, known};

    explicit Question(bool only_rows) : only_rows(only_rows) {}
    Question(const Question &) = delete;

    static ElementAccess access(int kind, Fields &fields) {
        ElementAccess access{(ElementAccess::Kind)kind, {}, {}, {}};
        access.memory = (int)fields.number();
        access.array = fields.lin();
        if (kind != ElementAccess::LOSE) { access.index = fields.lin(); access.value = fields.lin(); }
        return access;
    }
    void add(const string &line) {
        Fields fields(line);
        const string name = fields.word();
        const int kind = place_in(kAccessNames, 3, name);
        if (line[0] == ' ') {
            if (universals.empty()) wrong(line);
            auto &fact = *universals.back();
            if (name == "case") { fact.never.push_back({}); return; }
            if (name == "outer") { while (fields.more()) fact.outer.insert((int)fields.number()); return; }
            if (name == "bound") {
                fact.bound.push_back((int)fields.number());
                const Lin low = fields.lin();
                fact.ranges.push_back({low, fields.lin()});
                return;
            }
            if (fact.never.empty()) wrong(line);
            auto &one = fact.never.back();
            if (kind >= 0) one.reads.push_back(access(kind, fields));
            else if (name == "le" || name == "ne") (name == "le" ? one.le : one.ne).push_back(fields.lin());
            else wrong(line);
        } else if (name == "atom") {
            Atom atom{"", fields.limit(kNoLow), fields.limit(kNoHigh)};
            atom.least = fields.limit(LLONG_MIN);
            atom.greatest = fields.limit(LLONG_MAX);
            atom.tag = fields.text();
            atoms.push_back(atom);
        } else if (name == "product") {
            Atom atom{"", kNoLow, kNoHigh};
            while (fields.more() && !fields.text_follows()) atom.factors.push_back((int)fields.number());
            atom.tag = fields.text();
            atoms.push_back(atom);
        } else if (name == "real") {
            Atom atom{"", kNoLow, kNoHigh};
            auto &real = atom.real;
            const int of = place_in(kRealNames, 9, fields.word());
            if (of <= 0) wrong(line);
            real.kind = (Real::Kind)of;
            if (of == Real::ANY || of == Real::INTEGER) real.single = fields.word() == "float";
            if (of == Real::CONSTANT) real.value = std::strtod(fields.word().c_str(), nullptr);
            if (of == Real::INTEGER) real.integer = fields.lin();
            if (of >= Real::ROUNDED) real.a = (int)fields.number();
            if (of >= Real::ADD) real.b = (int)fields.number();
            atom.tag = fields.text();
            atoms.push_back(atom);
        } else if (name == "holds" || name == "fails") {
            const int op = place_in(kOpNames, 3, fields.word());
            if (op < 0) wrong(line);
            const int a = (int)fields.number();
            known.reals.push_back({(RealFact::Op)op, a, (int)fields.number(), name == "holds"});
        } else if (kind >= 0) {
            elements.push_back(access(kind, fields));
        } else if (name == "universal") {
            universals.push_back(std::make_shared<Universal>());
            Assumption assumption{universals.back(), (size_t)fields.number()};
            assumption.usable = fields.word() == "usable";
            universals.back()->first = (int)fields.number();
            known.universals.push_back(assumption);
        } else if (name == "range") {
            const long long low = fields.number(), high = fields.number();
            c.range = Range{fields.lin(), low, high};
        } else if (name == "subject" || name == "shown" || name == "replaced") {
            auto &ids = name == "subject" ? c.subject : name == "shown" ? c.shown : replaced;
            while (fields.more()) ids.insert((int)fields.number());
        }
        else if (name == "le") known.le.push_back(fields.lin());
        else if (name == "ne") known.ne.push_back(fields.lin());
        else if (name == "against-le") c.against.le.push_back(fields.lin());
        else if (name == "against-ne") c.against.ne.push_back(fields.lin());
        else if (name == "no-example") c.wants_example = false;
        else if (name == "ignores-universals") c.ignores_universals = true;
        else if (name == "brief") c.brief = true;
        else if (name == "vague") c.vague = fields.text();
        else if (name == "doubt") c.doubt = fields.text();
        else wrong(line);
    }

    static void write(ostream &out, const Model &example) {
        if (example.empty()) return;
        out << "  example";
        for (auto &entry : example) out << " " << entry.first << ":" << entry.second;
        out << "\n";
    }
    void finish() { // after the last line
        if (!elements.empty()) known.elements = std::make_shared<Accesses>(elements);
        if (!replaced.empty()) c.replaced = &replaced;
    }
    // `number` is the place of the question in the file, from 1.
    void answer(ostream &out, int number, const Prover &prover) {
        const size_t before = linear::numbers_used();
        if (only_rows) {
            static const char *const answers[] = {"impossible", "possible", "unsure"};
            string text = "too-complex";
            Model example;
            try { text = answers[linear::solve(known.le, known.ne, example)]; } catch (const linear::TooComplex &) {}
            out << number << " " << text << " " << linear::numbers_used() - before << "\n";
            if (text == "possible") write(out, example);
            return;
        }
        static const char *const kinds[] = {"proved", "violated", "unproved"};
        const Verdict v = prover.prove(c), final = conclude(c, v);
        out << number << " " << kinds[v.kind] << " " << linear::numbers_used() - before << "\n";
        if (v.second) out << "  by Z3\n";
        write(out, v.example);
        if (!v.involved.empty()) {
            out << "  involved";
            for (int id : v.involved) out << " " << id;
            out << "\n";
        }
        if (!v.reason.empty()) out << "  reason " << quoted(v.reason) << "\n";
        if (final.kind != v.kind || final.reason != v.reason) out << "  concluded " << kinds[final.kind] << " " << quoted(final.reason) << "\n";
    }
    void write_smt(ostream &out, int number) const {
        if (only_rows) return;
        std::set<int> ids;
        const string script = to_smt(c, ids);
        bool products = false;
        out << number << " atoms";
        for (int id : ids) {
            out << " " << id;
            products = products || !c.atoms[id].factors.empty();
        }
        out << "\n" << script;
        if (products) out << "without limits\n" << to_smt(c, ids, false);
    }
};

void read_questions(istream &in, const std::function<void(Question &, int)> &use) {
    std::unique_ptr<Question> question;
    int count = 0;
    auto done = [&](Question &question) {
        question.finish();
        use(question, ++count);
    };
    string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const bool only_rows = line == "rows";
        if (only_rows || line == "condition" || line.compare(0, 10, "condition ") == 0) {
            if (question) done(*question);
            question = std::make_unique<Question>(only_rows);
        } else if (question) {
            question->add(line);
        } else {
            wrong(line);
        }
    }
    if (question) done(*question);
}
} // namespace

void prove_conditions(istream &in, ostream &out) {
    const LinearProver prover;
    read_questions(in, [&](Question &question, int number) { question.answer(out, number, prover); });
}

void write_smt(istream &in, ostream &out) {
    read_questions(in, [&](Question &question, int number) { question.write_smt(out, number); });
}

void ask_z3(istream &in, ostream &out, double seconds) {
    Z3Usage usage;
    usage.seconds = seconds;
    const LinearProver linear;
    const Z3Prover z3(usage);
    const ProverPair prover(linear, z3);
    read_questions(in, [&](Question &question, int number) { question.answer(out, number, prover); });
    out << usage.text() << "\n" << usage.json() << "\n";
}

} // namespace proof
