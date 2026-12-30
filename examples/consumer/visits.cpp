#include <meridian/access_flow.hpp>
#include <array>
#include <iostream>

int main() {
    using namespace meridian::planet;
    std::vector<TravelCell> cells(7);
    cells[0].terminal=true;
    AccessFlow street(Lattice::rectangle(7,1),cells,std::vector<std::uint32_t>(7,1),2);
    if (!street.submit(1,3) || !street.submit(0,3)) return 1;
    if (!street.step().empty()) return 2;
    // The smaller id was admitted first. A second terminal opens on the
    // right. #0 reaches cell 2 and breaks the distance tie toward cell 0.
    // #1 retains its queue age but can now head for cell 4.
    // 'work' is detached and may also be moved to a background worker.
    auto work=street.fork_field();
    if (!work.prepare(std::array{FlowEdit{{4,cells[4],{1,true}},1,1}})) return 3;
    if (!street.publish(work)) return 4;
    if (!street.step().empty() || !street.find(0) || !street.find(1) ||
        street.find(0)->to!=1 || street.find(1)->to!=4) return 5;
    auto receipts=street.step();
    if (receipts.size()!=1 || receipts[0]!=Served{1,4,0,2,1}) return 6;
    std::cout<<"1 served at "<<receipts[0].terminal<<" on tick "<<receipts[0].finish<<'\n';
    receipts=street.step();
    if (receipts.size()!=1 || receipts[0]!=Served{0,0,0,3,0}) return 7;
    std::cout<<"0 served at "<<receipts[0].terminal<<" on tick "<<receipts[0].finish<<'\n';
    return street.next_action()==UINT64_MAX?0:8;
}
