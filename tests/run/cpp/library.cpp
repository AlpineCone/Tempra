#include <charconv>
#include <filesystem>
#include <format>
#include <future>
#include <map>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

struct Base
{
    virtual ~Base() = default;
};

struct Derived : Base
{
    int number = 7;
};

} // namespace

/// Uses parts of the library that need more than headers.
extern "C" int useLibrary(void)
{
    int fine = 0;
    try
    {
        throw std::runtime_error("thrown");
    }
    catch (const std::exception& error)
    {
        fine += error.what() == std::string("thrown");
    }
    try
    {
        std::vector<int> numbers;
        numbers.at(3) = 1;
    }
    catch (const std::out_of_range&)
    {
        ++fine;
    }
    const std::unique_ptr<Base> object = std::make_unique<Derived>();
    fine += dynamic_cast<Derived*>(object.get())->number == 7;
#ifdef __APPLE__
    fine += 2; // These two need a newer macOS than Tempra does.
#else
    const std::map<std::string, double> known = {{"pi", 3.14159}};
    fine += std::format("{:.3f} {}", known.at("pi"), 0.1) == "3.142 0.1";
    double parsed = 0;
    const std::string text = "2.5e3";
    std::from_chars(text.data(), text.data() + text.size(), parsed);
    fine += parsed == 2500;
#endif
    fine += std::regex_replace("a1b2", std::regex("[0-9]"), "#") == "a#b#";
#ifdef __wasm__
    fine += 2; // A page has no threads and no files.
#else
    fine += std::async(std::launch::async, [] { return 5; }).get() == 5;
    fine += std::filesystem::exists(".");
#endif
    return fine;
}
