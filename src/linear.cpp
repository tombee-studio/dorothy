/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/linear.hpp"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <numeric>

namespace linear {

typedef __int128 Wide;

template <class T> static T add(T a, T b) {
    T r;
    if (__builtin_add_overflow(a, b, &r)) throw TooComplex();
    return r;
}
template <class T> static T mul(T a, T b) {
    T r;
    if (__builtin_mul_overflow(a, b, &r)) throw TooComplex();
    return r;
}
template <class T> static T negative(T a) { return mul<T>(a, -1); } // the smallest number has no opposite
template <class T> static T floor_div(T a, T b) { // b > 0
    T q = a / b;
    return a % b < 0 ? q - 1 : q;
}

// ===== Linear expressions =====

Lin number(long long value) { Lin l; l.constant = value; return l; }
Lin atom(int id) { Lin l; l.terms[id] = 1; return l; }
Lin combine(Lin a, const Lin &b, long long factor) {
    a.constant = add(a.constant, mul(b.constant, factor));
    for (auto &term : b.terms) {
        long long c = add(a.terms[term.first], mul(term.second, factor));
        if (c) a.terms[term.first] = c; else a.terms.erase(term.first);
    }
    return a;
}
Lin scaled(const Lin &a, long long factor) { return combine(Lin(), a, factor); }
Lin replaced(const Lin &l, int id, const Lin &value) {
    auto it = l.terms.find(id);
    if (it == l.terms.end()) return l;
    long long factor = it->second;
    Lin rest = l;
    rest.terms.erase(id);
    return combine(rest, value, factor);
}

// ===== Solver =====

long long value_in(const Lin &l, const Model &model) {
    long long sum = l.constant;
    for (auto &term : l.terms) {
        auto it = model.find(term.first);
        sum = add(sum, mul(term.second, it == model.end() ? 0 : it->second));
    }
    return sum;
}

static thread_local size_t used = 0;
size_t numbers_used() { return used; }

// Rows for solve_le(): the factors of all atoms, and a constant. The constants are
// wide, as the limits of `long` are often added to each other. This is where the
// checks of contracts spend most of their time.
namespace {
class Table {
    size_t _width;
    vector<long long> _cells;
    vector<Wide> _constants;
    vector<size_t> _hashes;         // of the factors; the opposite factors have the opposite hash
    vector<unsigned short> _places; // the rows by their hash, each plus 1

    // Where the row with these factors (or, with -1, with the opposite ones) is, or would be.
    size_t place_of(const long long *row, size_t hash, long long sign) const {
        size_t at = (hash >> 32) % _places.size();
        for (; _places[at]; at = (at + 1) % _places.size()) {
            const size_t other = _places[at] - 1;
            if (_hashes[other] != hash) continue;
            const long long *cells = this->row(other);
            size_t i = 0;
            while (i < _width && (sign > 0 ? row[i] == cells[i] : (size_t)row[i] + (size_t)cells[i] == 0)) ++i;
            if (i == _width) break;
        }
        return at;
    }
public:
    static const size_t kMostRows = 600;
    Table(size_t atoms, size_t rows) : _width(atoms), _places(64) { _cells.reserve((rows + 1) * _width); }
    size_t size() const { return _hashes.size(); }
    const long long *row(size_t i) const { return _cells.data() + i * _width; }
    Wide constant(size_t i) const { return _constants[i]; }
    // The factors of a row to fill in, followed by add().
    long long *next() {
        _cells.resize((size() + 1) * _width);
        return _cells.data() + size() * _width; // without atoms, there are no cells
    }
    // Adds the row from next(). Of two with the same factors, only the one that says
    // more is kept. Returns false if there are too many.
    bool add(Wide constant) {
        used += _width;
        const long long *cells = row(size());
        size_t hash = 0;
        for (size_t i = 0; i < _width; ++i) hash += (size_t)cells[i] * ((2 * i + 1) * 0x9E3779B97F4A7C15ull);
        size_t at = place_of(cells, hash, 1);
        if (_places[at]) {
            Wide &other = _constants[_places[at] - 1];
            other = std::max(other, constant);
            return true;
        }
        if (size() == kMostRows) return false;
        _hashes.push_back(hash);
        _constants.push_back(constant);
        _places[at] = (unsigned short)size();
        if (2 * size() > _places.size()) {
            _places.assign(2 * _places.size(), 0);
            for (size_t i = 0; i < size(); ++i) _places[place_of(row(i), _hashes[i], 1)] = (unsigned short)(i + 1);
        }
        return true;
    }
    // Whether the row with the opposite factors says that this one is not only <= 0, but 0.
    bool is_zero(size_t i) const {
        const size_t at = _places[place_of(row(i), 0 - _hashes[i], -1)];
        return at && _constants[at - 1] == -_constants[i];
    }
};
}

// Fourier-Motzkin elimination. Where an atom is equal to something, it is replaced.
static Answer solve_le(const vector<Lin> &given, Model &model) {
    vector<int> atoms;
    for (auto &row : given) for (auto &term : row.terms) atoms.push_back(term.first);
    std::sort(atoms.begin(), atoms.end());
    atoms.erase(std::unique(atoms.begin(), atoms.end()), atoms.end());
    const size_t count = atoms.size();
    bool too_many = false;
    // Adds the row from next(). Returns false if it is impossible.
    auto add = [&](Table &table, long long *row, Wide constant) {
        long long divisor = 0;
        for (size_t i = 0; i < count && divisor != 1; ++i) if (row[i]) divisor = std::gcd(divisor, row[i]);
        if (!divisor) return constant <= 0;
        if (divisor > 1) {
            for (size_t i = 0; i < count; ++i) row[i] /= divisor;
            constant = negative(floor_div<Wide>(negative(constant), divisor)); // the sum is an integer
        }
        too_many = !table.add(constant) || too_many;
        return true;
    };
    Table now(count, given.size());
    for (auto &l : given) {
        long long *row = now.next();
        std::fill(row, row + count, 0);
        for (auto &term : l.terms) row[std::lower_bound(atoms.begin(), atoms.end(), term.first) - atoms.begin()] = term.second;
        if (!add(now, row, l.constant)) return IMPOSSIBLE;
    }
    struct Step { size_t atom; Table with; };
    vector<Step> eliminated;
    while (true) {
        if (too_many) return UNSURE;
        if (!now.size()) break;
        vector<pair<long long, long long>> uses(count);
        for (size_t r = 0; r < now.size(); ++r) {
            const long long *row = now.row(r);
            for (size_t i = 0; i < count; ++i) if (row[i]) (row[i] > 0 ? uses[i].first : uses[i].second)++;
        }
        size_t best = 0, equal = now.size(); // `equal`: the row that says what the atom is
        long long cost = LLONG_MAX;
        for (size_t i = 0; i < count; ++i) {
            if (!uses[i].first && !uses[i].second) continue;
            const long long c = uses[i].first * uses[i].second - uses[i].first - uses[i].second;
            if (c < cost) { cost = c; best = i; }
        }
        for (size_t r = 0; r < now.size() && equal == now.size(); ++r) { // others could be fractions
            const long long factor = now.row(r)[best];
            if ((factor == 1 || factor == -1) && now.is_zero(r)) equal = r;
        }
        Table with(count, equal < now.size() ? 2 : uses[best].first + uses[best].second), next(count, now.size());
        // Adds the sum of both rows, without the atom.
        auto combined = [&](const Table &a, size_t x, long long p, const Table &b, size_t y, long long q) {
            long long *row = next.next();
            const long long *left = a.row(x), *right = b.row(y);
            for (size_t i = 0; i < count; ++i) row[i] = linear::add(mul(left[i], p), mul(right[i], q));
            return add(next, row, linear::add(mul<Wide>(a.constant(x), p), mul<Wide>(b.constant(y), q)));
        };
        for (size_t r = 0; r < now.size(); ++r) {
            const long long *row = now.row(r);
            if (row[best] && equal < now.size()) {
                if (!combined(now, r, 1, now, equal, now.row(equal)[best] > 0 ? negative(row[best]) : row[best])) return IMPOSSIBLE;
                continue;
            }
            Table &to = row[best] ? with : next;
            std::copy(row, row + count, to.next());
            to.add(now.constant(r));
        }
        if (equal < now.size()) for (int sign : {1, -1}) {
            long long *row = with.next();
            for (size_t i = 0; i < count; ++i) row[i] = mul<long long>(now.row(equal)[i], sign);
            with.add(now.constant(equal) * sign);
        } else for (size_t a = 0; a < with.size(); ++a) for (size_t b = 0; b < with.size(); ++b) {
            const long long p = with.row(a)[best], n = with.row(b)[best];
            if (p > 0 && n < 0 && !combined(with, a, negative(n), with, b, p)) return IMPOSSIBLE;
        }
        eliminated.push_back({best, std::move(with)});
        now = std::move(next);
    }
    vector<long long> values(count);
    for (auto step = eliminated.rbegin(); step != eliminated.rend(); ++step) {
        Wide low = LLONG_MIN, high = LLONG_MAX;
        for (size_t r = 0; r < step->with.size(); ++r) {
            const long long *row = step->with.row(r), c = row[step->atom];
            Wide sum = step->with.constant(r);
            for (size_t i = 0; i < count; ++i) if (i != step->atom && row[i]) sum = linear::add(sum, (Wide)row[i] * values[i]);
            const Wide most = negative(sum); // c * x <= most
            if (c > 0) high = std::min(high, floor_div<Wide>(most, c));
            else low = std::max(low, negative(floor_div<Wide>(most, -(Wide)c)));
        }
        if (low > high) return UNSURE; // only fractions or larger numbers would do
        model[atoms[step->atom]] = values[step->atom] = (long long)(low > 0 ? low : high < 0 ? high : 0);
    }
    return POSSIBLE;
}

Answer solve(vector<Lin> rows, const vector<Lin> &different, Model &model, int depth) {
    model.clear();
    Answer answer = solve_le(rows, model);
    if (answer != POSSIBLE) return answer;
    for (auto &l : different) {
        if (value_in(l, model) != 0) continue;
        if (depth > 8) return UNSURE;
        auto below = rows, above = rows;
        below.push_back(combine(l, number(1), 1));
        above.push_back(combine(scaled(l, -1), number(1), 1));
        Answer a = solve(below, different, model, depth + 1);
        if (a == POSSIBLE) return a;
        Answer b = solve(above, different, model, depth + 1);
        if (b == POSSIBLE) return b;
        return a == IMPOSSIBLE && b == IMPOSSIBLE ? IMPOSSIBLE : UNSURE;
    }
    return POSSIBLE;
}

} // namespace linear
