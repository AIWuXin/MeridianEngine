#include "trace.hpp"
#include <charconv>
#include <iostream>
#include <sstream>

namespace river {
namespace {
Topic target(Op op) {
    switch (op) {
    case Op::capacity: case Op::road: case Op::erase_road:return Topic::roads;
    case Op::dispatch:return Topic::transit;
    case Op::supply:return Topic::supply;
    case Op::buy:return Topic::ledger;
    default:return Topic::entities;
    }
}
void prefix(std::ostream& out,const View& v,Tick step,Tick at,std::string_view module,Id object,
            std::string_view reason) {
    out<<"{\"v\":\"0.4.0\",\"scene\":\"rivergate\",\"seed\":"<<v.seed
       <<",\"unit\":\"tick\",\"step\":"<<step<<",\"boundary\":"<<v.now<<",\"at\":"<<at
       <<",\"module\":\""<<module<<"\",\"object\":"<<object<<",\"reason\":\""<<reason<<'"';
}
void inventory(std::ostream& out,const View& v) {
    out<<",\"west_grain\":"<<v.west<<",\"east_grain\":"<<v.east<<",\"bread\":"<<v.bread
       <<",\"wood\":"<<v.wood<<",\"sold\":"<<v.sold<<",\"working_for\":"<<v.active
       <<",\"progress\":"<<v.progress<<",\"waiting\":"<<v.waiting<<",\"shipments\":"<<v.in_flight;
}
void status(std::ostream& out,const View& v,Id id) {
    const auto row=v.actors.row(v.actors.find({domain,id}));
    out<<",\"present\":"<<(row?"true":"false");
    if (!row) return;
    out<<",\"kind\":"<<row->kind<<",\"group\":"<<row->group<<",\"slot\":"<<row->entity.handle.slot
       <<",\"generation\":"<<row->entity.handle.generation;
    if (const auto* p=v.person(id)) {
        if (p->journey) {
            const auto& j=*p->journey;
            constexpr std::array<std::string_view,4> stage{"pending","queued","moving","blocked"};
            out<<",\"stage\":\""<<stage.at(static_cast<U>(j.stage))<<"\",\"node\":"<<j.node
               <<",\"road\":"<<(j.link==meridian::no_link?0:v.roads.at(j.link).id)
               <<",\"ready\":"<<j.ready<<",\"entered\":"<<j.entered<<",\"due\":"<<j.due
               <<",\"waited\":"<<j.waited<<",\"hops\":"<<j.hops;
        } else out<<",\"stage\":\""<<(p->done?"complete":p->arrived?"delivered":"idle")<<'"';
    }
}
// The comparison reader consumes this program's flat JSONL schema only.
// Values used as context are integer fields or fixed ASCII identifiers.
std::string field(const std::string& line,const char* key) {
    const auto label=std::string("\"")+key+"\":";
    const auto begin=line.find(label);
    require(begin!=std::string::npos,"missing trace field");
    const auto index=begin+label.size();
    require(index<line.size(),"truncated trace");
    const auto end=line.find_first_of(",}",index);
    require(end!=std::string::npos && end>index,"invalid trace");
    return line.substr(index,end-index);
}
bool next(std::ifstream& in,std::string& line,Tick from,Tick& tick,std::string& input) {
    while (std::getline(in,line)) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        require(!line.empty() && line.front()=='{' && line.back()=='}',"trace is not Rivergate JSONL");
        const auto raw=field(line,"step");
        auto parsed=std::from_chars(raw.data(),raw.data()+raw.size(),tick);
        require(parsed.ec==std::errc{} && parsed.ptr==raw.data()+raw.size(),"invalid trace tick");
        if (tick>=from) return true;
        if (field(line,"module")=="\"command\"") input=line;
    }
    require(in.eof(),"trace read failure");
    line.clear();
    return false;
}
}
Trace::Trace(const std::filesystem::path& path,Tick from,Id only):out_(path),from_(from),only_(only) {
    require(out_.good(),"cannot open trace");
}
void Trace::record(const View& v) {
    require(v.now>0,"no transition at tick zero");
    if (v.now-1<from_) return;
    std::size_t command=0;
    for (const auto& f:v.facts) {
        if (only_ && only_!=f.object && f.topic!=Topic::command && f.topic!=Topic::roads) continue;
        prefix(out_,v,f.step,f.at,name(f.topic),f.object,name(f.reason));
        out_<<",\"first\":"<<f.first<<",\"second\":"<<f.second;
        if (f.topic==Topic::command) {
            const auto op=static_cast<Op>(f.first);
            out_<<",\"op\":\""<<name(op)<<"\",\"sequence\":"<<f.second
                <<",\"target\":\""<<name(target(op))<<'"';
            // Only trusted opcode text and integer values. This is the
            // executed command, independent of input file whitespace.
            if (!v.applied.empty()) out_<<",\"input\":\""<<v.applied.at(command++).line()<<'"';
        }
        if (f.topic==Topic::transit && (f.reason==Reason::admitted || f.reason==Reason::queued))
            out_<<",\"road\":"<<f.first<<(f.reason==Reason::admitted?",\"exit\":" : ",\"ready\":")<<f.second;
        out_<<"}\n";
    }
    const auto who=only_?only_:tracked;
    prefix(out_,v,v.now-1,v.now,"world",who,"boundary");
    status(out_,v,who);
    inventory(out_,v);
    out_<<",\"bridge\":"<<(v.main_open?"true":"false")<<",\"signal\":"<<v.signal
        <<",\"actors_revision\":"<<v.actor_version<<",\"roads_revision\":"<<v.road_version
        <<",\"surface_revision\":"<<v.surface_version<<"}\n";
    require(out_.good(),"trace write failure");
}
void Trace::close() {
    out_.close();
    require(out_.good(),"trace close failure");
}
bool compare(const std::filesystem::path& expected_file,const std::filesystem::path& actual_file,Tick from) {
    std::ifstream left(expected_file),right(actual_file);
    require(left.good() && right.good(),"cannot read comparison traces");
    std::string a,b,prior_a="null",prior_b="null";
    Id lines=0;
    while (true) {
        Tick ta{},tb{};
        const auto has_a=next(left,a,from,ta,prior_a),has_b=next(right,b,from,tb,prior_b);
        if (!has_a && !has_b) break;
        // With a missing step, the later lookahead is not evidence or
        // input at the first divergent boundary. Prefer a changed command
        // to an unrelated observation at the same step.
        const bool here_a=has_a && (!has_b || ta<=tb);
        const bool here_b=has_b && (!has_a || tb<=ta);
        const bool cmd_a=here_a && field(a,"module")=="\"command\"";
        const bool cmd_b=here_b && field(b,"module")=="\"command\"";
        if (cmd_a) prior_a=a;
        if (cmd_b) prior_b=b;
        if (a!=b) {
            const auto& line=here_b && (cmd_b || !cmd_a)?b:a;
            const auto module=field(line,"module");
            const auto target_module=module=="\"command\"" && line.find("\"target\":")!=std::string::npos
                ?field(line,"target"):module;
            std::cout<<"{\"equal\":false,\"first_difference\":"<<field(line,"step")
                     <<",\"module\":"<<target_module<<",\"object\":"<<field(line,"object")
                     <<",\"expected\":"<<(here_a?a:"null")<<",\"actual\":"<<(here_b?b:"null")
                     <<",\"recent_expected_input\":"<<prior_a<<",\"recent_input\":"<<prior_b<<"}\n";
            return false;
        }
        ++lines;
    }
    require(lines!=0,"empty comparison interval");
    std::cout<<"{\"equal\":true,\"from\":"<<from<<",\"records\":"<<lines<<"}\n";
    return true;
}
void summary(std::ostream& out,const View& v,Id query) {
    prefix(out,v,v.now,v.now,"state",query,"query");
    status(out,v,query);
    inventory(out,v);
    out<<",\"work_ticks\":"<<work_ticks<<",\"bridge\":"<<(v.main_open?"true":"false")
       <<",\"road_version\":"<<v.road_version<<",\"actor_version\":"<<v.actor_version
       <<",\"surface_version\":"<<v.surface_version<<"}\n";
}
void expected(const View& v,bool closure) {
    require(v.now>=default_end && v.west==58 && !v.east && v.bread==6 && v.wood==58 && !v.sold &&
            v.main_open && v.supplies && !v.in_flight && !v.waiting && !v.active &&
            v.road_version==(closure?2u:0u),"unexpected branch inventory or edit count");
    for (Id id=tracked;id<tracked+6;++id) require(v.person(id) && v.person(id)->done,"missing completion");
}
} // namespace river
