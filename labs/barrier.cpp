#include "metrics.hpp"
#include <meridian/executor.hpp>
#include <meridian/time.hpp>
#include <array>

// Useful when tuning the small-job path. Check a digest over every round.
// Work is counted in dependent mix operations, independent across blocks.
int main(int argc,char** argv) try {
    using namespace meridian;
    using namespace lab;
    const auto lanes=argc>1?number(argv[1],1,64):4;
    const auto rounds=argc>2?number(argv[2],1,100000):5000;
    Executor pool(lanes);
    struct alignas(64) Result { std::uint64_t value=0,pad[7]{}; };
    std::array<Result,128> blocks{};
    std::cout<<"lanes="<<lanes<<" rounds="<<rounds<<" warmup=0\n";
    for (unsigned count:{2u,4u,64u}) {
        for (unsigned depth:{1u,2048u}) {
            Samples samples;
            samples.data.reserve(rounds);
            std::uint64_t digest=0;
            for (unsigned i=0;i<rounds;++i) {
                Stopwatch timer;
                pool.run(count,1,[&](unsigned index,Range range) {
                    auto key=draw(123,i,index,0);
                    for (unsigned d=0;d<depth;++d) key=mix64(key);
                    blocks[range.begin].value=key;
                });
                samples.add(timer.ms());
                for (unsigned j=0;j<count;++j) digest=mix64(digest+blocks[j].value);
            }
            auto expected=std::uint64_t{};
            for (unsigned i=0;i<rounds;++i) for (unsigned j=0;j<count;++j) {
                auto key=draw(123,i,j,0);
                for (unsigned d=0;d<depth;++d) key=mix64(key);
                expected=mix64(expected+key);
            }
            require(digest==expected,"incorrect barrier");
            std::cout<<"blocks="<<count<<" mix_depth="<<depth<<" digest="<<digest<<" ";
            samples.print("dispatch");
        }
    }
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
