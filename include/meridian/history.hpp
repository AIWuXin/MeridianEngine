#pragma once

#include <meridian/archive.hpp>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

// Facts describe observed decisions. The application defines the meaning of
// subject, kind and value. IDs are local to one history and start at one.
using FactId=std::uint64_t;
struct Fact {
    Tick tick;
    std::uint64_t subject, value;
    std::uint32_t kind;
    bool operator==(const Fact&) const = default;
};
struct HistoryCapacity {
    std::uint32_t facts,links;
    bool operator==(const HistoryCapacity&) const = default;
};
struct Evidence {
    FactId id;
    Fact fact;
    std::vector<FactId> causes;
    bool operator==(const Evidence&) const = default;
};
struct Explanation {
    // All three arrays ascend by id. Shared ancestors appear once.
    std::vector<Evidence> records;
    std::vector<FactId> expired; // Referenced facts outside retention.
    std::vector<FactId> omitted; // Unvisited frontier at the query limit.
    bool complete() const noexcept {return expired.empty() && omitted.empty();}
    bool operator==(const Explanation&) const = default;
};

// Bounded, single-writer diagnostic graph. Never infer an edge from timing
// or read this optional history back into a rule. Dropping a fact cannot
// change the result of the simulated decision.
class CausalHistory {
public:
    static constexpr std::uint32_t max_causes=16;
    explicit CausalHistory(HistoryCapacity capacity);
    ~CausalHistory();
    CausalHistory(CausalHistory&&) noexcept;
    CausalHistory& operator=(CausalHistory&&) noexcept;
    CausalHistory(const CausalHistory&)=delete;
    CausalHistory& operator=(const CausalHistory&)=delete;
    [[nodiscard]] HistoryCapacity capacity() const noexcept;
    [[nodiscard]] HistoryCapacity retained() const noexcept;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
    [[nodiscard]] FactId first() const noexcept;
    [[nodiscard]] FactId next() const noexcept;
    [[nodiscard]] std::optional<Fact> get(FactId id) const noexcept;
    // No allocations on success. Time is nondecreasing. Every parent must
    // be a distinct previously issued id, possibly expired. Dependencies
    // are unordered and stored canonically. Reject before any eviction.
    [[nodiscard]] FactId append(Fact fact,std::span<const FactId> causes={});
    [[nodiscard]] FactId append(Fact fact,std::initializer_list<FactId> causes) {
        return append(fact,std::span<const FactId>{causes.begin(),causes.size()});
    }
    // Expand newest first, at most limit records, without recursion.
    // Invalid (zero or never issued) roots throw. Expired roots are reported.
    [[nodiscard]] Explanation explain(FactId root,std::uint32_t limit=128) const;
    // Optional diagnostics chunk. The capacity on disk must fit both
    // caller-provided limits, even if the retained window is small.
    void write(ArchiveWriter& out,std::uint32_t tag) const;
    static CausalHistory read(ArchiveReader& in,std::uint32_t tag,HistoryCapacity limits);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
