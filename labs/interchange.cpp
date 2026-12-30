#include "comparison.hpp"
#include "ss_options.hpp"
#include <string_view>
#include <string>

namespace {
// Compare a full canonical state in bounded RAM, also for the planetary
// fixture. Only the fresh private directory ever contains the extra file.
struct Scratch {
    lab::fs::path dir=lab::fs::current_path()/("meridian-compare-"+std::to_string(
        lab::Clock::now().time_since_epoch().count()));
    lab::fs::path raw=dir/"canonical.bin";
    Scratch() { lab::require(lab::fs::create_directory(dir),"scratch collision"); }
    ~Scratch() {
        std::error_code ignored;
        lab::fs::remove(raw,ignored);
        lab::fs::remove(dir,ignored);
    }
};
}

// Cross-toolchain test harness. A fresh path is mandatory for each writer.
// Verify with the other toolchain, then resume while retaining a local
// reference run with a different worker count at both checkpoints.
int main(int argc,char** argv) try {
    using namespace lab;
    require(argc>=3,"usage: interchange write|write-compact|relay|verify input-or-output [output] [--ss] [--world|--workshops|--world-workshops|--settlements|--world-settlements|--basins|--world-basins|--capital|--world-capital]");
    const std::string_view mode=argv[1];
    const fs::path path=argv[2];
    const bool write=mode=="write" || mode=="write-compact",relay=mode=="relay";
    bool compact=mode=="write-compact";
    const auto option=std::string_view(argv[argc-1]);
    const bool capital=option=="--capital" || option=="--world-capital";
    const bool basins=capital || option=="--basins" || option=="--world-basins";
    const bool local=basins || option=="--settlements" || option=="--world-settlements";
    const bool world=option=="--world-capital" || option=="--world-basins" ||
                     option=="--world" || option=="--world-workshops" || option=="--world-settlements";
    const bool work=local || option=="--workshops" || option=="--world-workshops";
    const bool fast=argc>=5 && std::string_view(argv[argc-2])=="--ss";
    require(!fast || (capital && !write),"--ss needs a capital reader");
    const auto count=argc-static_cast<int>(world || work)-static_cast<int>(fast);
    require((write || mode=="verify")?count==3:(relay && count==4),"bad interchange mode");
    constexpr U32 cities=4;
    const U32 rows=world?30'000'000:1'200'000;
    Stopwatch elapsed;
    Executor pool(write?1:4);
    auto clean=std::make_unique<Scenario>();
    std::unique_ptr<Execution> optimized;
    clean->initialize(rows,cities,1,pool,true,world?2u:1u,work?1u:0u,local,basins,capital);
    // A round trip must resume both the morning queue and the same
    // residents on their way home, after their work orders have settled.
    const Tick first=capital?310:110;
    const Tick second=capital?3'150:local?1'223:regions::restart;
    auto advance=[&](Scenario& w,Tick end,Execution* trial=nullptr) {
        while (w.calendar.now()<end) {
            if (trial) trial->step(w);
            else w.step(pool);
        }
        require(w.calendar.now()==end,"wrong boundary");
    };
    auto emit=[&](Scenario& w,const fs::path& out) {
        require(!fs::exists(out),"output already exists");
        WriteOptions options;
        options.block_bytes=archive_block_bytes;
        if (compact) options.packing=ArchivePacking::compact;
        const auto id=save_atomic(out,w.header(),[&](auto& writer){w.save(writer);},options);
        std::cout<<" emitted_tick="<<id.info.tick<<" crc32c="<<id.checksum
                 <<" bytes="<<fs::file_size(out);
    };
    std::cout<<"mode="<<mode<<" rows="<<rows<<" cities="<<cities<<" seed="<<Population::seed
             <<" regions="<<(world?2:1)<<" workshops="<<work<<" local="<<local<<" basins="<<basins
             <<" capital="<<capital<<" content="<<clean->header().content;
    if (write) {
        advance(*clean,first);
        emit(*clean,path);
    } else {
        const Tick at=relay?first:second;
        advance(*clean,at);
        ArchiveInput file(path);
        ArchiveReader reader(file,{world?4ULL<<30:256ULL<<20,128});
        auto loaded=Scenario::load(reader);
        require(loaded->header()==clean->header(),"incompatible world");
        if (fast) {
            optimized=std::make_unique<Execution>(8,6);
            Methods methods{8,Methods::candidate};
            methods.apply(*loaded);
            std::cout<<" trial_lanes=8 town_lanes=6";
            methods.print();
        }
        if (capital) {
            auto& c=loaded->cities.front();
            require(c.back && c.returning()==!relay && c.transport.counts().total()>0,
                "missing detailed journeys");
            if (relay) require(c.transport.counts().queued>0,"missing morning queues");
            else require(c.delivered==Crossing::requests && c.back->sent && !c.waiting_for_receipts(),
                "wrong homeward receipts");
            std::cout<<" street_active="<<c.transport.counts().total()<<" return_leg="<<c.returning();
        }
        std::cout<<" read_tick="<<at<<" crc32c="<<reader.identity().checksum;
        compact=reader.compact();
        std::cout<<" compact="<<compact;
        if (compact) {
            // The physical boundaries of compressed blocks depend on
            // individual writer calls. Compare the decoded canonical
            // stream, including headers, all payload bytes and checksums.
            Scratch decoded;
            save(*clean,decoded.raw);
            const auto count_bytes=compare_file(path,decoded.raw,true);
            std::cout<<" physical_bytes="<<fs::file_size(path)<<" byte_equal="<<count_bytes;
            compare(*loaded,decoded.raw);
        } else {
            compare(*clean,path);
            compare(*loaded,path);
        }
        if (relay) {
            advance(*loaded,second,optimized.get());
            emit(*loaded,argv[3]);
        }
        advance(*loaded,Population::period,optimized.get());
        advance(*clean,Population::period);
        const auto key=loaded->audit(1);
        require(clean->audit(1)==key,"foreign resume diverged");
        Scratch scratch;
        WriteOptions options;
        options.block_bytes=archive_block_bytes;
        save_atomic(scratch.raw,clean->header(),[&](ArchiveWriter& w){clean->save(w);},options);
        compare(*loaded,scratch.raw);
        std::cout<<" final_equal="<<fs::file_size(scratch.raw)<<" digest="<<key;
    }
    std::cout<<" elapsed_ms="<<elapsed.ms()<<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
