#include <meridian/history.hpp>
#include <meridian/ledger.hpp>
#include <array>
#include <iostream>

int main() {
    using namespace meridian;
    // The first customer holds four items. The second needs two when
    // only one remains. Link the refusal to the known prior reservation.
    Ledger ledger({{10,5},{10,0},{10,0}});
    std::array events{Event{2,0,11,0,0},Event{2,0,19,0,1}};
    std::array ops{Instruction{Operation::reserve,0,{0,1}},
                   Instruction{Operation::reserve,0,{1,2}}};
    std::array legs{Transfer{0,1,4},Transfer{0,2,2}};
    const auto decisions=ledger.apply(events,ops,legs);
    if (!decisions[0].accepted() || decisions[1].result!=Result::insufficient) return 1;

    CausalHistory log({3,4});
    const auto supply=log.append({0,0,5,1});
    const auto held=log.append({2,11,decisions[0].ticket,2},{supply});
    const auto refused=log.append({2,19,decisions[1].available,3},{held,supply});
    auto chain=log.explain(refused);
    if (!chain.complete() || chain.records.size()!=3) return 2;
    std::cout<<"available="<<chain.records.back().fact.value<<" facts="<<chain.records.size()<<'\n';
    const auto retry=log.append({3,19,1,4},{refused});
    auto later=log.explain(retry);
    return !later.complete() && later.expired==std::vector<FactId>{supply} &&
        ledger.balance(0).available()==1 ? 0 : 3;
}
