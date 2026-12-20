#ifndef ENGINE_PAPER_SETTLEMENT_HPP
#define ENGINE_PAPER_SETTLEMENT_HPP

#include <cstdint>
#include <string>
#include "engine/paper_order.hpp"

namespace native_trading {

// Official cash-settlement observation for the underlying of an expired option.
//
// Every field is supplied by trusted ingestion. This pure core cannot certify the
// documentary provenance or cryptographic authenticity of source_url/source_digest;
// the two booleans are the ingestion layer's assertions, and a false `final` or
// `provenance_verified` is a hard rejection here. `settlement_price` defaults to a
// deliberately invalid -1.0 so an absent observation can never be read as a zero
// settlement or replaced by a last traded price or index close.
struct SettlementObservation {
    std::string provider;
    std::string underlying;
    std::string expiry;              // ISO YYYY-MM-DD, must equal the position's expiry
    double settlement_price = -1.0;  // official final underlying settlement price
    uint64_t source_ms = 0;          // when the official observation was published
    uint64_t available_ms = 0;       // when this process could first use it
    std::string source_url;
    std::string source_digest;
    bool final = false;
    bool provenance_verified = false;
};

// Explicit modelled exit/exercise charges. `known` must be true before any money
// moves: this core never derives tax, STT or exchange rates at runtime and never
// substitutes zero for an unknown cost. `exit_cost` is the total modelled charge in
// account currency; `model_version` names the model that produced it.
struct SettlementCosts {
    bool known = false;
    double exit_cost = 0.0;
    std::string model_version;
};

// Pure reconciliation outcome. Numeric fields stay zero unless `ready` is true, so a
// caller cannot post a partial settlement. `released_commitment` is the single
// release of premium + entry fees + exit reserve for the position; it is reported
// once per assessment, and exactly-once persistence is the caller's responsibility.
struct SettlementAssessment {
    bool ready = false;
    std::string reason;   // "SETTLEMENT_READY" or a SETTLEMENT_* rejection code
    double payoff = 0.0;  // intrinsic value per unit of underlying
    double gross = 0.0;   // quantity * (payoff - entry_price)
    double charges = 0.0; // entry_cost + explicit modelled exit_cost
    double net = 0.0;     // gross - charges
    double released_commitment = 0.0; // entry_price*quantity + entry_cost + exit_reserve

    // Observation availability metadata, copied once the observation is structurally
    // valid and matches the position, even if a later gate rejects settlement.
    std::string observation_provider;
    std::string observation_underlying;
    std::string observation_expiry;
    double observation_settlement_price = 0.0;
    uint64_t observation_source_ms = 0;
    uint64_t observation_available_ms = 0;
    std::string observation_source_url;
    std::string observation_source_digest;
    bool observation_final = false;
    bool observation_provenance_verified = false;
};

// UTC epoch milliseconds of the 15:30:00 IST exchange expiry-close boundary for an
// ISO expiry date. This is the session close of the existing calendar, not a
// financial stop. Returns false for an unparseable or impossible date.
bool expiry_close_deadline_ms(const std::string& expiry, uint64_t& deadline_ms_out);

// Cash-settled long-option expiry reconciliation. Rejects missing/unknown
// observations and costs, mismatched contract identity, premature or future
// settlement, non-final or unverified observations, and non-finite arithmetic.
// A worthless option settles to a payoff of zero legitimately; that is distinct
// from a fabricated zero-price liquidation, which this API cannot express.
SettlementAssessment assess_expiry_settlement(const PaperPosition& position,
                                              const SettlementObservation& observation,
                                              const SettlementCosts& costs,
                                              uint64_t asof_ms);

} // namespace native_trading

#endif // ENGINE_PAPER_SETTLEMENT_HPP
