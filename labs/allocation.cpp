#include "allocation.hpp"

int main(int argc,char** argv) try {
    using namespace lab;
    using namespace lab::allocation;
    const U32 n=argc>1?number(argv[1],4000,60'000'000):400'000;
    const auto lanes=argc>2?number(argv[2],1,32):4;
    const auto budget=argc>3?number(argv[3],128,UINT32_MAX):32768;
    const bool scattered=argc>4 && number(argv[4],0,1);
    require(n%4000==0,"applicants must be divisible by 4000");
    Executor pool(lanes);
    std::cout<<"applicants="<<n<<" choices="<<4*n<<" resources="<<n/1000
             <<" scattered="<<scattered<<" budget="<<budget<<" input_lanes="<<lanes
             <<" matcher_lanes=1 warmup=0"<<std::endl;
    Stopwatch preparing;
    auto input=fixture(n,scattered,pool);
    auto built=preparing.ms();
    Stopwatch validate;
    Matching solve(std::move(input));
    std::cout<<"fixture_ms="<<built<<" validate_ms="<<validate.ms()
             <<" reserved_bytes="<<solve.storage_bytes()<<std::endl;
    Samples slices;
    slices.data.reserve(4*n/budget+1);
    Stopwatch elapsed;
    while (!solve.finished()) {
        Stopwatch phase;
        const auto used=solve.advance(budget);
        slices.add(phase.ms());
        require(used && used<=budget,"empty step");
    }
    auto time=elapsed.ms();
    slices.print("allocation_slices");
    Stopwatch verify;
    audit(solve,scattered);
    std::cout<<"solve_ms="<<time<<" verify_ms="<<verify.ms()
             <<" over_12.5_ms="<<std::count_if(slices.data.begin(),slices.data.end(),
                [](double ms){return ms>12.5;})<<" result=PASS\n";
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
