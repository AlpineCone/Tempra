#pragma once

#include <cstddef>
#include <mutex>
#include <string>

namespace tempra
{

/// Names each file on the error output when its turn comes, such as
/// "[3/57] source/shapes.c", for Tempra as well as for C and C++. Many
/// threads use the same one. The editor and the extension for Visual Studio Code
/// read these lines.
class Progress
{
public:
    explicit Progress(size_t count) : count(count) {}

    void start(const std::string& path);

    /// Whether anything is shown, which the user decides for the whole program.
    static bool isShown;

private:
    std::mutex lock;
    size_t count;
    size_t started = 0;
};

} // namespace tempra
