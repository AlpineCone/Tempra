// Classes and functions that keep what they get by reference, and others that do not.
#pragma once

#include <map>
#include <string>
#include <vector>

struct Box
{
    int value;

    explicit Box(int value) : value(value) {}
    ~Box() { value = -1; }

    Box& larger(Box& other) { return other.value > value ? other : *this; }
    Box& changed() const { return const_cast<Box&>(*this); }
};

class Keeper
{
public:
    Keeper() = default;
    explicit Keeper(const Box& box) : kept(&box) {}
    ~Keeper() {}

    void keep(const Box& box) { kept = &box; }
    int get() const { return kept->value; }
    bool isSame(const Box& box) const { return kept == &box; }

private:
    const Box* kept = nullptr;
};

class Label
{
public:
    explicit Label(const std::string& text) : text(text) {}
    ~Label() {}

private:
    std::string_view text;
};

class Cursor
{
public:
    explicit Cursor(const Box* box) : box(box) {}
    ~Cursor() {}
    int get() const { return box->value; }

private:
    const Box* box;
};

/// Copies what it gets.
class Shelf
{
public:
    Shelf() = default;
    ~Shelf() { delete first; }
    Shelf(const Shelf&) = delete;

    void add(const Box& box) { boxes.push_back(box); }
    Cursor open() const { return Cursor(&boxes[0]); }

private:
    std::vector<Box> boxes;
    Box* first = nullptr;
};

inline void link(Keeper& keeper, const Box& box)
{
    keeper.keep(box);
}

class Counter
{
public:
    Counter() : count(new int(0)) {}
    ~Counter() { delete count; }
    void add() { ++*count; }

private:
    int* count;
};

struct Plain
{
    int count = 0;
    std::vector<std::string> names;
};

inline int total = 0;
inline const int limit = 5;
inline std::vector<int> list;
