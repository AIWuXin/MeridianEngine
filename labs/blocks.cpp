// Measures spatial reads and snapshot writes without a GPU or game content.
#include "metrics.hpp"
#include <meridian/grid_projection.hpp>
#include <meridian/site_plan.hpp>
#include <sstream>
#include <numbers>
#include <utility>

namespace {
using namespace lab;
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
using I32=std::int32_t;

std::vector<SiteRecord> make(U32 size) {
    std::vector<SiteRecord> v;
    const auto origin=-static_cast<I32>(size*3/2);
    v.reserve(size*size);
    for (U32 y=0;y<size;++y) for (U32 x=0;x<size;++x) {
        auto id=y*size+x+1;
        auto seed=draw(71,id,0,0);
        U32 w=1+(seed&3)%3,h=1+((seed>>2)&3)%3;
        if (x%9==0) {w=1; h=3;}
        if (y%9==0) {w=3; h=1;}
        v.push_back({{id,origin+static_cast<I32>(3*x),origin+static_cast<I32>(3*y),w,h},
            x%9 && y%9?1+(seed>>4)%15:0});
    }
    return v;
}

SitePatch reloaded(const SitePatch& patch,U32 count) {
    std::ostringstream dst(std::ios::binary);
    ArchiveWriter out(dst,{1,777,0},ArchivePacking::compact);
    patch.write(out,1);
    out.finish();
    const auto data=dst.str();
    std::istringstream src(data,std::ios::binary);
    ArchiveReader in(src);
    auto result=SitePatch::read(in,1,count);
    in.finish();
    require(out.identity()==in.identity() && patch==result,"noncanonical patch");
    std::cout<<"patch_records="<<result.edits.size()<<" patch_bytes="<<data.size()<<'\n';
    return result;
}

void run(U32 size,U32 frames,U32 batch) {
    const auto n=size*size;
    require(2*batch<=n && std::gcd(n,65537u)==1,"invalid swap count or stride");
    const GridLimits limits{9ULL*n,131'072,n};
    const int r=static_cast<int>(3*size/2);
    const GridWindow domain{{-r,-r},{r+2,r+2}};
    const Frame home({1,1,1});
    const IsoGrid grid{4};
    const Viewport screen{1920,1080};
    Camera camera(6'371'000,screen,{},home);
    const auto z=grid.zoom_for(camera);
    Stopwatch watch;
    auto rows=make(size);
    const auto generated=watch.ms();
    watch={};
    SitePlan city(777,rows,limits);
    const auto occupancy=watch.ms();
    watch={};
    const auto base=city.view();
    const auto build=watch.ms();
    const auto total=base.coverage();
    require(total.cells==city.grid().occupied() && total.plots==n,"initial totals");
    std::cout<<"mode=blocks side="<<size<<" plots="<<total.plots<<" cells="<<total.cells
        <<" frames="<<frames<<" swaps="<<batch<<" generator_ms="<<generated
        <<" occupancy_ms="<<occupancy<<" view_ms="<<build<<" pages="<<base.pages()
        <<" index_bytes="<<base.bytes()<<'\n';
    memory();
    std::vector<SiteEdit> updates;
    std::vector<SiteRecord> got;
    std::vector<unsigned char> flags(n);
    Samples apply,diff,scan,extract,reference,clipped;
    U64 digest=0,queried=0,visible=0,selected=0,visits=0,changes=0;
    U32 largest=0,most_pages=0,least_shared=UINT32_MAX;
    double max_error=0.;
    auto snapshot=base;
    for (U32 i=0;i<frames;++i) {
        updates.clear();
        for (U32 pair=0;pair<batch;++pair) {
            const auto index=(U64{i}*batch+pair)*2;
            auto& a=rows[(index*65537)%n];
            auto& b=rows[((index+1)*65537)%n];
            auto prev_a=a,prev_b=b;
            std::swap(a.plot.x,b.plot.x);
            std::swap(a.plot.y,b.plot.y);
            ++a.token;
            updates.push_back({prev_a,a});
            updates.push_back({prev_b,b});
        }
        watch={};
        require(city.apply(updates).accepted(),"rejected swaps");
        auto next=city.view();
        apply.add(watch.ms());
        watch={};
        auto delta=next.changes_from(snapshot);
        diff.add(watch.ms());
        require(delta.size()==updates.size() && next.coverage()==total,"bad incremental totals");
        std::sort(updates.begin(),updates.end(),[](auto& a,auto& b){return a.id()<b.id();});
        require(delta==updates,"wrong dirty set");
        for (auto& change:delta) digest=mix64(digest^change.id()^change.after->token);
        changes+=delta.size();
        const auto common=static_cast<U32>(next.shared_pages(snapshot));
        require(common+4*batch>=snapshot.pages(),"unrelated pages detached");
        least_shared=std::min(least_shared,common);
        snapshot=std::move(next);

        auto t=2*std::numbers::pi*i/frames;
        camera.focus(Frame{home.surface(grid.offset({r*.68*std::sin(t),r*.85*std::sin(2*t)}),
            camera.radius()),home.up()});
        camera.set_zoom(z+1.75*(1-std::cos(3*t)));
        const auto margin=128.*std::exp2(z-camera.zoom());
        watch={};
        const GridProjection projection(camera,home,grid);
        const auto window=projection.window(domain,{margin,margin});
        SiteBox box{window.first.x,window.first.y,window.last.x,window.last.y};
        const auto stats=snapshot.query(box,got);
        const auto gather=watch.ms();
        visits+=stats.pages;
        most_pages=std::max(most_pages,stats.pages);
        largest=std::max(largest,static_cast<U32>(got.size()));
        queried+=got.size();
        U64 seen=0;
        for (auto& record:got) {
            const auto& p=record.plot;
            auto point=projection.project({p.x+(p.width-1)*.5,p.y+(p.height-1)*.5});
            if (point.facing>=0 && point.pixel.x>=-margin && point.pixel.y>=-margin &&
                    point.pixel.x<screen.width+margin && point.pixel.y<screen.height+margin) ++seen;
        }
        extract.add(watch.ms());
        scan.add(gather);
        visible+=seen;
        watch={};
        auto aggregate=snapshot.coverage(box);
        clipped.add(watch.ms());
        selected+=aggregate.cells;
        require(aggregate.plots==got.size(),"coverage count");
        if (i%(frames/9)==0) {
            std::fill(flags.begin(),flags.end(),std::uint8_t{0});
            for (auto& r0:got) {
                auto id=r0.plot.id;
                require(id && id<=n && !flags[id-1] && rows[id-1]==r0,"duplicate or stale record");
                flags[id-1]=1;
            }
            U64 expected=0,area=0;
            watch={};
            for (auto& row:rows) {
                auto& p=row.plot;
                const auto overlap=[](int a,int b,int start,U32 len) {
                    return std::max(0,std::min(b+1,start+static_cast<int>(len))-std::max(a,start));
                };
                const auto cells=overlap(box.x0,box.x1,p.x,p.width)*overlap(box.y0,box.y1,p.y,p.height);
                require(bool(flags[p.id-1])==(cells!=0),"incorrect window membership");
                area+=cells;
            }
            reference.add(watch.ms());
            require(area==aggregate.cells,"incorrect clipped area");
            // Full independent spherical projection. Do not charge oracle
            // construction to the measured extraction.
            for (auto& row:rows) {
                const auto& p=row.plot;
                const auto full=camera.project(grid.anchor(home,camera.radius(),{p.x,p.y},p.width,p.height));
                if (full.facing>=0 && full.pixel.x>=-margin && full.pixel.y>=-margin &&
                        full.pixel.x<screen.width+margin && full.pixel.y<screen.height+margin) {
                    require(flags[p.id-1]!=0,"visible center culled");
                    ++expected;
                }
                if ((p.id&63)==0) {
                    auto q=projection.project({p.x+(p.width-1)*.5,p.y+(p.height-1)*.5}).pixel;
                    max_error=std::max(max_error,std::hypot(q.x-full.pixel.x,q.y-full.pixel.y));
                }
            }
            require(seen==expected && max_error<2e-6,"projection disagrees");
        }
    }
    require(city.records()==rows && base.coverage()==total,"stale final rows");
    auto patch=reloaded(city.patch(),n);
    require(snapshot.changes_from(base)==patch.edits,"snapshot vs patch");
    watch={};
    SitePlan restored(777,make(size),limits);
    require(restored.restore(patch),"reload refused");
    auto copy=restored.view();
    auto load=watch.ms();
    require(copy.changes_from(snapshot).empty() && copy.coverage()==total && restored.records()==rows,
            "restored view differs");
    apply.print("commit_and_snapshot");
    diff.print("exact_difference");
    scan.print("viewport_query");
    extract.print("query_and_project");
    clipped.print("clipped_totals");
    reference.print("linear_reference");
    std::cout<<"returned="<<queried<<" visible="<<visible<<" selected_cells="<<selected
        <<" max_returned="<<largest<<" page_visits="<<visits<<" max_pages="<<most_pages
        <<" min_shared="<<least_shared<<" changes="<<changes<<" max_error_px="<<std::scientific<<max_error
        <<std::fixed<<" rebuild_and_restore_ms="<<load<<'\n';
    memory();
    std::cout<<"original_intact=1 restored_equal=1 digest="<<digest<<" result=PASS\n";
}
}
int main(int argc,char** argv) try {
    run(argc>1?number(argv[1],32,2048):1000,argc>2?number(argv[2],9,10000):360,
        argc>3?number(argv[3],1,4096):8);
    return 0;
} catch (const std::exception& e) {
    std::cerr<<"error: "<<e.what()<<'\n';
    return 1;
}
