#include "shapes.hpp"

namespace shapes
{

int count = 0;

Shape::Shape(std::string name) : title(std::move(name))
{
    ++count;
}

Shape::Shape(const Shape& other) : color(other.color), title(other.title), tagged(other.tagged)
{
    ++count;
}

Shape::~Shape()
{
    --count;
}

Shape& Shape::tag(int number)
{
    tagged = number;
    return *this;
}

int add(int a, int b, int c)
{
    return a + b + c;
}

double add(double a, double b)
{
    return a + b;
}

std::string greet(const std::string& name)
{
    return "hello " + name;
}

size_t lengthOf(std::string_view text)
{
    return text.size();
}

void change(int& number)
{
    number *= 2;
}

double total(const Shape& a, const Shape& b)
{
    return a.area() + b.area();
}

std::unique_ptr<Shape> make(int side)
{
    return std::make_unique<Square>(side);
}

int sum(const std::vector<int>& numbers)
{
    int result = 0;
    for (const int each : numbers)
    {
        result += each;
    }
    return result;
}

std::vector<std::string> words()
{
    return {"one", "two", "a much longer word than fits into a small string"};
}

int parse(const std::string& text)
{
    if (text.empty())
    {
        throw std::invalid_argument("nothing to parse");
    }
    if (text == "7")
    {
        throw 7;
    }
    if (text[0] < '0' || text[0] > '9')
    {
        throw std::out_of_range("no number: " + text);
    }
    return std::stoi(text);
}

} // namespace shapes
