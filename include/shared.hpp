/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#pragma once

#include <initializer_list>
#include <memory>

// A container whose copies are the same object until one of them changes. The
// verifier copies what is known on a path at every expression, and most copies
// change little of it or nothing. See docs/spec/verification-conditions.md, 2.10.
//
// Everything but `change()` and what uses it only reads. A reference to an
// element must not be used after the container that it is from was changed.
template <class T> class Shared {
    std::shared_ptr<T> value; // null if it is empty

public:
    Shared() {}
    Shared(const T &from) { if (!from.empty()) value = std::make_shared<T>(from); }
    Shared(std::initializer_list<typename T::value_type> from) : Shared(T(from)) {}

    const T &get() const {
        static const T none{};
        return value ? *value : none;
    }
    operator const T &() const { return get(); }
    auto begin() const { return get().begin(); }
    auto end() const { return get().end(); }
    bool empty() const { return get().empty(); }
    size_t size() const { return get().size(); }
    template <class K> auto find(const K &key) const { return get().find(key); }
    template <class K> size_t count(const K &key) const { return get().count(key); }
    template <class K> const auto &at(const K &key) const { return get().at(key); }
    const auto &operator[](size_t i) const { return get()[i]; } // not for maps, where it would add an element

    // The container for changes. Do not keep the result: the next copy of this shares it again.
    T &change() {
        if (!value) value = std::make_shared<T>();
        else if (value.use_count() > 1) value = std::make_shared<T>(*value);
        return *value;
    }
    template <class E> void push_back(const E &element) { change().push_back(element); }
    void clear() { value = nullptr; }
};
