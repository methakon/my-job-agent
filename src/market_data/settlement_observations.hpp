#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "engine/paper_settlement.hpp"

namespace native_trading {

// Loads the versioned settlement TSV written by
// scripts/refresh_native_settlements.py. The file carries the digest of the
// exchange bhavcopy it was derived from; this loader can only check that a
// well-formed digest and an official exchange URL are present. It cannot re-verify
// the downloaded bytes, so `provenance_verified` is an INGESTION assertion and is
// never upgraded here beyond what the file states.
class SettlementObservations {
public:
    // A settlement file is usable for max_age_ms from its generation time. A file
    // dated in the future fails closed; a failed load clears all prior state.
    static constexpr std::uint64_t max_age_ms = 7ULL * 24 * 60 * 60 * 1000;
    bool load_tsv(const std::string& path, std::uint64_t now_ms, std::string& error);
    const std::vector<SettlementObservation>& observations() const noexcept { return rows_; }
    const SettlementObservation* find(const std::string& provider,
                                      const std::string& underlying,
                                      const std::string& expiry) const noexcept;
private:
    std::vector<SettlementObservation> rows_;
    std::uint64_t generated_ms_ = 0;
};

} // namespace native_trading
