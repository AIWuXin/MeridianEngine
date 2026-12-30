#pragma once
#include "art.hpp"
#include <meridian/site_plan.hpp>
#include <meridian/access.hpp>
#include <array>
#include <optional>
#include <meridian/time.hpp>
#include <map>
#include <memory>
#include <string>

namespace lab {
// On-demand test geometry. The SDK owns no building types, style choices
// or settlement seeds. One stable settlement id determines all its lots.
struct Village {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Part {
        terrain::Vec anchor;
        pixels::Region sprite;
        float size;
        U32 slot;
        bool ground;
        bool well=false,dwelling=false;
    };
    static constexpr U32 added=2048,slots=4096,street=11,fountain=12,catalogue=13;
    static U32 footprint(U64 style) { return style==street?1u:style<8 || style==fountain?2u:4u; }
    static constexpr terrain::IsoGrid cell{4};
    static constexpr GridLimits budget{65'536,64,slots};
    terrain::Frame frame;
    SitePlan plan;
    std::vector<Part> original,parts;
    int extent{};
    U64 used=0,serial=0;
    U32 houses=0;
    explicit Village(const Art& art,terrain::Vec anchor,U32 id) : frame(anchor) {
        const auto seed=draw(99637,id,1,0);
        const int half=2+static_cast<int>((seed>>11)%4);
        const int boundary=half*5;
        extent=boundary;
        std::vector<SiteRecord> lots;
        const auto style=static_cast<unsigned>((seed>>32)%8);
        auto place=[&](int x,int y,U32 size,const std::string& name,float scale,bool ground=false,
                       int layer=0) {
            const auto point=cell.anchor(frame,terrain::radius,{x,y},size,size);
            const auto sample=terrain::sample(point);
            if (sample<7 || sample>12) return;
            const auto slot=static_cast<U32>(lots.size()+1);
            lots.push_back({{slot,x,y,size,size,layer},slot});
            parts.push_back({point,art[name],scale,slot,ground,name=="well",name.starts_with("villa")});
            serial=mix64(serial+draw(slot,static_cast<U32>(x),static_cast<U32>(y),size));
            if (!ground && name.starts_with("villa")) ++houses;
        };
        for (int y=-boundary;y<=boundary;++y) for (int x=-boundary;x<=boundary;++x) {
            if (y%5 && x%5) continue;
            if (x*x+y*y>boundary*boundary+12) continue;
            place(x,y,1,!x || !y?"road0":"road1",1.f,true);
        }
        for (int j=-half;j<half;++j) for (int i=-half;i<half;++i) {
            const auto x=i*5+1,y=j*5+1;
            const auto key=draw(seed,static_cast<U32>(i),static_cast<U32>(j),0);
            const double d=std::hypot(i+.5,j+.5)/half;
            if (d>1.18 || (d>.95 && key%3==0)) continue;
            if (d>.76 && key%4) {
                place(x,y,4,"field"+std::to_string((key>>7)%3),1.f);
                continue;
            }
            if (i==-1 && j==-1) {
                place(x,y,4,"hall",.54f);
                continue;
            }
            if (key%7==0) {
                place(x,y,4,"stall",.86f);
                continue;
            }
            auto house=[&](int xx,int yy,unsigned kind) {
                place(xx,yy,2,"villa"+std::to_string(kind%8),1.f);
            };
            house(x,y,style+static_cast<unsigned>((key>>14)%4));
            if (d<.74 && (key&1)) house(x+2,y,style+1);
            else place(x+2,y,2,(key&2)?"pine":"olive",.68f);
            if ((key>>4)%3==0) house(x,y+2,style+2);
            else place(x,y+2,2,(key&16)?"olive":"well",.73f);
            if (d<.61 || (key&128)) house(x+2,y+2,style);
            else place(x+2,y+2,2,"pine",.8f);
        }
        place(0,0,1,"well",.65f,false,1);
        require(parts.size()<added,"too many baseline plots");
        original=parts;
        plan=SitePlan(draw(798319,id,serial,1),std::move(lots),budget);
    }
    bool editable(U64 id) const {
        auto* item=plan.find(id);
        if (!item || item->plot.layer) return false;
        return item->plot.x!=0 || item->plot.y!=0 || item->plot.width!=1;
    }
    bool permitted(const Plot& plot) const {
        if (plot.layer || plot.width>4 || plot.height>4 ||
            !plot.width || !plot.height || plot.x<-extent-8 || plot.y<-extent-8 ||
            plot.x>extent+8 || plot.y>extent+8) return false;
        const double clearance=extent*5.2+4.;
        for (int i=0;i<static_cast<int>(plot.width);++i)
            for (int j=0;j<static_cast<int>(plot.height);++j) {
                const auto x=plot.x+i,y=plot.y+j;
                if (std::hypot(x,y)*4.>clearance) return false;
                const auto ground=terrain::sample(cell.anchor(frame,terrain::radius,{x,y}));
                if (ground<7 || ground>12) return false;
            }
        return true;
    }
    Part geometry(const Art& art,const SiteRecord& record) const {
        const auto& p=record.plot;
        const auto at=cell.anchor(frame,terrain::radius,{p.x,p.y},p.width,p.height);
        if (p.id<added) {
            auto part=original.at(p.id-1);
            part.anchor=at;
            return part;
        }
        const auto style=record.token;
        if (style==street) return {at,art["road0"],1.f,static_cast<U32>(p.id),true};
        if (style==fountain) return {at,art["well"],.78f,static_cast<U32>(p.id),false,true};
        return {at,art[style<8?"villa"+std::to_string(style):
                "field"+std::to_string(style-8)],1.f,static_cast<U32>(p.id),false,false,style<8};
    }
    // The site owns this derived field only while it is being inspected.
    // Empty ground is slower than streets. Buildings obstruct transit.
    // A well is reachable from each sample of its footprint.
    std::optional<planet::AccessMap> paths;
    std::vector<planet::TravelCell> natural;
    int margin() const noexcept { return extent+12; }
    planet::Lattice local_grid() const {
        auto n=static_cast<U32>(2*margin()+1);
        return planet::Lattice::rectangle(n,n);
    }
    U32 address(int x,int y) const {
        return local_grid().index(static_cast<U32>(x+margin()),static_cast<U32>(y+margin()));
    }
    planet::Vec foot(U32 sample) const {
        auto w=local_grid().width();
        return cell.anchor(frame,terrain::radius,
            {static_cast<int>(sample%w)-margin(),static_cast<int>(sample/w)-margin()});
    }
    void update_access() {
        auto grid=local_grid();
        if (natural.empty()) {
            natural.resize(grid.size());
            for (U32 i=0;i<grid.size();++i) {
                auto material=terrain::sample(foot(i));
                natural[i]={material<7 || material>12?0u:7u,false};
            }
        }
        auto costs=natural;
        for (auto& part:parts) {
            const auto& plot=plan.find(part.slot)->plot;
            for (int y=0;y<static_cast<int>(plot.height);++y)
                for (int x=0;x<static_cast<int>(plot.width);++x) {
                    auto& entry=costs[address(plot.x+x,plot.y+y)];
                    if (part.well) entry={1,true};
                    else if (!entry.terminal) entry={part.ground?1u:0u,false};
                }
        }
        if (!paths) paths.emplace(grid,std::move(costs));
        else {
            std::vector<planet::TravelEdit> change;
            for (U32 i=0;i<grid.size();++i) {
                auto old=paths->cells()[i];
                if (costs[i]!=old) change.push_back({i,old,costs[i]});
            }
            require(paths->apply(change),"invalid walking update");
        }
    }
    U64 walk(const planet::Camera& camera,planet::Point pixel,std::vector<U32>& path) {
        path.clear();
        auto here=cell.pick(camera,frame,pixel);
        if (!here || here->x<-margin() || here->y<-margin() ||
            here->x>margin() || here->y>margin()) return UINT64_MAX;
        if (!paths) update_access();
        auto start=address(here->x,here->y);
        const auto labels=paths->labels();
        if (!paths->cells()[start].effort) {
            const auto owner=plan.grid().owner(here->x,here->y);
            const auto* building=plan.find(owner);
            if (!building) return UINT64_MAX;
            auto p=building->plot;
            const auto w=static_cast<int>(p.width),h=static_cast<int>(p.height);
            auto consider=[&](int dx,int dy) {
                auto i=address(p.x+dx,p.y+dy);
                if (labels[i].cost<labels[start].cost ||
                    (labels[i].cost==labels[start].cost && i<start)) start=i;
            };
            for (int x=0;x<w;++x) { consider(x,-1);consider(x,h); }
            for (int y=0;y<h;++y) { consider(-1,y);consider(w,y); }
        }
        return paths->path(start,path)?labels[start].cost:UINT64_MAX;
    }
    void refresh(const Art& art) {
        parts.clear();
        for (auto& r:plan.records()) parts.push_back(geometry(art,r));
        if (paths) update_access();
    }
    std::optional<SiteEdit> proposal(const terrain::Camera& cam,terrain::Point pixel,
                                     U32 style,U32 moving=0) const {
        if (style>=catalogue || (moving && !editable(moving))) return {};
        SiteEdit edit;
        SiteRecord record{};
        auto& p=record.plot;
        if (moving) {
            record=*plan.find(moving);
            edit.before=record;
        } else {
            p.width=p.height=footprint(style);
            p.id=added;
            while (p.id<slots && plan.find(p.id)) ++p.id;
            if (p.id==slots) return {};
            record.token=style;
        }
        auto xy=cell.pick(cam,frame,pixel,p.width,p.height);
        if (!xy || xy->x<-64 || xy->x>64 || xy->y<-64 || xy->y>64) return {};
        p.x=xy->x; p.y=xy->y;
        edit.after=record;
        return edit;
    }
    Placement preview(const SiteEdit& edit) const {
        if (edit.before && !editable(edit.id())) return {PlacementError::invalid,edit.id()};
        if (edit.after && !permitted(edit.after->plot)) return {PlacementError::invalid,edit.id()};
        return plan.preview(std::span{&edit,1});
    }
    bool restore(const Art& art,const SitePatch& patch) {
        for (auto& e:patch.edits) {
            if (!e.id() || e.id()>=slots) return false;
            if (e.id()<added) {
                if (!e.before || !editable(e.id())) return false;
                if (e.after && (e.before->token!=e.after->token ||
                    e.before->plot.width!=e.after->plot.width ||
                    e.before->plot.height!=e.after->plot.height)) return false;
            } else {
                if (e.before || !e.after || e.after->token>=catalogue) return false;
                const auto length=footprint(e.after->token);
                if (e.after->plot.width!=length || e.after->plot.height!=length) return false;
            }
            if (e.after && !permitted(e.after->plot)) return false;
        }
        if (!plan.restore(patch)) return false;
        refresh(art);
        return true;
    }
};

class VillageCache {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    std::map<U32,std::unique_ptr<Village>> cache_;
    std::map<U32,SitePatch> patches_;
    U64 frame_{},built_{};
    U32 remaining_{};
public:
    void begin(U32 limit) { ++frame_; remaining_=limit; }
    Village* get(const Art& art,terrain::Vec anchor,U32 id) {
        auto it=cache_.find(id);
        if (it==cache_.end()) {
            if (!remaining_) return nullptr;
            if (cache_.size()>=64) {
                auto oldest=std::min_element(cache_.begin(),cache_.end(),[](auto& a,auto& b){
                    return a.second->used<b.second->used;
                });
                if (oldest->second->used==frame_) return nullptr;
                cache_.erase(oldest);
            }
            --remaining_;
            ++built_;
            auto next=std::make_unique<Village>(art,anchor,id);
            if (auto p=patches_.find(id);p!=patches_.end())
                require(next->restore(art,p->second),"invalid cached patch");
            it=cache_.emplace(id,std::move(next)).first;
        }
        it->second->used=frame_;
        return it->second.get();
    }
    static constexpr ReadLimits limits{512ULL<<20,65537};
    static constexpr SaveInfo schema{1,0x5349544500020001ULL,0};
    void publish(const Art& art,U32 site) {
        auto& village=*cache_.at(site);
        if (village.plan.changes()) patches_[site]=village.plan.patch();
        else patches_.erase(site);
        village.refresh(art);
    }
    bool apply(const Art& art,U32 site,const SiteEdit& edit) {
        auto& village=*cache_.at(site);
        if (!village.preview(edit).accepted()) return false;
        if (!village.plan.apply(std::span{&edit,1}).accepted()) return false;
        publish(art,site);
        return true;
    }
    bool history(const Art& art,U32 site,bool forward) {
        auto& plan=cache_.at(site)->plan;
        if (!(forward?plan.redo():plan.undo())) return false;
        publish(art,site);
        return true;
    }
    void write(ArchiveWriter& out,U32 focus) const {
        require(out.info()==schema,"wrong editor archive schema");
        U64 bytes=8+16ULL*patches_.size();
        for (auto& item:patches_)
            for (auto& e:item.second.edits) bytes+=9+(e.before?28:0)+(e.after?28:0);
        require(bytes<=limits.payload,"too many edited plots in lab");
        out.begin({1,1,8+4ULL*patches_.size()});
        out.integer(focus);
        out.integer(static_cast<U32>(patches_.size()));
        for (auto& item:patches_) out.integer(item.first);
        out.end();
        U32 tag=2;
        for (auto& item:patches_) item.second.write(out,tag++);
    }
    template<class Sites>
    U32 read(ArchiveReader& in,const Art& art,const Sites& sites) {
        require(in.info()==schema,"unsupported editor archive");
        static_cast<void>(in.expect(1));
        const auto focus=in.integer<U32>(),count=in.integer<U32>();
        require(focus<sites.size() && count<=sites.size() && in.remaining()==4ULL*count,
            "bad editor index");
        std::vector<U32> keys(count);
        in.array<U32>(keys);
        in.end();
        std::map<U32,SitePatch> staged;
        U32 tag=2;
        for (auto key:keys) {
            require(key<sites.size() && (staged.empty() || key>staged.rbegin()->first),
                "unknown site or repeated key");
            auto patch=SitePatch::read(in,tag++,Village::slots);
            Village check(art,sites[key].anchor,key);
            require(!patch.edits.empty() && check.restore(art,patch),"rejected footprint edit");
            staged.emplace(key,std::move(patch));
        }
        in.finish();
        patches_.swap(staged);
        cache_.clear();
        return focus;
    }
    std::size_t changed_sites() const noexcept { return patches_.size(); }
    U64 built() const noexcept { return built_; }
    std::size_t size() const noexcept { return cache_.size(); }
};
} // namespace lab
