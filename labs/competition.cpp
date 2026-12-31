// Exact next-day assignment comparison, off the simulation timing path.
#include "compact_allocation.hpp"
#include "allocation_audit.hpp"

namespace {
using namespace lab;
using namespace lab::allocation;
template<class Solver> void timed(Solver& solve,U32 budget,double setup,bool scattered) {
    Samples slices;
    Stopwatch work;
    while (!solve.finished()) {
        Stopwatch slice;
        const auto proposals=solve.advance(budget);
        slices.add(slice.ms());
        require(proposals && proposals<=budget,"invalid proposal count");
    }
    const auto cost=work.ms();
    slices.print("slices");
    Stopwatch check;
    audit(solve,scattered);
    std::cout<<"setup_ms="<<setup<<" solve_ms="<<cost<<" setup_plus_solve_ms="<<setup+cost
             <<" allocation_audit_ms="<<check.ms()<<" reserved_bytes="<<solve.storage_bytes()<<'\n';
}
void recycle_trials(Compact& finished,bool scattered,Executor& workers,Compact::Order order,
                    const Audit& expected,U32 pairs) {
    const auto rows=finished.assignments().size();
    std::optional<Compact> plan(std::move(finished));
    for (U32 round=1;round<=pairs;++round) {
        for (U32 position=0;position<2;++position) {
            const bool reuse=(round+position)%2==0;
            Stopwatch watch;
            if (reuse) plan->restart(scattered,workers);
            else {
                plan.reset();
                plan.emplace(rows,scattered,workers,order);
            }
            const auto setup=watch.ms();
            while (!plan->finished()) plan->advance(131072);
            const auto elapsed=watch.ms();
            const auto summary=inspect(*plan,scattered);
            require(summary==expected,"recycling changed solution");
            std::cout<<std::fixed<<std::setprecision(6)
                     <<"reuse_pair="<<round<<" recycled="<<reuse<<" prepare_ms="<<setup
                     <<" compute_ms="<<elapsed-setup<<" elapsed_ms="<<elapsed
                     <<" checked_rows="<<rows<<" checked_proposals="<<summary.proposals
                     <<" checked_digest="<<summary.digest<<'\n';
        }
    }
}
void compare(U32 n,bool scattered,Executor& workers,Compact::Order order,U32 pairs,bool recycle,U32 batch) {
    Matching oracle(fixture(n,scattered,workers));
    Compact exact(n,recycle?!scattered:scattered,workers,order);
    if (recycle) {
        // Start with different preferences. Verify that failed restarts do
        // not discard pending work and that no flags survive a valid one.
        exact.advance(31);
        const auto before=exact.stats();
        bool rejected=false;
        try {exact.restart(scattered,workers);} catch (const std::runtime_error&) {rejected=true;}
        require(rejected && exact.stats()==before,"recycled an incomplete plan");
        while (!exact.finished()) exact.advance();
        const auto bytes=exact.storage_bytes();
        exact.restart(scattered,workers);
        require(bytes==exact.storage_bytes(),"recycled storage grew");
        for (U32 i=0;i<n;++i) require(!exact.tried(i) && exact.assignments()[i]==unmatched,"stale application");
        for (U32 i=0;i<n/1000;++i) require(!exact.filled(i) && !exact.cutoff(i),"stale quota");
        std::cout<<"regenerated="<<n<<" incomplete_rejected=1\n";
    }
    require(exact.input().capacity==oracle.input().capacity,"mismatched capacity");
    for (U32 j=0;j<4*n;++j)
        require(exact.input().choices[j]==oracle.input().choices[j],"mismatched proposal input");
    const auto results=exact.assignments();
    const auto original=oracle.assignments();
    auto same=[&](U32 i) {return oracle.tried(i)==exact.tried(i) && original[i]==results[i];};
    require(!exact.advance(0) && exact.stats()==oracle.stats(),"zero budget changed the queue");
    if (batch) {
        // Run a real caller-sized slice before advancing the independent
        // heap one proposal at a time. Never force the candidate to flush
        // its gather window or expose a partial result between proposals.
        std::vector<Compact::Decision> events(std::min(batch,n*4));
        U32 slices=0,evictions=0;
        while (!exact.finished()) {
            const auto used=exact.advance_logged(events);
            require(used && used<=batch && (used==batch || exact.finished()),"incomplete decision log");
            ++slices;
            for (const auto& e:std::span(events).first(used)) {
                const auto resource=e.offer.choice.resource;
                const auto before=oracle.cutoff(resource);
                const auto count=oracle.stats().displacements;
                require(oracle.advance(1)==1,"extra proposal in slice");
                const auto expected=oracle.last_proposal().value();
                const bool accepted=original[expected.applicant]!=unmatched;
                const bool replaced=count!=oracle.stats().displacements;
                const auto out=replaced && before?before->applicant:unmatched;
                if (expected!=e.offer || accepted!=e.accepted || out!=e.displaced) {
                    std::cerr<<"seed=4242 system=matching event="<<oracle.stats().proposals
                             <<" expected_id="<<expected.applicant<<" actual_id="<<e.offer.applicant
                             <<" expected_choice="<<expected.index<<" actual_choice="<<e.offer.index
                             <<" expected_resource="<<expected.choice.resource<<" actual_resource="<<resource
                             <<" expected_priority="<<expected.choice.priority<<" actual_priority="<<e.offer.choice.priority
                             <<" expected_accept="<<accepted<<" actual_accept="<<e.accepted
                             <<" expected_displaced="<<out<<" actual_displaced="<<e.displaced
                             <<" repro=meridian_competition "<<n<<' '<<workers.lanes()<<" 4 "
                             <<scattered<<' '<<batch<<' '<<static_cast<int>(order)<<'\n';
                    throw std::runtime_error("first decision divergence");
                }
                evictions+=replaced;
            }
            require(oracle.stats()==exact.stats(),"batch counters differ");
            for (const auto& e:std::span(events).first(used)) {
                const auto resource=e.offer.choice.resource;
                require(same(e.offer.applicant) && (e.displaced==unmatched || same(e.displaced)) &&
                        exact.filled(resource)==oracle.filled(resource) &&
                        exact.cutoff(resource)==oracle.cutoff(resource),"batch end state differs");
            }
        }
        require(evictions==exact.stats().displacements,"lost displacement");
        std::cout<<"verified_slices="<<slices<<" verified_evictions="<<evictions
                 <<" verified_decisions="<<oracle.stats().proposals<<'\n';
    }
    while (!exact.finished()) {
        require(exact.advance(1)==1,"missing compact proposal");
        const auto event=exact.last();
        const auto c=oracle.input().choices.at(4*event.id+event.choice);
        const auto previous=oracle.cutoff(event.resource);
        const auto tried=oracle.tried(event.id);
        // Exactly one rank advances. Observe its identity from the newly
        // extended prefix in the independent reference. When a seat
        // changes hands, check the displaced resident immediately as well.
        require(oracle.advance(1)==1,"extra compact proposal");
        if (oracle.last_proposal()!=Proposal{event.id,event.choice,c} ||
            tried!=event.choice || event.resource!=c.resource || event.priority!=c.priority ||
            !same(event.id) || (previous && !same(previous->applicant)) ||
            exact.stats()!=oracle.stats() || exact.filled(c.resource)!=oracle.filled(c.resource) ||
            exact.cutoff(c.resource)!=oracle.cutoff(c.resource)) {
            std::cerr<<"seed=4242 proposals="<<oracle.stats().proposals<<" id="<<event.id
                     <<" choice="<<event.choice<<" resource="<<event.resource
                     <<" expected="<<original[event.id]<<" actual="<<results[event.id]
                     <<" prior_attempts="<<tried<<" expected_attempts="<<oracle.tried(event.id)
                     <<" actual_attempts="<<exact.tried(event.id)<<'\n';
            throw std::runtime_error("first competition divergence");
        }
    }
    require(oracle.finished() && !exact.advance(),"pending allocation after settlement");
    for (U32 i=0;i<n;++i) require(same(i),"mismatched final placement");
    if (order>=Compact::Order::packed)
        for (U32 j=0;j<4*n;++j)
            require(exact.input().choices[j]==oracle.input().choices[j],"packed state changed a choice");
    const auto serial=inspect(oracle,scattered);
    require(inspect(exact,scattered)==serial,"compact audit disagrees with generic result");
    if (workers.lanes()<=16) {
        Stopwatch check;
        const auto parallel=inspect_parallel(exact,scattered,workers);
        require(parallel==serial,"worker audit disagrees with generic result");
        const auto parallel_ms=check.ms();
        std::cout<<"audit_lanes="<<workers.lanes()<<" worker_audit_ms="<<parallel_ms
                 <<" audit_equal=1\n";
        if (batch) {
            for (unsigned repetition=0;repetition<5;++repetition) {
                for (unsigned flip=0;flip<2;++flip) {
                    const bool compact=(repetition+flip)%2!=0;
                    Stopwatch measure;
                    const auto outcome=compact?inspect_extrema(exact,scattered,workers):
                                               inspect_parallel(exact,scattered,workers);
                    const auto elapsed=measure.ms();
                    require(outcome==serial,"inconsistent independent audit");
                    std::cout<<"rejection_pair="<<repetition+1<<" extrema="<<compact
                             <<" elapsed_ms="<<elapsed<<" checked_rows="<<n
                             <<" checked_proposals="<<outcome.proposals<<" checked_digest="<<outcome.digest<<'\n';
                }
            }
        }
    }
    // Time the scans of the same immutable plan without the cost of a new
    // proposal stream. Alternate the order to expose warm-cache effects.
    for (U32 round=1;!recycle && round<=pairs;++round) {
        for (U32 position=0;position<2;++position) {
            const bool multi=(round+position)%2==0;
            Stopwatch watch;
            const auto result=multi?inspect_parallel(exact,scattered,workers):inspect(exact,scattered);
            const auto elapsed=watch.ms();
            require(result==serial,"repeated audit mismatch");
            std::cout<<"audit_pair="<<round<<" parallel="<<multi<<" elapsed_ms="<<elapsed
                     <<" checked_rows="<<n<<" checked_proposals="<<result.proposals
                     <<" checked_digest="<<result.digest<<'\n';
        }
    }
    if (recycle) recycle_trials(exact,scattered,workers,order,serial,pairs);
    serial.print();
    std::cout<<"compared_choices="<<4*n<<" compared_offers="<<oracle.stats().proposals
             <<" final_rows="<<n<<" differences=0\n";
}
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    using namespace lab::allocation;
    const auto n=argc>1?number(argv[1],4000,30'000'000):400'000;
    const auto lanes=argc>2?number(argv[2],1,32):4;
    const auto method=argc>3?number(argv[3],0,4):2;
    const bool scattered=argc>4?number(argv[4],0,1)!=0:true;
    const auto budget=argc>5?number(argv[5],1,UINT32_MAX):12'288;
    const auto backend=argc>6?number(argv[6],0,6):0u;
    const auto pairs=argc>7?number(argv[7],1,50):0u;
    const auto order=static_cast<Compact::Order>(backend);
    require(argc<=8 && !(n%4000) && (method!=3 || backend>=4) &&
            (!pairs || (method>=2 && method<=3 && lanes>1 && lanes<=16)),
            "usage: competition rows input_lanes mode scattered budget [order [pairs]]");
    std::cout<<"competition rows="<<n<<" input_lanes="<<lanes<<" method="<<method
             <<" scattered="<<scattered<<" budget="<<(method==2 || method==3?1:budget)
             <<" order="<<backend<<" avx2="<<(backend>=3 && SeatBlock::wide())
             <<" sse2="<<(backend>=2 && !(backend>=3 && SeatBlock::wide()) && SeatBlock::vectorized())
             <<(method==3?" reuse_pairs=":" audit_pairs=")<<pairs<<" seed=4242\n";
    Executor inputs(lanes);
    Stopwatch start;
    if (method==0) {
        Matching reference(fixture(n,scattered,inputs));
        timed(reference,budget,start.ms(),scattered);
    } else if (method==1) {
        Compact fast(n,scattered,inputs,order);
        timed(fast,budget,start.ms(),scattered);
    } else compare(n,scattered,inputs,order,pairs,method==3,method==4?budget:0);
    memory();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
