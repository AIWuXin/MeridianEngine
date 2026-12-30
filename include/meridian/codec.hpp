#pragma once

#include <meridian/archive.hpp>
#include <meridian/calendar.hpp>
#include <meridian/cadence.hpp>
#include <meridian/membership.hpp>
#include <meridian/ledger.hpp>
#include <meridian/table.hpp>
#include <meridian/transit.hpp>
#include <meridian/range_transit.hpp>
#include <array>
#include <limits>
#include <tuple>
#include <utility>

namespace meridian {

// All decoders return detached data. Validate the application and content
// versions first. Publish the staged state only after ArchiveReader::finish.
template<DiskInteger... T>
void write_table(ArchiveWriter& out, std::uint32_t tag, const Table<T...>& table) {
    auto& image = table.image();
    constexpr std::uint64_t stride = (4ULL + ... + sizeof(T));
    constexpr std::array<std::uint8_t, sizeof...(T)> types{
        static_cast<std::uint8_t>(sizeof(T) | (std::is_signed_v<T> ? 128 : 0))...
    };
    out.begin({tag, 1, 12 + types.size() + stride * table.extent() + image.free.size()*4ULL});
    out.integer<std::uint32_t>(static_cast<std::uint32_t>(types.size()));
    out.array<std::uint8_t>(types);
    out.integer<std::uint32_t>(table.extent());
    out.integer<std::uint32_t>(static_cast<std::uint32_t>(image.free.size()));
    out.array<std::uint32_t>(image.generations);
    out.array<std::uint32_t>(image.free);
    std::apply([&](const auto&... columns) { (out.array<T>(columns), ...); }, image.columns);
    out.end();
}

template<DiskInteger... T>
Table<T...> read_table(ArchiveReader& in, std::uint32_t tag, std::uint32_t max_rows) {
    using Data = Table<T...>;
    constexpr std::uint64_t stride = (4ULL + ... + sizeof(T));
    constexpr std::array<std::uint8_t, sizeof...(T)> expected{
        static_cast<std::uint8_t>(sizeof(T) | (std::is_signed_v<T> ? 128 : 0))...
    };
    static_cast<void>(in.expect(tag));
    if (in.integer<std::uint32_t>() != expected.size()) throw ArchiveError("column count mismatch");
    std::array<std::uint8_t, sizeof...(T)> types{};
    in.array<std::uint8_t>(types);
    if (types != expected) throw ArchiveError("column type mismatch");
    const auto n = in.integer<std::uint32_t>();
    const auto f = in.integer<std::uint32_t>();
    if (n > max_rows || f > n || in.remaining() != stride * n + 4ULL * f)
        throw ArchiveError("invalid table dimensions");
    typename Data::Image next;
    next.generations.resize(n);
    next.free.resize(f);
    in.array<std::uint32_t>(next.generations);
    in.array<std::uint32_t>(next.free);
    std::apply([&](auto&... columns) {
        ((columns.resize(n), in.array<T>(columns)), ...);
    }, next.columns);
    in.end();
    Data table;
    if (!table.restore(std::move(next))) throw ArchiveError("invalid table handles");
    return table;
}

// Events in a chunk are strictly ordered by tick, phase, source and sequence.
// The same codec can store a command log or Calendar::snapshot().
void write_events(ArchiveWriter& out, std::uint32_t tag, std::span<const Event> ordered);
[[nodiscard]] std::vector<Event> read_events(ArchiveReader& in, std::uint32_t tag,
                                             std::uint32_t max_events);

struct TransitLimits {
    std::uint32_t nodes = 1'000'000;
    std::uint32_t links = 4'000'000;
    std::uint32_t journeys = 1'000'000;
    std::uint32_t departures = 4'000'000; // Total timetable offsets.
};
void write_transit(ArchiveWriter& out, std::uint32_t tag, const TransitState& state);
// Checks dimensions and packed fields. Transit::restore checks graph and
// journey invariants while reconstructing the derived queues.
[[nodiscard]] TransitState read_transit(ArchiveReader& in, std::uint32_t tag,
                                        TransitLimits limits = {});

// Two consecutive chunks: ordinary Transit headers and first trips at tag,
// then one length per run at tag+1. limits.journeys bounds compressed runs.
// max_trips bounds represented trips, without materializing those trips.
void write_transit_runs(ArchiveWriter& out,std::uint32_t tag,const TransitRuns& runs);
[[nodiscard]] TransitRuns read_transit_runs(ArchiveReader& in,std::uint32_t tag,
    std::uint32_t max_trips,TransitLimits limits={});

struct LedgerLimits {
    std::uint32_t accounts=4'000'000;
    std::uint32_t open=1'000'000;
    std::uint32_t legs=4'000'000;
};
void write_ledger(ArchiveWriter& out,std::uint32_t tag,const LedgerState& state);
// Decode dimensions first. Ledger::restore checks economic invariants.
[[nodiscard]] LedgerState read_ledger(ArchiveReader& in,std::uint32_t tag,
                                      LedgerLimits limits={});

void write_cadence(ArchiveWriter& out,std::uint32_t tag,const CadenceState& state);
[[nodiscard]] CadenceState read_cadence(ArchiveReader& in,std::uint32_t tag,
                                         std::uint32_t max_subjects);
void write_membership(ArchiveWriter& out,std::uint32_t tag,const MembershipState& state);
[[nodiscard]] MembershipState read_membership(ArchiveReader& in,std::uint32_t tag,
                                              std::uint32_t max_groups,std::uint32_t max_slots);
} // namespace meridian
