#pragma once
#include "rivergate.hpp"
#include <fstream>

namespace river {
class Trace {
    std::ofstream out_;
    Tick from_;
    Id only_;
public:
    explicit Trace(const std::filesystem::path& path,Tick from=0,Id only=0);
    void record(const View& view);
    void close();
};
bool compare(const std::filesystem::path& expected,const std::filesystem::path& actual,Tick from=0);
void summary(std::ostream& out,const View& view,Id query);
void expected(const View& view,bool closure);
} // namespace river
