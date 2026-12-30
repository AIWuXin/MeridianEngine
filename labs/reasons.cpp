#include "reasons.hpp"
#include <string_view>

namespace {
using namespace lab;
using namespace lab::reasons;
void details(const Day& sample,U32 worker,bool closed) {
    const auto group=worker/4;
    const auto team=sample.describe(group);
    std::cout<<"policy="<<(closed?"closed":"open")<<" team_no="<<group+1
             <<" goal="<<team.target<<" deadline="<<deadline<<" finished="<<team.finish
             <<" late_teams="<<sample.late<<" moved_queue="<<sample.affected
             <<" observations="<<sample.observations<<" facts="<<sample.history.retained().facts
             <<" links="<<sample.history.retained().links
             <<" reserved_bytes="<<sample.history.storage_bytes()<<" digest="<<sample.checksum<<'\n';
    for (U32 k=0;k<4;++k) {
        auto p=team.people[k];
        std::cout<<" person_no="<<group*4+k+1<<" ticket="<<p.ticket<<" sent="<<p.start
                 <<" displaced="<<p.lost_place<<" crossing="<<p.link<<" admitted="<<p.entered
                 <<" total_wait="<<p.wait<<" joined="<<p.joined<<'\n';
    }
    static constexpr const char* labels[]={"","dispatch","closure","lost_place","cross","receipt","done"};
    auto graph=sample.history.explain(sample.roots[group]);
    for (const auto& item:graph.records) {
        std::cout<<" fact="<<item.id<<" at="<<item.fact.tick<<" kind="<<labels[item.fact.kind]
                 <<" subject="<<item.fact.subject<<" value="<<item.fact.value<<" causes=";
        for (auto edge:item.causes) std::cout<<edge<<',';
        std::cout<<'\n';
    }
}
void table(const PolicyPair& pair) {
    std::cout<<"group,goal,open_finish,closed_finish";
    for (U32 k=1;k<=4;++k) {
        std::cout<<",start"<<k<<",displaced"<<k;
        for (const char* policy:{"open","closed"})
            for (const char* field:{"link","entered","wait","joined"})
                std::cout<<','<<policy<<'_'<<field<<k;
    }
    std::cout<<'\n';
    for (U32 id=0;id<groups;++id) {
        const auto base=pair.open.describe(id),test=pair.closed.describe(id);
        std::cout<<id+1<<','<<base.target<<','<<base.finish<<','<<test.finish;
        for (U32 k=0;k<4;++k) {
            std::cout<<','<<base.people[k].start<<','<<test.people[k].lost_place;
            for (auto p:{base.people[k],test.people[k]})
                std::cout<<','<<p.link<<','<<p.entered<<','<<p.wait<<','<<p.joined;
        }
        std::cout<<'\n';
    }
}
}
int main(int argc,char** argv) try {
    Stopwatch watch;
    PolicyPair pair;
    if (argc>1 && std::string_view(argv[1])=="--table") {table(pair);return 0;}
    std::cout<<"replay_pair_ms="<<watch.ms()<<" teams="<<groups<<" slipped="<<pair.slipped
             <<" recovered="<<pair.recovered<<" witness_no="<<pair.witness+1
             <<" delay="<<pair.delay<<" clocks=completed_intervals\n";
    auto person=argc>1?number(argv[1],1,people)-1:pair.witness;
    details(pair.open,person,false);
    details(pair.closed,person,true);
    Stopwatch whole;
    Day full(true,false);
    const auto elapsed=whole.ms();
    require(full.checksum==pair.closed.checksum && full.roots==pair.closed.roots,
            "logging affected decisions");
    for (U32 id=0;id<groups;++id) {
        auto root=full.roots[id];
        require(full.history.explain(root)==pair.closed.history.explain(root),"different causal graph");
    }
    std::cout<<"full_replay_ms="<<elapsed<<" all_admissions="<<full.observations
             <<" selected_admissions="<<pair.closed.observations
             <<" identical_explanations="<<groups<<" result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
