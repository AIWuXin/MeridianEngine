#include <meridian/command_log.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 marker=0x434d4401;
constexpr U64 header_bytes=24,record_bytes=28;

// Columnar command headers give the archive codec useful repeated values.
// Group sizes are part of the format and independent of RAM page boundaries.
// Process large payloads directly rather than buffering the whole group.
constexpr U32 group_size=1024,staging_words=16'384;
struct Columns {
    std::array<Tick,group_size> tick;
    std::array<U32,group_size> phase,source,sequence,tag,count;

    Event event(U32 i) const noexcept {
        return {tick[i],phase[i],source[i],sequence[i],tag[i]};
    }
    void set(U32 i,Command c) noexcept {
        tick[i]=c.event.tick;
        phase[i]=c.event.phase;
        source[i]=c.event.source;
        sequence[i]=c.event.sequence;
        tag[i]=c.event.payload;
        count[i]=static_cast<U32>(c.arguments.size());
    }
    void write(ArchiveWriter& out,U32 n) const {
        out.array<Tick>(std::span{tick}.first(n));
        for (const auto* p:{&phase,&source,&sequence,&tag,&count})
            out.array<U32>(std::span{*p}.first(n));
    }
    void read(ArchiveReader& in,U32 n) {
        in.array<Tick>(std::span{tick}.first(n));
        for (auto* p:{&phase,&source,&sequence,&tag,&count})
            in.array<U32>(std::span{*p}.first(n));
    }
};

auto key(const Event& e) { return std::tie(e.tick,e.phase,e.source,e.sequence); }
}

struct CommandLog::Page {
    struct Item {
        Event event;
        U32 after;
    };
    std::vector<Item> items;
    std::vector<U32> args;
    // Bound the cost of replacing a partially filled tail on commit.
    // A single long command gets a page of its own.
    bool accepts(std::size_t words) const noexcept {
        return items.size()<256 && args.size()+words<=4096;
    }
    std::span<U32> extend(Event e,U32 n) {
        const auto start=args.size();
        args.resize(start+n);
        items.push_back({e,static_cast<U32>(args.size())});
        return std::span<U32>(args).subspan(start,n);
    }
    Command get(std::size_t i) const noexcept {
        const auto first=i?items[i-1].after:0u;
        const auto& item=items[i];
        return {item.event,std::span<const U32>(args).subspan(first,item.after-first)};
    }
    std::size_t lower(Tick tick) const noexcept {
        return static_cast<std::size_t>(std::lower_bound(items.begin(),items.end(),tick,
            [](const Item& item,Tick t){return item.event.tick<t;})-items.begin());
    }
};

// A transaction owns all its mutable pages until installation. This also
// permits using a borrowed payload from the previous tail as new input.
struct CommandLog::Builder {
    CommandLog& dst;
    std::vector<Run> staged;
    std::shared_ptr<Page> tail;
    U32 count;
    U64 words;
    bool replace=false;
    explicit Builder(CommandLog& target):dst(target),count(target.count_),words(target.words_) {}
    std::span<U32> extend(Event e,U32 n) {
        if (!tail && !dst.runs_.empty() && dst.runs_.back().data->accepts(n)) {
            const auto& last=dst.runs_.back();
            tail=std::make_shared<Page>(*last.data);
            staged.push_back({last.first,tail});
            replace=true;
        }
        if (!tail || !tail->accepts(n)) {
            tail=std::make_shared<Page>();
            staged.push_back({count,tail});
        }
        ++count;
        words+=n;
        return tail->extend(e,n);
    }
    void commit(Tick until) {
        auto& runs=dst.runs_;
        const auto required=runs.size()+staged.size()-(replace?1:0);
        if (required>runs.capacity())
            runs.reserve(std::max(required,runs.size()+runs.size()/2+1));
        if (replace) runs.pop_back();
        for (auto& segment:staged) runs.push_back(std::move(segment));
        dst.end_=until;
        dst.words_=words;
        dst.count_=count;
    }
};

void CommandLog::swap(CommandLog& rhs) noexcept {
    runs_.swap(rhs.runs_);
    std::swap(base_,rhs.base_);
    std::swap(end_,rhs.end_);
    std::swap(count_,rhs.count_);
    std::swap(words_,rhs.words_);
}

bool CommandLog::append(Tick until,std::span<const Command> batch,Executor* workers) {
    if (until<end_ || batch.size()>UINT32_MAX-count_) return false;
    if (batch.empty()) {
        end_=until;
        return true;
    }
    bool ordered=true;
    for (std::size_t i=0;i<batch.size();++i) {
        const auto& cmd=batch[i];
        if (cmd.event.tick<end_ || cmd.event.tick>=until ||
            cmd.arguments.size()>max_arguments) return false;
        if (i && key(batch[i-1].event)>=key(cmd.event)) ordered=false;
    }
    std::vector<Event> indices;
    if (!ordered) {
        indices.reserve(batch.size());
        for (const auto& c:batch) {
            auto k=c.event;
            k.payload=static_cast<U32>(indices.size());
            indices.push_back(k);
        }
        if (workers ? !EventSorter{}.order(indices,workers) : !order_events(indices)) return false;
    }
    Builder out(*this);
    for (std::size_t i=0;i<batch.size();++i) {
        const auto& c=batch[ordered?i:indices[i].payload];
        const auto dest=out.extend(c.event,static_cast<U32>(c.arguments.size()));
        if (!dest.empty()) std::copy(c.arguments.begin(),c.arguments.end(),dest.begin());
    }
    out.commit(until);
    return true;
}

Command CommandLog::at(U32 index) const & {
    if (index>=count_) throw std::out_of_range("command index");
    const auto pos=std::upper_bound(runs_.begin(),runs_.end(),index,
        [](U32 idx,const Run& run){return idx<run.first;});
    const auto& run=*(pos-1);
    return run.data->get(index-run.first);
}

CommandLog::Cursor CommandLog::scan(Tick first,Tick until) const & {
    if (first<base_.info.tick || until<first || until>end_)
        throw std::out_of_range("unrecorded command interval");
    const auto pos=std::lower_bound(runs_.begin(),runs_.end(),first,
        [](const Run& run,Tick t){return run.data->items.back().event.tick<t;});
    return {*this,static_cast<std::size_t>(pos-runs_.begin()),
        pos==runs_.end()?0:pos->data->lower(first),until};
}
std::optional<Command> CommandLog::Cursor::next() noexcept {
    if (page_==source_->runs_.size()) return {};
    const auto& p=*source_->runs_[page_].data;
    const auto c=p.get(slot_);
    if (c.event.tick>=until_) return {};
    if (++slot_==p.items.size()) {
        ++page_;
        slot_=0;
    }
    return c;
}

CommandLog CommandLog::slice(ArchiveId begin,Tick until) const {
    const auto start=begin.info.tick;
    if (start<base_.info.tick || until<start || until>end_)
        throw std::out_of_range("unrecorded branch interval");
    CommandLog result(begin);
    result.end_=until;
    if (start==until) return result;
    for (const auto& r:runs_) {
        const auto& p=*r.data;
        if (p.items.back().event.tick<start) continue;
        if (p.items.front().event.tick>=until) break;
        if (p.items.front().event.tick>=start && p.items.back().event.tick<until) {
            result.runs_.push_back({result.count_,r.data});
            result.words_+=p.args.size();
            result.count_+=static_cast<U32>(p.items.size());
        } else {
            // Cut through the edge page only. The cut is by time, so all
            // commands with a common tick stay on the same side.
            const auto first=p.lower(start),end=p.lower(until);
            if (first==end) continue;
            const auto offset=first?p.items[first-1].after:0u;
            auto partial=std::make_shared<Page>();
            partial->args.assign(p.args.begin()+offset,p.args.begin()+p.items[end-1].after);
            partial->items.reserve(end-first);
            for (auto i=first;i<end;++i)
                partial->items.push_back({p.items[i].event,p.items[i].after-offset});
            result.runs_.push_back({result.count_,partial});
            result.words_+=partial->args.size();
            result.count_+=static_cast<U32>(partial->items.size());
        }
    }
    return result;
}
CommandLog CommandLog::branch(Tick until) const {return slice(base_,until);}
CommandLog CommandLog::after(ArchiveId id) const {
    if (base_.info.schema!=id.info.schema || base_.info.content!=id.info.content ||
        (base_.info.tick==id.info.tick && id!=base_))
        throw std::invalid_argument("incompatible checkpoint");
    return slice(id,end_);
}

void CommandLog::write(ArchiveWriter& out) const {
    if (out.info()!=header()) throw ArchiveError("command log header mismatch");
    out.begin({marker,1,header_bytes+record_bytes*count_+4*words_});
    out.integer(base_.info.tick);
    out.integer(base_.checksum);
    out.integer(count_);
    out.integer(words_);
    auto cursor=scan(base_.info.tick,end_);
    Columns columns;
    std::array<std::span<const U32>,group_size> buffers;
    std::vector<U32> scratch;
    for (U32 first=0;first<count_;) {
        const auto n=std::min(group_size,count_-first);
        U32 total=0;
        for (U32 i=0;i<n;++i) {
            const auto c=cursor.next().value();
            columns.set(i,c);
            buffers[i]=c.arguments;
            total+=columns.count[i];
        }
        columns.write(out,n);
        if (total && total<=staging_words) {
            scratch.resize(total);
            auto at=scratch.begin();
            for (const auto a:std::span{buffers}.first(n))
                if (!a.empty()) at=std::copy(a.begin(),a.end(),at);
            out.array<U32>(scratch);
        } else if (total) {
            for (const auto a:std::span{buffers}.first(n))
                if (!a.empty()) out.array<U32>(a);
        }
        first+=n;
    }
    out.end();
}

CommandLog CommandLog::read(ArchiveReader& in,ArchiveId expected,CommandLimits limits) {
    const auto info=in.info();
    const auto first=expected.info.tick;
    if (info.schema!=expected.info.schema || info.content!=expected.info.content ||
        info.tick<first || info.tick-first>limits.ticks)
        throw ArchiveError("command log scope mismatch");
    const auto chunk=in.expect(marker);
    if (chunk.bytes<header_bytes || in.integer<Tick>()!=first || in.integer<U32>()!=expected.checksum)
        throw ArchiveError("wrong command log base");
    const auto n=in.integer<U32>();
    const auto words=in.integer<U64>();
    const auto bound=std::min(limits.per_command,max_arguments);
    // The product bound is less than 2^48 and is checked before scaling
    // an untrusted word count or allocating a page.
    if (n>limits.commands || words>limits.words || words>U64{n}*bound ||
        in.remaining()!=record_bytes*n+4*words)
        throw ArchiveError("invalid command log dimensions");
    CommandLog log(expected);
    Builder out(log);
    Event last{};
    Columns columns;
    std::vector<U32> scratch;
    for (U32 base=0;base<n;) {
        const auto batch=std::min(group_size,n-base);
        columns.read(in,batch);
        U32 total=0;
        for (U32 i=0;i<batch;++i) {
            const auto e=columns.event(i);
            const auto count=columns.count[i];
            if (e.tick<first || e.tick>=info.tick || ((base||i) && key(last)>=key(e)) ||
                count>bound || count>words-out.words-total)
                throw ArchiveError("invalid command input");
            total+=count;
            last=e;
        }
        if (total && total<=staging_words) {
            scratch.resize(total);
            in.array<U32>(scratch);
        }
        U32 offset=0;
        for (U32 i=0;i<batch;++i) {
            const auto count=columns.count[i];
            auto args=out.extend(columns.event(i),count);
            if (count) {
                if (total>staging_words) in.array<U32>(args);
                else std::copy_n(scratch.data()+offset,count,args.begin());
                offset+=count;
            }
        }
        base+=batch;
    }
    if (out.words!=words) throw ArchiveError("command argument total mismatch");
    in.end();
    in.finish();
    out.commit(info.tick);
    return log;
}
} // namespace meridian
