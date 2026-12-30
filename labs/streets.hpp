#pragma once
#include "city_sites.hpp"
#include <meridian/access.hpp>
#include <meridian/route_chains.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <memory>

namespace lab::city {
inline constexpr Point location(CellIndex n) noexcept {
    return {double(n%side)-radius,double(n/side)-radius};
}

struct Door {
    U32 plot;
    CellIndex cell;              // Exterior cell, immediately beside a wall.
    NodeId node;                 // Retained compact vertex.
    bool operator==(const Door&) const=default;
};

// Lab policy. The central lane of a boulevard carries through traffic.
// Flanking paving can give access to an entrance. Only two bridge spans
// cross open water. The ferry is absent in this independent workload.
class Streets {
    static constexpr U32 cells=side*side;
    static constexpr int main_y=2,north_y=-62;
    U32 main_quota,north_quota;
    static constexpr U32 none=UINT32_MAX;
    Lattice raster=Lattice::rectangle(side,side);
    std::unique_ptr<RouteChains> network_;
    void connect(std::vector<TravelCell>& cost,std::vector<U32>& roadways,
                 const std::vector<SiteRecord>& rows) {
        for (int y=-radius;y<radius;++y) {
            const auto channel=terrain::river(y*grid.metres);
            for (int x=-radius;x<radius;++x)
                if (std::abs(x*grid.metres-channel.center)<=channel.half_width+1.85)
                    cost[index(x,y)].effort=0;
        }
        for (auto& row0:rows) {
            auto& p=row0.plot;
            const auto k=type(row0);
            require(!p.layer && inside(p.x,p.y) && p.width<=24 && p.height<=24 &&
                inside(p.x+int(p.width)-1,p.y+int(p.height)-1) && p.id<none,"invalid street plot");
            for (int y=p.y;y<p.y+int(p.height);++y) for (int x=p.x;x<p.x+int(p.width);++x) {
                auto at=index(x,y);
                require(cost[at].effort,"plot overlaps water");
                if (road(k)) {
                    const bool centerline=k!=avenue || !((x-2)%16) || !((y-2)%16);
                    if (centerline) roadways[at]=k;
                } else if ((k==gate_x && x==p.x+2) || (k==gate_y && y==p.y+2)) {
                    roadways[at]=k;
                } else cost[at].effort=0;
            }
        }
        for (int y:{main_y,north_y}) for (int x=-1;x<=1;++x) {
            auto at=index(x,y);
            require(!cost[at].effort,"bridge misses channel");
            roadways[at]=inner_street;
            cost[at].effort=1;
        }
        // The flood starts on one bridge and includes both banks. Short
        // unconnected field lanes can serve as footpaths, never as jumps.
        for (auto x:roadways) street_cells+=x!=none;
        std::vector<CellIndex> pending;
        auto mark=[&](CellIndex c) {
            if (c==no_cell || roadways[c]==none || cost[c].terminal) return;
            cost[c]={1,true};
            pending.push_back(c);
        };
        mark(index(-2,main_y));
        for (std::size_t i=0;i<pending.size();++i)
            for (auto c:raster.neighbors(pending[i])) mark(c);
        connected=static_cast<U32>(pending.size());
        for (int y:{main_y,north_y}) for (int x=-2;x<=2;++x)
            require(cost[index(x,y)].terminal,"disconnected bridge");
    }
    static Passage lane(U32 a,U32 b) noexcept {
        if (gate(a) || gate(b)) return {1,6};
        if (a==trail || b==trail) return {2,6};
        if (a==avenue && b==avenue) return {1,40};
        if (a==inner_street && b==inner_street) return {1,24};
        return {1,16};
    }
    void build(const std::vector<SiteRecord>& rows,bool keep_raw) {
        std::vector<U32> roadways(cells,none);
        std::vector<TravelCell> costs(cells,{2,false});
        connect(costs,roadways,rows);
        const AccessMap yards(raster,std::move(costs));
        const auto map=yards.cells();
        const auto labels=yards.labels();
        std::vector<Link> raw;
        std::vector<NodeId> pins;
        std::vector<unsigned char> sidewalk(cells,0);
        std::array<LinkId,4> spans{};
        spans.fill(no_link);
        auto pair=[&](CellIndex from,CellIndex to,Passage p) {
            raw.push_back({from,to,p});
            raw.push_back({to,from,p});
        };
        for (CellIndex i=0;i<cells;++i) if (map[i].terminal) {
            if (keep_raw) pins.push_back(i);
            for (auto j:raster.neighbors(i)) {
                if (j==no_cell || j<i || !map[j].terminal) continue;
                auto p=lane(roadways[i],roadways[j]);
                const auto x=static_cast<int>(i%side)-radius,y=static_cast<int>(i/side)-radius;
                const bool main=y==main_y;
                if ((main || y==north_y) && x>=-2 && x<2 && j==i+1) {
                    if (x==-2) {
                        pins.push_back(i);
                        spans[main?0:2]=static_cast<LinkId>(raw.size());
                    }
                    if (x==1) {
                        pins.push_back(j);
                        spans[main?1:3]=static_cast<LinkId>(raw.size()+1);
                    }
                    p={1,main?main_quota:north_quota};
                }
                pair(i,j,p);
            }
        }
        for (auto& r:rows) {
            const auto k=type(r);
            const bool dwelling=home(k);
            if (!dwelling && k!=hall && k!=stall && k!=crown && k!=well) continue;
            const auto& p=r.plot;
            CellIndex best=no_cell;
            auto try_cell=[&](int x,int y) {
                if (!inside(x,y)) return;
                const auto i=index(x,y);
                const auto& label=labels[i];
                if (!label.reachable()) return;
                if (best==no_cell || label.cost<labels[best].cost ||
                    (label.cost==labels[best].cost && i<best)) best=i;
            };
            for (int x=p.x;x<p.x+int(p.width);++x) {
                try_cell(x,p.y-1);
                try_cell(x,p.y+int(p.height));
            }
            for (int y=p.y;y<p.y+int(p.height);++y) {
                try_cell(p.x-1,y);
                try_cell(p.x+int(p.width),y);
            }
            if (best==no_cell) {
                if (dwelling) ++isolated_homes; else ++isolated_sites;
                continue;
            }
            // The approach tree joins a real street cell. Shared stretches
            // share capacity. Do not add edges between nearby separate paths.
            auto cursor=best;
            while (!map[cursor].terminal && !sidewalk[cursor]) {
                auto next=labels[cursor].next;
                require(next!=no_cell && labels[next].cost<labels[cursor].cost,"broken footpath");
                sidewalk[cursor]=1;
                ++footpaths;
                if (keep_raw) pins.push_back(cursor);
                pair(cursor,next,{2,6});
                cursor=next;
            }
            longest_walk=std::max(longest_walk,labels[best].cost);
            pins.push_back(best);
            auto& group=dwelling?homes:k==well?wells:work;
            group.push_back({static_cast<U32>(p.id),best,no_node});
        }
        require(homes.size() && work.size() && wells.size(),"empty street registry");
        original=static_cast<U32>(raw.size());
        network_=std::make_unique<RouteChains>(cells,raw,pins);
        for (U32 i=0;i<4;++i) {
            require(spans[i]!=no_link,"unregistered bridge");
            bridge[i]=network_->chain_of(spans[i]);
            const auto& link=graph().links()[bridge[i]];
            const auto trace=graph().trace(bridge[i]);
            const auto y=i<2?main_y:north_y;
            require(trace.front().from==index(i%2?2:-2,y) && trace.size()==(keep_raw?1u:4u)
                && link.passage.capacity==(i<2?main_quota:north_quota),"bad bridge contraction");
        }
        auto finish=[&](std::vector<Door>& group) {
            std::sort(group.begin(),group.end(),[](const auto& a,const auto& b){return a.plot<b.plot;});
            for (auto& d:group) {
                d.node=graph().compact(d.cell);
                require(d.node!=no_node,"entrance lost");
                digest=mix64(digest^draw(d.plot,d.cell,d.node,1));
            }
        };
        finish(homes);finish(work);finish(wells);
        for (auto& e:graph().links()) {
            digest=mix64(digest^draw(e.from,e.to,e.passage.ticks,e.passage.capacity));
        }
    }
public:
    U32 street_cells{},connected{},footpaths{},original{},isolated_homes{},isolated_sites{};
    U64 digest{},longest_walk{};
    std::array<LinkId,4> bridge{};
    std::vector<Door> homes,work,wells;
    enum class Width { regular,narrow };
    explicit Streets(const SiteView& view,Width width=Width::regular,bool keep_raw=false)
        :main_quota(width==Width::regular?26u:10u),north_quota(width==Width::regular?28u:9u) {
        std::vector<SiteRecord> rows;
        view.query({},rows);
        build(rows,keep_raw);
    }
    const RouteChains& graph() const {return *network_;}
    std::vector<Link> copy() const {return {graph().links().begin(),graph().links().end()};}
    void report() const {
        std::cout<<"street_cells="<<street_cells<<" connected="<<connected<<" footpaths="<<footpaths
            <<" original_links="<<original<<" nodes="<<graph().nodes()<<" links="<<graph().links().size()
            <<" graph_bytes="<<graph().storage_bytes()<<" longest_approach="<<longest_walk
            <<" homes="<<homes.size()<<" workplaces="<<work.size()<<" wells="<<wells.size()
            <<" isolated_homes="<<isolated_homes<<" isolated_sites="<<isolated_sites
            <<" main_quota="<<main_quota<<" north_quota="<<north_quota
            <<" streets_digest="<<digest<<std::endl;
    }
};
} // namespace lab::city
