#include "trace.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <future>
#include <iostream>
#include <map>

namespace {
using namespace river;
using Clock=std::chrono::steady_clock;
using Path=std::filesystem::path;
double elapsed(Clock::time_point before) {
    return std::chrono::duration<double,std::milli>(Clock::now()-before).count();
}
template<class T> T number(std::string_view text) {
    T value{};
    auto x=std::from_chars(text.data(),text.data()+text.size(),value);
    require(x.ec==std::errc{} && x.ptr==text.data()+text.size(),"expected unsigned integer");
    return value;
}
struct Options {
    Settings config;
    Path load,input,record,save,checkpoint,trace,timing,left,right;
    Tick stop=default_end,cut=UINT64_MAX,from=0,batch=1;
    Id query=tracked,only=0;
    std::string expect;
};
// Keep file arguments in the platform's native encoding. Only flags,
// numeric arguments and branch names need a narrow ASCII spelling.
using Arg=Path::value_type;
std::string flag(const Arg* raw) {
    std::string result;
    for (;*raw;++raw) {
        require(static_cast<unsigned>(*raw)<=127u,"expected ASCII option or number");
        result.push_back(static_cast<char>(*raw));
    }
    return result;
}
Options parse(int argc,Arg** argv) {
    Options opts;
    for (int i=1;i<argc;++i) {
        const auto op=flag(argv[i]);
        auto take=[&]() {if (++i>=argc) throw std::runtime_error("missing argument for "+std::string(op));return argv[i];};
        if (op=="--lanes") opts.config.lanes=number<U>(flag(take()));
        else if (op=="--grain") opts.config.grain=number<U>(flag(take()));
        else if (op=="--seed") opts.config.seed=number<Id>(flag(take()));
        else if (op=="--jitter") opts.config.jitter=true;
        else if (op=="--reverse") opts.config.reverse=true;
        else if (op=="--to") opts.stop=number<Tick>(flag(take()));
        else if (op=="--from") opts.from=number<Tick>(flag(take()));
        else if (op=="--batch") opts.batch=number<Tick>(flag(take()));
        else if (op=="--save-at") {opts.cut=number<Tick>(flag(take()));opts.checkpoint=take();}
        else if (op=="--load") opts.load=take();
        else if (op=="--input") opts.input=take();
        else if (op=="--record") opts.record=take();
        else if (op=="--trace") opts.trace=take();
        else if (op=="--only") opts.only=number<Id>(flag(take()));
        else if (op=="--query") opts.query=number<Id>(flag(take()));
        else if (op=="--save") opts.save=take();
        else if (op=="--timing") {opts.timing=take();opts.config.profile=true;}
        else if (op=="--measure") opts.timing=take();
        else if (op=="--expect") {opts.expect=flag(take());require(opts.expect=="A" || opts.expect=="B","expected A or B");}
        else if (op=="--compare") {opts.left=take();opts.right=take();}
        else throw std::runtime_error("unknown option "+std::string(op));
    }
    require(opts.batch && opts.config.grain && opts.config.lanes && opts.config.lanes<=32,"invalid granularity or lane count");
    return opts;
}
struct Durations {
    // Quantiles describe the last 8192 observations. Totals and peaks
    // below cover the entire run, including samples outside this window.
    static constexpr std::size_t limit=8192;
    std::vector<double> recent;
    double peak{};
    Id count{},last_ns{};
    void add(double ms) {
        if (recent.size()<limit) recent.push_back(ms);
        else recent[count%limit]=ms;
        ++count;
        peak=std::max(peak,ms);
    }
    double quantile(U q) const {
        if (recent.empty()) return 0;
        auto sorted=recent;
        const auto at=(q*sorted.size()-1)/100;
        std::nth_element(sorted.begin(),sorted.begin()+static_cast<std::ptrdiff_t>(at),sorted.end());
        return sorted[at];
    }
};
struct Metrics {
    double init{},load{},advance{},freeze{},save{},drain{},audit{},wall{};
    Durations samples;
    std::map<U,Durations> systems;
    std::vector<meridian::RoadResult> edits;
    void profile_step(const Session& world) {
        for (const auto& sys:world.engine().stats().systems) {
            auto& series=systems[sys.id];
            if (sys.calls>series.count) series.add(static_cast<double>(sys.nanoseconds-series.last_ns)/1.e6);
            series.last_ns=sys.nanoseconds;
        }
        world.engine().inspect<State>(world_key,[&](const State& current) {
            edits.insert(edits.end(),current.edits.begin(),current.edits.end());
        });
    }
    void write(const Path& path,const Session& s) const {
        const auto stats=s.engine().stats();
        std::ofstream file(path);
        file<<"{\"v\":\"0.5.0\",\"scene\":\"rivergate\",\"time_unit\":\"wall_ms\",\"steps\":"<<stats.completed
            <<",\"init\":"<<init<<",\"restore\":"<<load<<",\"advance_with_diagnostics\":"<<advance
            <<",\"freeze\":"<<freeze<<",\"save\":"<<save<<",\"drain\":"<<drain<<",\"audit\":"<<audit
            <<",\"wall\":"<<wall<<",\"wait\":"<<static_cast<double>(stats.wait_ns)/1.e6
            <<",\"fallback_steps\":"<<stats.fallback_steps<<",\"joins\":"<<stats.joins;
        file<<",\"boundary\":"<<s.now()<<",\"lanes\":"<<stats.primary_lanes+stats.independent_lanes
            <<",\"profiled\":"<<(samples.count?"true":"false");
        if (samples.count) {
            file<<",\"quantile_samples\":"<<samples.recent.size()<<",\"batch_p50\":"<<samples.quantile(50)
                <<",\"batch_p99\":"<<samples.quantile(99)<<",\"batch_max\":"<<samples.peak;
        }
        file<<",\"systems\":[";
        bool comma=false;
        for (const auto& sys:stats.systems) {
            if (comma) file<<',';
            file<<"{\"id\":"<<sys.id<<",\"calls\":"<<sys.calls;
            if (const auto row=systems.find(sys.id);row!=systems.end() && sys.calls) {
                const double total=static_cast<double>(sys.nanoseconds)/1.e6;
                file<<",\"total\":"<<total<<",\"mean\":"<<total/static_cast<double>(sys.calls)
                    <<",\"p99\":"<<row->second.quantile(99)<<",\"max\":"<<static_cast<double>(sys.longest_ns)/1.e6;
            }
            file<<'}';
            comma=true;
        }
        file<<"],\"road_edits\":[";
        comma=false;
        for (auto impact:edits) {
            constexpr std::array<std::string_view,3> names{"none","adjacency_rebuild","all_origins"};
            if (comma) file<<',';
            file<<"{\"origins\":"<<impact.origins<<",\"partitions\":"<<impact.partitions
                <<",\"invalidated_entries\":"<<impact.invalidated_entries<<",\"replanned\":"<<impact.replanned
                <<",\"fallback\":\""<<names.at(static_cast<U>(impact.fallback))
                <<"\",\"wall_ms\":"<<static_cast<double>(impact.elapsed_ns)/1.e6<<'}';
            comma=true;
        }
        file<<"]}\n";
        file.close();
        require(file.good(),"cannot save timing");
    }
};

int run(const Options& options) {
    if (!options.left.empty()) return compare(options.left,options.right,options.from)?0:2;
    const auto start=Clock::now();
    Metrics times;
    Session world(options.config);
    times.init=elapsed(start);
    if (!options.load.empty()) {
        const auto restore=Clock::now();
        world.load(options.load);
        times.load=elapsed(restore);
    }
    require(world.now()<=options.stop,"target precedes current boundary");
    require(options.checkpoint.empty() || (options.cut>=world.now() && options.cut<=options.stop),
            "checkpoint outside run");
    std::vector<Input> commands;
    if (!options.input.empty()) commands=read_inputs(options.input);
    require(world.submit(commands),"duplicate or late command");
    if (!options.record.empty()) save_inputs(options.record,commands);
    std::optional<Trace> trace;
    if (!options.trace.empty()) trace.emplace(options.trace,options.from,options.only);
    std::future<double> writer;
    const auto advancing=Clock::now();
    for (;;) {
        if (!options.checkpoint.empty() && world.now()==options.cut) {
            const auto begin=Clock::now();
            auto image=world.engine().freeze();
            times.freeze=elapsed(begin);
            writer=std::async(std::launch::async,[state=std::move(image),path=options.checkpoint] {
                const auto writing=Clock::now();
                state.save(path);
                return elapsed(writing);
            });
        }
        if (world.now()==options.stop) break;
        auto count=std::min(options.stop-world.now(),options.batch);
        if (world.now()<options.cut) count=std::min(count,options.cut-world.now());
        if (trace || options.config.profile) count=1;
        const auto begin=options.config.profile?Clock::now():Clock::time_point{};
        require(world.engine().advance(count)==count,"stopped before target");
        if (trace) trace->record(world.view());
        if (options.config.profile) {
            times.profile_step(world);
            times.samples.add(elapsed(begin));
        }
    }
    if (trace) trace->close();
    times.advance=elapsed(advancing);
    if (writer.valid()) {
        const auto drain=Clock::now();
        times.save=writer.get();
        times.drain=elapsed(drain);
    }
    const auto audit=Clock::now();
    world.audit();
    const auto v=world.view();
    if (!options.expect.empty()) expected(v,options.expect=="B");
    times.audit=elapsed(audit);
    if (!options.save.empty()) {
        const auto freeze=Clock::now();
        auto image=world.engine().freeze();
        times.freeze+=elapsed(freeze);
        const auto saving=Clock::now();
        image.save(options.save);
        times.save+=elapsed(saving);
    }
    times.wall=elapsed(start);
    if (!options.timing.empty()) times.write(options.timing,world);
    summary(std::cout,v,options.query);
    return 0;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    if (argc==2 && flag(argv[1])=="--help") {
        std::cout<<"rivergate [--seed N --lanes N --grain N --jitter --reverse] [--load FILE]\n"
                 <<"  [--input FILE --record FILE] [--to T --batch N] [--save FILE --save-at T FILE]\n"
                 <<"  [--query ID --trace FILE --from T --only ID] [--expect A|B] [--timing FILE | --measure FILE]\n"
                 <<"rivergate --compare EXPECTED.jsonl ACTUAL.jsonl [--from T]\n";
        return 0;
    }
    return run(parse(argc,argv));
} catch(const std::exception& e) {
    std::cerr<<"rivergate: "<<e.what()<<'\n';
    return 1;
}
