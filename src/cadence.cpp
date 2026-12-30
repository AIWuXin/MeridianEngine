#include <meridian/cadence.hpp>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
Tick deadline(CadenceSlot s) noexcept {
    const auto r=s.since%s.period;
    const auto gap=s.phase>r ? s.phase-r : Tick{s.period}-r+s.phase;
    return gap>UINT64_MAX-s.since ? UINT64_MAX : s.since+gap;
}
}
struct Cadence::Impl {
    CadenceState state{};
    std::set<std::pair<Tick,U32>> due;
    std::vector<Boundary> edits;
    std::vector<Window> output;
    void renew(U32 id,Tick end,U32 period,U32 phase) {
        auto& s=state.slots[id];
        const auto scheduled=deadline(s);
        output.push_back({id,s.since,end,s.period});
        // A flush before the absolute phase does not change the next deadline.
        if (!period && scheduled>end) { s.since=end; return; }
        auto node=due.extract({scheduled,id});
        s.since=end;
        if (period) { s.period=period; s.phase=phase; }
        node.value().first=deadline(s);
        due.insert(std::move(node));
    }
};
Cadence::Cadence(U32 n,U32 period,Tick at) : impl_(std::make_unique<Impl>()) {
    if (!period || at==UINT64_MAX) throw std::invalid_argument("invalid cadence");
    auto& p=*impl_;
    p.state.now=at;
    p.state.slots.reserve(n);
    p.output.reserve(n);
    for (U32 i=0;i<n;++i) {
        const auto phase=static_cast<U32>((Tick{i}+1)%period);
        auto& s=p.state.slots.emplace_back(CadenceSlot{at,period,phase});
        p.due.emplace(deadline(s),i);
    }
}
Cadence::~Cadence()=default;
Cadence::Cadence(Cadence&&) noexcept=default;
Cadence& Cadence::operator=(Cadence&&) noexcept=default;
Tick Cadence::now() const noexcept { return impl_->state.now; }
Tick Cadence::next() const noexcept {
    return impl_->due.empty()?UINT64_MAX:impl_->due.begin()->first;
}
CadenceSlot Cadence::slot(U32 id) const { return impl_->state.slots.at(id); }
std::span<const Window> Cadence::close(Tick end,std::span<const Boundary> changes) {
    if (end<=now() || end==UINT64_MAX || end>next())
        throw std::invalid_argument("missed or invalid cadence boundary");
    auto& p=*impl_;
    p.edits.assign(changes.begin(),changes.end());
    const auto earlier=[](auto a,auto b){return a.subject<b.subject;};
    if (!std::is_sorted(p.edits.begin(),p.edits.end(),earlier))
        std::sort(p.edits.begin(),p.edits.end(),earlier);
    U32 prior=UINT32_MAX;
    for (auto [id,period,phase]:p.edits) {
        if (id>=p.state.slots.size() || id==prior || (period?phase>=period:phase!=0))
            throw std::invalid_argument("invalid cadence change");
        prior=id;
    }
    p.output.clear();
    for (auto b:p.edits) p.renew(b.subject,end,b.period,b.phase);
    while (next()==end) p.renew(p.due.begin()->second,end,0,0);
    if (!changes.empty() && p.output.size()!=changes.size())
        std::sort(p.output.begin(),p.output.end(),earlier);
    p.state.now=end;
    return p.output;
}
CadenceState Cadence::snapshot() const { return impl_->state; }
bool Cadence::restore(CadenceState state) {
    if (state.slots.size()>UINT32_MAX || state.now==UINT64_MAX) return false;
    auto p=std::make_unique<Impl>();
    for (U32 i=0;i<state.slots.size();++i) {
        const auto& s=state.slots[i];
        if (!s.period || s.phase>=s.period || s.since>state.now || deadline(s)<=state.now)
            return false;
        p->due.emplace(deadline(s),i);
    }
    p->output.reserve(state.slots.size());
    p->state=std::move(state);
    impl_=std::move(p);
    return true;
}
} // namespace meridian
