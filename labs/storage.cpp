#include "comparison.hpp"
#include <array>

namespace {
using namespace lab;
struct Scratch {
    fs::path root=fs::current_path()/("meridian-storage-"+std::to_string(
        Clock::now().time_since_epoch().count()));
    fs::path raw=root/"raw.bin",file=root/"test.bin";
    Scratch() { require(fs::create_directory(root),"scratch directory collision"); }
    ~Scratch() {
        std::error_code ignored;
        fs::remove(file,ignored);
        fs::remove(raw,ignored);
        fs::remove(root,ignored);
    }
};
void inspect(const Scenario& world,Scratch& scratch,U32 rounds) {
    auto image=world.snapshot();
    auto emit=[&](ArchiveWriter& out){image.save(out);};
    const auto base=save_atomic(scratch.raw,image.header,emit);
    const auto length=fs::file_size(scratch.raw);
    for (U32 i=0;i<rounds*2;++i) {
        const bool compact=((i+i/2)%2)==0;
        U64 written=0;
        WriteOptions options;
        options.progress=[&](U64 physical){written=physical;};
        if (compact) options.packing=ArchivePacking::compact;
        Stopwatch clock;
        const auto id=save_atomic(scratch.file,image.header,emit,std::move(options));
        const auto save_ms=clock.ms();
        require(id==base && written==fs::file_size(scratch.file),"storage mismatch");
        Stopwatch load;
        std::ifstream stream(scratch.file,std::ios::binary);
        ArchiveReader reader(stream,{4ULL<<30,256});
        auto next=Scenario::load(reader);
        const auto load_ms=load.ms();
        require(reader.identity()==id && reader.compact()==compact,"restored identity mismatch");
        std::cout<<"tick="<<image.header.tick<<" round="<<i/2<<" compact="<<compact
                 <<" bytes="<<written<<" ratio="<<static_cast<double>(written)/static_cast<double>(length)
                 <<" save_ms="<<save_ms<<" load_ms="<<load_ms<<" checksum="<<id.checksum;
        compare(*next,scratch.raw);
        std::cout<<std::endl;
    }
}
}
int main(int argc,char** argv) try {
    using namespace lab;
    const auto n=argc>1?number(argv[1],600'000,30'000'000):1'200'000;
    const auto rounds=argc>2?number(argv[2],1,10):1;
    const auto days=argc>3?number(argv[3],1,360):1;
    std::cout<<"storage rows="<<n<<" seed="<<Population::seed<<" lanes=4 cities=4 days="<<days
             <<" iterations="<<rounds<<" buffer=2097152 os_cache=warm"<<std::endl;
    Executor pool(4);
    Scenario world;
    Scratch scratch;
    world.initialize(n,4,days,pool,true,argc>4?number(argv[4],1,2):1u);
    for (U32 i=0;i<days*Population::period;++i) {
        world.step(pool);
        if (i==109 || i+1==days*Population::period) inspect(world,scratch,rounds);
    }
    memory();
    std::cout<<"result=PASS digest="<<world.audit(days)<<'\n';
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
