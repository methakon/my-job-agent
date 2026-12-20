#ifndef ENGINE_DECISION_CONTEXT_HPP
#define ENGINE_DECISION_CONTEXT_HPP
#include "engine/tick_receiver.hpp"
#include "engine/feature_engine.hpp"
#include <string>

namespace native_trading {
struct CandidateState {
    bool metadata_known = false;
    bool session_open = false;
    uint64_t asof_ms = 0;
    uint64_t max_age_ms = 10000; // feed-integrity timeout, not a financial limit
};
std::string candidate_data_status(const CanonicalOptionTick&, const CandidateState&);
std::string decision_snapshot(const CanonicalOptionTick&, const MicrostructureFeatures&,
                              const CandidateState&, const std::string& reason,
                              const std::string& policy_detail = "{}");
std::string json_string(const std::string& value);
std::string utc_datetime(uint64_t epoch_ms);
}
#endif
