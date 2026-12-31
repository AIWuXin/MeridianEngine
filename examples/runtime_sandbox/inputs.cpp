#include "rivergate.hpp"
#include <algorithm>
#include <bit>
#include <fstream>
#include <sstream>

namespace river {
namespace {
using Text=std::string_view;
constexpr std::array<Text,12> commands{"","dispatch","capacity","road","erase_road","spawn","retire",
    "supply","place","remove","buy","move"};
constexpr std::array<U,12> widths{0,1,2,4,1,0,1,3,2,1,1,2};
constexpr std::array<Text,7> topics{"command","roads","entities","supply","transit","ledger","production"};
constexpr std::array<Text,29> reasons{"submitted","opened","closed","added","removed","capacity","invalid",
    "occupied","in_use","missing","no_supply","connected","disconnected","created","retired","migrated",
    "reserved","shipped","queued","blocked","admitted","arrived","received","started","completed","sold",
    "insufficient","full","overflow"};
U phase(Op op) {
    switch (op) {
    case Op::spawn: case Op::retire: case Op::remove: case Op::place: case Op::move:return 0;
    case Op::capacity: case Op::road: case Op::erase_road: case Op::supply:return 1;
    case Op::dispatch:return 2;
    case Op::buy:return 3;
    }
    throw std::invalid_argument("unknown operation");
}
}
void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
std::string_view name(Op op) {return commands.at(static_cast<U>(op));}
std::string_view name(Topic t) {return topics.at(static_cast<U>(t));}
std::string_view name(Reason r) {
    if (r==Reason::duplicate) return "duplicate";
    if (r==Reason::placed) return "placed";
    return reasons.at(static_cast<U>(r));
}
std::string Input::line() const {
    std::ostringstream out;
    out<<tick<<' '<<sequence<<' '<<name(op);
    for (auto x:args) {
        out<<' ';
        if (op==Op::place) out<<std::bit_cast<std::int32_t>(x);
        else out<<x;
    }
    return out.str();
}
meridian::Command Input::command() const {
    const auto code=static_cast<U>(op);
    require(code && code<widths.size() && args.size()==widths[code],"unknown operation or argument count");
    return {{tick,phase(op),1,sequence,code},args};
}
std::vector<Input> read_inputs(const std::filesystem::path& path) {
    std::ifstream file(path);
    require(file.good(),"cannot open input file");
    std::vector<Input> result;
    std::string text;
    U n=0;
    while (std::getline(file,text)) {
        ++n;
        std::istringstream row(text.substr(0,text.find('#')));
        row>>std::ws;
        if (row.eof()) continue;
        Input in;
        std::string op;
        if (!(row>>in.tick>>in.sequence>>op)) throw std::runtime_error("invalid input line "+std::to_string(n));
        const auto it=std::find(commands.begin()+1,commands.end(),op);
        if (it==commands.end()) throw std::runtime_error("unknown operation on line "+std::to_string(n));
        in.op=static_cast<Op>(it-commands.begin());
        while (true) {
            row>>std::ws;
            if (row.eof()) break;
            std::int64_t value=0;
            if (!(row>>value) || value<(in.op==Op::place?INT32_MIN:0) ||
                value>(in.op==Op::place?std::int64_t{INT32_MAX}:std::int64_t{UINT32_MAX}))
                throw std::runtime_error("invalid argument on line "+std::to_string(n));
            in.args.push_back(static_cast<U>(value));
        }
        static_cast<void>(in.command());
        result.push_back(std::move(in));
    }
    require(file.eof(),"cannot read inputs");
    return result;
}
void save_inputs(const std::filesystem::path& path,std::span<const Input> records) {
    std::ofstream file(path,std::ios::trunc);
    for (const auto& input:records) file<<input.line()<<'\n';
    file.close();
    require(file.good(),"cannot write inputs");
}
bool Session::submit(std::span<const Input> batch) {
    std::vector<meridian::Command> values;
    values.reserve(batch.size());
    for (const auto& input:batch) values.push_back(input.command());
    return engine_.submit(values);
}
} // namespace river
