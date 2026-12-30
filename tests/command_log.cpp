#include "check.hpp"
#include <meridian/command_log.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <array>
#include <future>
#include <iostream>
#include <sstream>
#include <string>
#include <tuple>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr ArchiveId initial{{7,0xffeeddccbb1234ULL,101},0xafd4accc};
std::string pack(const CommandLog& log,ArchivePacking kind=ArchivePacking::raw) {
    std::ostringstream file(std::ios::binary);
    ArchiveWriter writer(file,log.header(),kind);
    log.write(writer);
    writer.finish();
    return file.str();
}
CommandLog unpack(const std::string& bytes,ArchiveId base=initial,CommandLimits limits={}) {
    std::istringstream file(bytes,std::ios::binary);
    ArchiveReader reader(file);
    return CommandLog::read(reader,base,limits);
}
bool same(Command a,Command b) {
    return a.event==b.event && std::ranges::equal(a.arguments,b.arguments);
}
void compare(const CommandLog& log,const std::vector<Command>& expected) {
    const auto begin=log.base().info.tick,end=log.end_tick();
    auto cursor=log.scan(begin,end);
    U32 count=0;
    U64 words=0;
    for (const auto& c:expected) {
        if (c.event.tick<begin || c.event.tick>=end) continue;
        const auto got=cursor.next();
        CHECK(got && same(c,*got) && same(c,log.at(count)));
        ++count;
        words+=c.arguments.size();
    }
    CHECK(!cursor.next() && !cursor.next());
    CHECK(log.size()==count && log.words()==words);
    THROWS_AS(std::out_of_range,log.at(count));
}

void input() {
    CommandLog log(initial);
    CHECK(!log.pages() && !log.words());
    CHECK(log.append(102,{}));
    CHECK(unpack(pack(log),initial,{1,0,0,0}).end_tick()==102);
    std::vector<U32> args{3,5,7};
    Command a{{102,8,0,1,9},args},b{{102,8,0,0,UINT32_MAX},{}};
    CHECK(log.append(103,std::array{a,b}));
    CHECK(same(a,log.at(1)) && same(b,log.at(0)));
    args[0]=0;
    CHECK(log.at(1).arguments.front()==3);
    auto v=log.at(1);
    v.event.tick=103;
    auto bad=v;
    bad.event.payload^=1;
    bad.arguments=args;
    auto original=pack(log);
    CHECK(!log.append(102,{}));
    CHECK(!log.append(104,std::array{a}));
    CHECK(!log.append(103,std::array{v}));
    CHECK(!log.append(104,std::array{v,bad}));
    CHECK(pack(log)==original);
    // Reuse a borrowed argument array from the very page being replaced.
    CHECK(log.append(104,std::array{v}));
    CHECK(log.at(2).arguments[2]==7);
    const auto saved=log;
    auto tail=log.branch(103);
    CHECK(tail.append(150,std::array{bad}));
    CHECK(saved.at(2).event.payload==9 && tail.at(2).event.payload==8);
    THROWS_AS(std::out_of_range,log.branch(100));
    THROWS_AS(std::out_of_range,log.branch(105));
    THROWS_AS(std::out_of_range,log.scan(100,102));
    THROWS_AS(std::out_of_range,log.scan(103,102));
    THROWS_AS(std::out_of_range,log.scan(104,105));
    auto wrong=initial;
    ++wrong.checksum;
    THROWS_AS(std::invalid_argument,log.after(wrong));
    ++wrong.info.tick;
    ++wrong.info.content;
    THROWS_AS(std::invalid_argument,log.after(wrong));
    wrong=initial;
    wrong.info.tick=105;
    THROWS_AS(std::out_of_range,log.after(wrong));
    const std::vector<U32> huge(CommandLog::max_arguments+1,17);
    Command big{{104,0,1,3,0},huge};
    CHECK(!log.append(105,std::array{big}) && pack(log)==pack(saved));
    big.arguments=big.arguments.first(CommandLog::max_arguments);
    CHECK(log.append(105,std::array{big}));
    const auto large=unpack(pack(log,ArchivePacking::compact));
    CHECK(log.pages()==2 && same(large.at(3),big));
    CommandLog moved(std::move(log));
    CHECK(!log.size() && log.base()==initial && log.end_tick()==initial.info.tick);
    log=std::move(moved);
    CHECK(!moved.size() && log.size()==4);
    CommandLog far({{1,0,UINT64_MAX-1},0});
    CHECK(far.append(UINT64_MAX,std::array{Command{{UINT64_MAX-1,0,0,0,1}}}));
    CHECK(unpack(pack(far),far.base(),{1,1,0,0}).size()==1);
}

void files() {
    CommandLog log(initial);
    std::array<U32,2> args{0,UINT32_MAX};
    CHECK(log.append(401,std::array{Command{{102,2,0,0,2},args},Command{{120,5,8,1,1}}}));
    for (auto kind:{ArchivePacking::raw,ArchivePacking::compact}) {
        const auto valid=pack(log,kind);
        CHECK(pack(unpack(valid,initial,{300,2,2,2}))==pack(log));
        THROWS_AS(ArchiveError,unpack(valid+"x"));
        for (const auto& limits:std::array{CommandLimits{299,2,2,2},CommandLimits{300,1,2,2},
                CommandLimits{300,2,1,2},CommandLimits{300,2,2,1}})
            THROWS_AS(ArchiveError,unpack(valid,initial,limits));
        for (auto i=0u;i<4;++i) {
            auto wrong=initial;
            if (i==0) ++wrong.info.tick;
            if (i==1) ++wrong.info.schema;
            if (i==2) ++wrong.info.content;
            if (i==3) ++wrong.checksum;
            THROWS_AS(ArchiveError,unpack(valid,wrong));
        }
        for (std::size_t n=0;n<valid.size();++n) {
            THROWS_AS(ArchiveError,unpack(valid.substr(0,n)));
            auto corrupt=valid;
            corrupt[n]^=1;
            THROWS_AS(ArchiveError,unpack(corrupt));
        }
    }
    std::ostringstream wrong;
    ArchiveWriter w(wrong,initial.info);
    THROWS_AS(ArchiveError,log.write(w));
    // Structurally sound containers with invalid command streams.
    for (U32 i=0;i<9;++i) {
        std::ostringstream file(std::ios::binary);
        ArchiveWriter out(file,log.header());
        out.begin({0x434d4401,1,88});
        out.integer(initial.info.tick);
        out.integer(initial.checksum);
        out.integer<U32>(i==0?UINT32_MAX:2);
        out.integer<U64>(i==1?UINT64_MAX:2);
        out.array<Tick>(std::array<Tick,2>{i==2?100u:102u,i==4?401u:i==5?102u:i==6?101u:205u});
        out.array<U32>(std::array{2u,2u,0u,0u,0u,0u,0u,1u,i==3?3u:2u,i==7?1u:0u});
        out.array<U32>(args);
        out.end();
        if (i==8) {
            out.begin({0x434d4402,1,0});
            out.end();
        }
        out.finish();
        THROWS_AS(ArchiveError,unpack(file.str()));
    }
}

void page_edges() {
    // Exact header boundary, empty argument columns, staged payload limit,
    // direct large payload and a common tick on either side of a page.
    const std::vector<U32> words(16'385,0x725ef783u);
    for (const U32 count:{1023u,1024u,1025u,2048u,2049u}) {
        std::vector<Command> events;
        for (U32 i=0;i<count;++i) {
            auto size=i==8?16'384u:i==1024?16'385u:0u;
            events.push_back({{U64{1}<<34,i,i*3,~i,2},std::span<const U32>(words).first(size)});
        }
        CommandLog log(initial);
        const auto end=(U64{1}<<34)+1;
        CHECK(log.append(end,events));
        const auto packed=pack(log,ArchivePacking::compact);
        const CommandLimits limits{end-101,count,log.words(),16'385};
        const auto copy=unpack(packed,initial,limits);
        compare(copy,events);
        CHECK(pack(copy)==pack(log));
        CHECK(copy.branch(end-1).size()==0 && copy.branch(end).size()==count);
        auto only=copy.scan(end-1,end-1);
        CHECK(!only.next());
    }
}

void randomized() {
    constexpr U32 count=71'441;
    std::vector<Command> events;
    events.reserve(count);
    std::vector<std::array<U32,17>> args(count);
    for (U32 i=0;i<count;++i) {
        const auto r=draw(31,i,8,3);
        for (U32 j=0;j<17;++j) args[i][j]=static_cast<U32>(draw(199,i,7,j));
        // Common tick split across multiple pages. Mix entire key widths.
        const auto tick=i%3==1?201u:101u+r%707;
        events.push_back({{tick,static_cast<U32>(r>>32),static_cast<U32>(r),i,~i},
            std::span<const U32>(args[i]).first(i%18)});
    }
    Executor pool(4);
    CommandLog many(initial),one(initial),by_tick(initial);
    auto duplicate=events;
    duplicate.back()=duplicate[201];
    CHECK(!many.append(810,duplicate,&pool) && !many.size());
    CHECK(many.append(810,events,&pool));
    std::reverse(events.begin(),events.end());
    CHECK(one.append(810,events));
    std::sort(events.begin(),events.end(),[](Command a,Command b){
        const auto& x=a.event;
        const auto& y=b.event;
        return std::tie(x.tick,x.phase,x.source,x.sequence)<std::tie(y.tick,y.phase,y.source,y.sequence);
    });
    std::size_t offset=0;
    for (Tick t=101;t<810;++t) {
        const auto start=offset;
        while (offset<events.size() && events[offset].event.tick==t) ++offset;
        CHECK(by_tick.append(t+1,std::span<const Command>(events).subspan(start,offset-start)));
        auto cursor=many.scan(t,t+1);
        for (auto i=start;i<offset;++i) {
            auto item=cursor.next();
            CHECK(item && same(*item,events[i]));
        }
        CHECK(!cursor.next());
    }
    CHECK(offset==count && pack(many)==pack(one) && pack(many)==pack(by_tick));
    const auto bytes=pack(many,ArchivePacking::compact);
    const auto restored=unpack(bytes);
    CHECK(pack(restored)==pack(many));
    compare(restored,events);
    for (const Tick t:{101,102,104,129,200,201,202,505,806,807,809,810}) {
        auto earlier=many.branch(t);
        auto point=initial;
        point.info.tick=t;
        if (t!=101) point.checksum=static_cast<U32>(t);
        const auto later=many.after(point);
        compare(earlier,events);
        compare(later,events);
        CHECK(earlier.size()+later.size()==count && earlier.words()+later.words()==many.words());
        CHECK(pack(later)==pack(unpack(pack(later),point)));
        const auto follow=std::span<const Command>(events).subspan(earlier.size());
        CHECK(earlier.append(810,follow));
        CHECK(pack(earlier)==pack(restored));
    }
    auto work=std::async(std::launch::async,[frozen=many]{
        return pack(frozen,ArchivePacking::compact);
    });
    for (U32 i=0;i<1000;++i)
        CHECK(many.append(811+i,std::array{Command{{810+i,1,0,0,i},args[i]}}));
    CHECK(work.get()==bytes);
    std::cout<<"commands="<<count<<" words="<<restored.words()<<" pages="<<restored.pages()
        <<" raw_bytes="<<pack(restored).size()<<" compact_bytes="<<bytes.size()
        <<" split_checks=12 tick_scans=709 result=PASS\n";
}
}

int main() {
    input();
    files();
    page_edges();
    randomized();
}
