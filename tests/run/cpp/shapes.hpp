#pragma once

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

/// A plain value, which can be copied byte by byte.
struct Vec2
{
    float x = 0;
    float y = 0;

    Vec2() = default;
    Vec2(float x, float y) : x(x), y(y) {}

    float dot(const Vec2& other) const { return x * other.x + y * other.y; }
    void scale(float by) { x *= by, y *= by; }
    Vec2 operator-() const { return {-x, -y}; }
    Vec2 operator-(const Vec2& other) const { return {x - other.x, y - other.y}; }
    bool operator==(const Vec2&) const = default;

    static Vec2 unit() { return {1, 0}; }
    static constexpr int dimensions = 2;
};

inline Vec2 operator+(const Vec2& a, const Vec2& b)
{
    return {a.x + b.x, a.y + b.y};
}

inline Vec2 operator*(const Vec2& a, float by)
{
    return {a.x * by, a.y * by};
}

namespace shapes
{

enum class Color
{
    Red,
    Green = 5,
};

enum Style
{
    Thin,
    Thick,
};

constexpr double pi = 3.25;
extern int count; ///< How many shapes there are.

class Shape
{
public:
    explicit Shape(std::string name);
    Shape(const Shape& other);
    virtual ~Shape();

    virtual double area() const = 0;
    virtual void grow(int by, int times = 1) = 0;
    const std::string& name() const { return title; }
    void rename(const std::string& to) { title = to; }
    std::string_view shortName() const { return std::string_view(title).substr(0, 3); }
    Shape& tag(int number);
    int tagOf() const { return tagged; }

    Color color = Color::Red;

private:
    std::string title;
    int tagged = 0;
};

class Square : public Shape
{
public:
    explicit Square(int side) : Shape("square"), side(side) {}
    Square(std::string name, int side) : Shape(std::move(name)), side(side) {}

    double area() const override { return side * side; }
    void grow(int by, int times = 1) override { side += by * times; }
    int& width() { return side; }
    const int& width() const { return side; }
    Square twice() const { return Square(name() + "!", side * 2); }

private:
    int side;
};

int add(int a, int b = 10, int c = 100);
double add(double a, double b);
std::string greet(const std::string& name);
size_t lengthOf(std::string_view text);
void change(int& number);
double total(const Shape& a, const Shape& b);
std::unique_ptr<Shape> make(int side);
int sum(const std::vector<int>& numbers);
std::vector<std::string> words();
int parse(const std::string& text);

namespace inner
{
inline int deep(Color color) { return static_cast<int>(color); }
} // namespace inner

template <typename T, int size> struct Box
{
    T items[size];
    int count() const { return size; }
    T first() const { return items[0]; }
    auto all() const
    {
        T sum{};
        for (const T& each : items)
        {
            sum += each;
        }
        return sum;
    }
};

template <typename T> T largest(T a, T b)
{
    return a < b ? b : a;
}

} // namespace shapes
