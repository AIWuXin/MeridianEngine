// Off the timing path. Replays a single input stream against two live worlds.
// The serial reference retains the general solver and does not publish frames.
#include "comparison.hpp"
#include "replay_check.hpp"
#include "traffic_frame.hpp"
#include "ss_options.hpp"
#include "temporal.hpp"
#ifdef _WIN32
#include "lane_placement.hpp"
#endif
#include <future>
#include <string_view>

namespace {
using namespace lab;
struct Scratch {
    fs::path dir=fs::current_path()/("meridian-ss-"+std::to_string(Clock::now().time_since_epoch().count()));
    fs::path file=dir/"a.bin",other=dir/"b.bin",background=dir/"frozen.bin",stable;
    bool preserve=false;
    Scratch() {require(fs::create_directory(dir),"comparison directory occupied");}
    ~Scratch() {
        std::error_code ignored;
        if (!preserve || file!=stable) fs::remove(file,ignored);
        if (!preserve || other!=stable) fs::remove(other,ignored);
        fs::remove(background,ignored);
        fs::remove(dir,ignored);
    }
    void next() {
        // Never overwrite the last verified checkpoint when serializing
        // the next boundary. Keep at most two raw files during a run.
        if (file==stable) std::swap(file,other);
    }
};

std::unique_ptr<Scenario> load_candidate(const fs::path& path,
                                         Scenario::Reader mode=Scenario::Reader::standard) {
    ArchiveInput file(path);
    ArchiveReader reader(file,{4ULL<<30,256});
    return Scenario::load(reader,mode);
}

struct Diagnostics {
    bool registered=false,ss_oracle=false;
    fs::path from,export_to;
    U32 interval{};
    Temporal temporal;
    bool drop_event=false;
    bool pinned=false,by_class=false;
};

struct Observer {
    planet::Camera camera{6'371'000,{1280,720}};
    std::unique_ptr<city::StreetCapture> poses;
    std::unique_ptr<TrafficFrame> view=std::make_unique<TrafficFrame>();
    U32 publications{};
    void publish(const Scenario& s,U32 mode) {
        if (!mode) return;
        const auto now=s.calendar.now();
        if (!poses && s.capital) poses=std::make_unique<city::StreetCapture>(*s.capital);
        if (mode==2) {
            const planet::Frame target{district_sites().centers.at(118)};
            planet::Camera start{camera.radius(),camera.viewport()};
            const planet::Flight flight(start,target,1.);
            flight.sample(camera,static_cast<double>(now%600)/599.);
        }
        if (mode==3) camera.set_zoom((now/64)%2?17.7:0.);
        if (now%(camera.zoom()>10.?20:2)) return;
        U32 place=UINT32_MAX;
        if (s.settlements) {
            const auto n=s.settlements->bands().places;
            place=s.settlements->first();
            if (mode!=1) place+=static_cast<U32>(now*37%(n-place));
        }
        extract(s,*view,static_cast<U32>(now%Crossing::requests),no_link,true,place,poses.get());
        require(view->boundary==now && camera.pick(camera.center()).has_value(),"bad observer boundary");
        ++publications;
    }
};

// Inject two identical input keys before dispatch. Recovery must be possible
// at the very same tick and before any roster, transport or work advances.
void duplicate(Scenario& s,Executor& pool,RegisteredScenario* sim=nullptr) {
    const auto before=s.header();
    const Event closure{before.tick,0,0,0,1};
    require(s.calendar.push(closure),"failed to stage duplicate");
    bool rejected=false;
    try {
        if (sim) static_cast<void>(sim->window(s,2));
        else s.step(pool);
    } catch (const std::runtime_error&) {rejected=true;}
    require(rejected && s.header()==before && s.calendar.cancel(closure)==2 &&
            s.calendar.push(closure),"duplicate command was not atomic");
}

struct Accounting {
    U64 sent{},admitted{},arrived{},hits{},receipts{},moves{};
    void add(const proof::TrafficLog& log) {
        sent+=log.requests.size();
        admitted+=log.admissions.size();
        arrived+=log.arrivals.size();
    }
    void add(const proof::StepLog& log) {
        for (const auto& city:log.cities) {add(city);receipts+=city.receipts.size();}
        add(log.region);
        receipts+=log.region.receipts.size();
        for (const auto& town:log.wakes) add(town);
        hits+=log.work.hits.size();
        moves+=log.moves.size();
    }
};

void run(U32 rows,U32 lanes,U32 days,U32 mode,Tick stop,Methods methods,U32 town_lanes,
         const Diagnostics& diagnostic) {
    const bool small=rows==Crossing::roster;
    const U32 cities=small?1:4,region=small?0:rows==30'000'000?2:1;
    const bool expanded=!small;
    require(small || (rows>=600'000 && rows%1000==0),"unsupported replay profile");
    std::cout<<"ss_replay version=1 seed="<<Population::seed<<" rows="<<rows
             <<" cities="<<cities<<" days="<<days<<" until="<<stop
             <<" reference_lanes="<<(diagnostic.ss_oracle?lanes:1)<<" lanes="<<lanes<<" camera="<<mode
             <<" grain="<<methods.grain<<" flags="<<methods.flags
             <<" town_lanes="<<town_lanes
             <<" exhaustive="<<small<<" input=bridge_cycle_v1"<<std::endl;
    const auto temporal=diagnostic.temporal;
    const bool windows=temporal.enabled(Temporal::windows);
    temporal.print();
    require(!windows || diagnostic.registered,"window probe needs runtime");
    Scratch scratch;
    const bool direct=diagnostic.ss_oracle;
    Execution oracle(direct?lanes:1,direct?town_lanes:0);
    auto& serial=oracle.main;
    Executor::WorkerSetup setup;
#ifdef _WIN32
    std::optional<bench::OnCores> owner;
    if (diagnostic.pinned || diagnostic.by_class) {
        require(windows && !small,"lane placement needs a split runtime window");
        setup=bench::place_lanes(lanes,town_lanes,owner,diagnostic.by_class);
    }
#endif
    Execution dispatch(lanes,town_lanes,diagnostic.registered,temporal.enabled(Temporal::split),
                       temporal.enabled(Temporal::flows),temporal.policy(),setup);
    auto& pool=dispatch.main;
    auto reference=std::make_unique<Scenario>();
    auto trial=std::make_unique<Scenario>();
    if (diagnostic.from.empty()) {
        reference->initialize(rows,cities,days,serial,true,region,1,!small,!small,expanded);
        trial->initialize(rows,cities,days,pool,true,region,1,!small,!small,expanded);
        if (!small && !direct) reference->settlements=std::make_unique<daily::Settlements>(
            reference->settlements->bands(),false,false);
    } else {
        reference=load_candidate(diagnostic.from,direct?Scenario::Reader::standard:Scenario::Reader::reference);
        trial=load_candidate(diagnostic.from);
        require(reference->population.rows.size()==rows && reference->cities.size()==cities &&
                reference->workshops && reference->freight.size()==cities &&
                bool(reference->capital)==expanded && bool(reference->districts)==!small &&
                (small || (reference->weighted() && reference->districts->physical()==(region==2))) &&
                reference->calendar.now()<stop &&
                BridgePlan{days,BridgePlan::all(cities)}.matches(reference->calendar,cities),
                "checkpoint does not match replay parameters");
        std::cout<<"replay_from="<<reference->calendar.now()<<" interval="<<diagnostic.interval;
        compare(*reference,diagnostic.from);
        compare(*trial,diagnostic.from);
        std::cout<<std::endl;
    }
    if (direct) methods.apply(*reference);
    methods.apply(*trial);
    temporal.apply(*trial);
    dispatch.attach(*trial);
    // Preserve the historical control. In a temporal trial the mask
    // alone selects the caches, both initially and after each reload.
    if (!temporal.flags) for (auto& c:trial->cities) c.prepare_alternative();
    proof::StepLog a;
    std::vector<proof::StepLog> output(temporal.width);
    for (auto& row:output) row.delay=true;
    U64 event_steps=0,observations=0,multi=0,multi_ticks=0;
    bool dropped=false;
    proof::Difference diff;
    const auto begin=trial->calendar.now();
    diff.tick=begin;
    if (begin) diff.last_input="snapshot/"+std::to_string(begin);
    Observer observer;
    Accounting counts;
    std::future<ArchiveId> writer;
    ArchiveId frozen{};
    U64 snapshots=0,bytes=0,pauses=0,batches=0,reads=0;
    auto join=[&] {
        if (!writer.valid()) return;
        require(writer.get()==frozen,"wrong frozen archive id");
        const auto n=compare_file(scratch.background,scratch.file,true);
        std::cout<<"background_equal="<<n<<" tick="<<frozen.info.tick<<std::endl;
        bytes+=n;
        ++snapshots;
    };
    auto checkpoint=[&](Tick at) {
        join();
        scratch.next();
        const auto id=save(*reference,scratch.file);
        std::cout<<"checkpoint="<<at<<" crc="<<id.checksum;
        compare(*trial,scratch.file);
        bytes+=fs::file_size(scratch.file);
        ++snapshots;
        std::cout<<std::endl;
        if (at==110) {
            auto image=trial->snapshot(&pool);
            frozen=id;
            writer=std::async(std::launch::async,[&,capture=std::move(image)] {
                WriteOptions options;
                options.packing=ArchivePacking::compact;
                return save_atomic(scratch.background,capture.header,[&](ArchiveWriter& w) {
                    capture.save(w);
                },std::move(options));
            });
        }
        if (at==100 || at==Population::period/2) {
            const bool corrupt=small && at==100;
            if (corrupt) {
                fs::resize_file(scratch.file,fs::file_size(scratch.file)-1);
                bool rejected=false;
                try {trial=load_candidate(scratch.file);} catch (const ArchiveError&) {rejected=true;}
                require(rejected && save(*reference,scratch.file)==id,"truncated archive accepted");
                compare(*trial,scratch.file);
                std::cout<<" corrupt_rejected=1\n";
            }
            auto restored=load_candidate(scratch.file);
            std::cout<<"resume="<<at;
            compare(*restored,scratch.file);
            std::cout<<std::endl;
            trial=std::move(restored);
            methods.apply(*trial);
            temporal.apply(*trial);
            dispatch.attach(*trial);
            ++reads;
        }
        diff.checkpoint=at;
        scratch.stable=scratch.file;
    };
    // 50 ms at 20 Hz produces exactly 'speed' steps. The serial oracle
    // still advances one step at a time. A batch never bypasses input.
    FixedClock host(20);
    constexpr std::array<U32,8> speed{1,0,17,3,100,1,0,48};
    try {
        checkpoint(begin);
        while (trial->calendar.now()<stop) {
            const auto before=trial->header();
            host.accrue(std::chrono::milliseconds(50),speed[batches++%speed.size()]);
            if (!host.due()) {
                observer.publish(*trial,mode);
                require(trial->header()==before,"paused clock advanced");
                ++pauses;
            }
            while (host.due() && trial->calendar.now()<stop) {
                const auto tick=diff.tick=trial->calendar.now();
                if (tick==Crossing::close_at) duplicate(*trial,pool,windows?dispatch.runtime.get():nullptr);
                Tick moved=1;
                if (windows) {
                    Tick end=std::min({stop,tick+host.due(),tick+temporal.width});
                    // Do not cross any scheduled observation, reload, or
                    // periodic full-memory comparison.
                    for (auto cut:{100u,101u,110u,1300u,1301u,regions::closure-1,
                                  regions::closure,regions::opening-1,regions::opening})
                        if (cut>tick) end=std::min<Tick>(end,cut);
                    end=std::min(end,(tick/1000+1)*1000);
                    end=std::min(end,tick+1+(128-tick%128)%128);
                    if (diagnostic.interval)
                        end=std::min(end,begin+((tick-begin)/diagnostic.interval+1)*diagnostic.interval);
                    moved=dispatch.runtime->window(*trial,end-tick,nullptr,output,temporal.width==1).steps;
                    require(moved && moved<=end-tick,"invalid replay interval");
                    if (moved>1) {++multi;multi_ticks+=moved;}
                } else dispatch.step(*trial,nullptr,&output[0]);
                for (Tick i=0;i<moved;++i) {
                    diff.tick=tick+i;
                    auto& b=output[i];
                    oracle.step(*reference,nullptr,&a);
                    if (!reference->batch.empty()) {
                        const auto& e=reference->batch.back();
                        diff.last_input=std::to_string(e.tick)+"/"+std::to_string(e.phase)+"/"+
                            std::to_string(e.source)+"/"+std::to_string(e.sequence)+"/"+std::to_string(e.payload);
                    }
                    if (diagnostic.drop_event && !dropped && !b.cities[0].admissions.empty()) {
                        b.cities[0].admissions.pop_back();
                        dropped=true;
                    }
                    diff.events(a,b);
                    ++event_steps;
                    counts.add(a);
                }
                // A slice can share a physical page with a later slice.
                // Compare complete pages only after both clocks agree.
                // Each family is written just once per day. Intervals end
                // before the next day, so the account times still apply.
                for (Tick i=0;i+1<moved;++i) {
                    diff.tick=tick+i;
                    diff.roster(reference->population,trial->population,false);
                }
                diff.tick=tick+moved-1;
                host.consume(moved);
                diff.boundary(*reference,*trial,small);
                ++observations;
                observer.publish(*trial,mode);
                const auto at=tick+moved,phase=at%Population::period;
                if (at%1000==0) {
                    std::cout<<"boundary="<<at<<" city="<<reference->cities[0].digest
                             <<" freight="<<reference->freight[0].checksum<<" workshops="<<reference->workshops->signature();
                    if (!small) std::cout<<" regions="<<reference->districts->signature()
                                        <<" villages="<<reference->settlements->totals().digest;
                    std::cout<<std::endl;
                }
                if (at==100 || at==101 || at==110 || at==1300 || at==1301 ||
                    (!small && (at==regions::closure-1 || at==regions::closure ||
                                at==regions::opening-1 || at==regions::opening)) ||
                    phase==0 || phase==Population::period/2 || at==stop ||
                    (diagnostic.interval && (at-begin)%diagnostic.interval==0)) checkpoint(at);
            }
        }
        join();
        if (stop==Tick{days}*Population::period) {
            const auto digest=reference->audit(days);
            diff.value("audit",0,digest,trial->audit(days));
            std::cout<<"audit="<<digest<<'\n';
        }
    } catch (...) {
        std::cerr<<"commit="<<MERIDIAN_REPLAY_BASE<<" scene=bridge_cycle_v1 seed="<<Population::seed
                 <<" expected_boundary="<<reference->calendar.now()<<" actual_boundary="<<trial->calendar.now()
                 <<" replay tick="<<diff.tick<<" last_equal_snapshot="<<diff.checkpoint
                 <<" recent_input="<<diff.last_input<<" rows="<<rows<<" lanes="<<lanes
                 <<" days="<<days<<" camera="<<mode<<" until="<<stop<<" grain="<<methods.grain
                 <<" flags="<<methods.flags<<" town_lanes="<<town_lanes<<'\n';
        std::cerr<<"reproduce=meridian_replay "<<rows<<' '<<lanes<<' '<<days<<' '<<mode<<' '<<std::max(diff.tick+1,trial->calendar.now())
                 <<' '<<methods.grain<<' '<<methods.flags<<' '<<town_lanes;
        if (!diagnostic.from.empty()) {
            std::cerr<<" --from "<<diagnostic.from;
            if (diagnostic.interval) std::cerr<<' '<<diagnostic.interval;
        }
        if (diagnostic.drop_event) std::cerr<<" --drop-event";
        if (diagnostic.pinned) std::cerr<<" --pin-lanes";
        if (diagnostic.by_class) std::cerr<<" --group-town-cores";
        if (temporal.flags) std::cerr<<" --temporal "<<temporal.flags<<' '<<temporal.width;
        if (diagnostic.registered) std::cerr<<(direct?" --runtime-ss":" --runtime");
        std::cerr<<'\n';
        if (!scratch.stable.empty() && !diagnostic.drop_event) {
            scratch.preserve=true;
            std::cerr<<"verified_checkpoint="<<scratch.stable<<'\n';
        }
        throw;
    }
    if (!diagnostic.export_to.empty())
        require(fs::copy_file(scratch.stable,diagnostic.export_to),"checkpoint export failed");
    require(event_steps==stop-begin && !diagnostic.drop_event,"incomplete differential");
    if (windows) {
        const auto stats=dispatch.runtime->stats();
        require(stats.windows.ranges==multi && stats.windows.range_ticks==multi_ticks &&
                stats.windows.singles+multi==observations,"missing runtime proof coverage");
        std::cout<<"compared_event_steps="<<event_steps<<" observations="<<observations
                 <<" fast_ranges="<<multi<<" fast_ticks="<<multi_ticks
                 <<" grouped_town_calls="<<stats.systems.back().bulk_calls<<'\n';
    }
    dispatch.report(stop-begin,*trial);
    memory();
    std::cout<<"steps="<<stop-begin<<" batches="<<batches<<" pauses="<<pauses<<" publications="<<observer.publications
             <<" snapshots="<<snapshots<<" compared_bytes="<<bytes<<" reads="<<reads
             <<" departures="<<counts.sent<<" admissions="<<counts.admitted
             <<" arrivals="<<counts.arrived<<" settlements="<<counts.receipts
             <<" moves="<<counts.moves<<" completions="<<counts.hits<<" differences=0 result=PASS\n";
}
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    Diagnostics diagnostic;
    if (argc>1) {
        const std::string_view option=argv[argc-1];
        diagnostic.ss_oracle=option=="--runtime-ss";
        diagnostic.registered=diagnostic.ss_oracle || option=="--runtime";
        if (diagnostic.registered) --argc;
    }
    diagnostic.temporal=Temporal::parse(argc,argv);
#ifdef _WIN32
    if (argc>9) {
        const std::string_view option=argv[argc-1];
        diagnostic.pinned=option=="--pin-lanes";
        diagnostic.by_class=option=="--group-town-cores";
        if (diagnostic.pinned || diagnostic.by_class) --argc;
    }
#endif
    if (argc>9 && std::string_view(argv[argc-1])=="--drop-event") {
        diagnostic.drop_event=true;
        --argc;
    }
    if (argc>9) {
        const std::string_view command=argv[9];
        if (argc==11 && command=="--export") {
            diagnostic.export_to=argv[10];
            require(!diagnostic.export_to.empty() && !fs::exists(diagnostic.export_to),"expected a new file");
        } else if ((argc==11 || argc==12) && command=="--from") {
            diagnostic.from=argv[10];
            require(!diagnostic.from.empty(),"missing checkpoint path");
            if (argc==12) diagnostic.interval=number(argv[11],1,3*Population::period);
        } else throw std::runtime_error("usage: replay rows lanes days camera stop grain flags town_lanes "
                                       "[--from checkpoint [interval] | --export new_file]");
    }
    const auto rows=argc>1?number(argv[1],100'000,30'000'000):100'000;
    const auto lanes=argc>2?number(argv[2],1,32):4;
    const auto days=argc>3?number(argv[3],1,3):1;
    const auto mode=argc>4?number(argv[4],0,3):0;
    const auto end=days*Population::period;
    run(rows,lanes,days,mode,argc>5?number(argv[5],1,end):end,
        {argc>6?number(argv[6],1,65536):12,argc>7?number(argv[7],0,Methods::supported):Methods::candidate},
        argc>8?number(argv[8],0,lanes-1):0u,diagnostic);
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
