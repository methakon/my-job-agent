#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "engine/position_path.hpp"

namespace native_trading {
// Cash P&L per underlying/contract unit, NOT a return fraction. Allocation
// samples must be comparable to today's contract premium and net of all other
// economics, but EXCLUDE the four candidate fee terms in PolicyInput (deducted
// once here). Caller owns instrument/structure matching and historical provenance.
// observed_at_ms is when the completed outcome became AVAILABLE, not entry time.
struct OutcomeSample {
    std::uint64_t observed_at_ms{};
    double net_return_per_unit{};
    bool eligible{};
};
struct PolicyInput {
    double available_funds{}, price{}, exit_price{};
    double entry_fee_per_order{}, exit_fee_per_order{};
    double per_unit_entry_fee_rate{}, per_unit_exit_fee_rate{};
    int lot_size{}, available_depth{}; // depth is units, not lots
    std::uint64_t asof_ms{};
    std::uint64_t exploration_cooldown_ms{}; // 0 = no cooldown override (strict lockout on <=0 provisional evidence)
    bool account_known{}, quote_valid{}, exploration_allowed{};
    bool model_validated{}; // independent activation state, NEVER inferred from sample count
    std::vector<OutcomeSample> history;
};
struct Allocation {
    bool approved{}, exploratory{};
    int lots{}, quantity{};
    double commitment{}, expected_net{}, uncertainty{};
    std::string reason;
};
// Bounded long premium only; no shorts/futures/general structure certification.
// Commitment reserves premium AND both modeled order/unit fees. exit_price is
// the executable mark used solely for exit fee notional, not a forecast.
// Equal-weight empirical log(final wealth / wallet), including zero allocation.
// >=2 eligible samples permit sample dispersion; fewer are provisional PAPER.
// uncertainty is sample standard deviation of total candidate cash P&L, not a
// confidence interval. With no eligible outcomes expected_net=0 is an unavailable
// estimate sentinel; with <2 outcomes uncertainty=0 is likewise unavailable, not
// certainty. Read exploratory/reason before interpreting these fields.
// No promise that the empirical distribution generalizes. Provisional exploration
// must retain positive cash even under full premium loss including reserved fees.
// The same positive-wealth domain applies to empirical allocations; it is not a
// fixed percentage cap and does not certify portfolio-independent loss scenarios.
Allocation allocate(const PolicyInput& input);

struct ValidationSummary {
    bool activated{};
    std::size_t eligible_samples{};
    std::size_t oos_evaluated{};
    std::size_t oos_trades{};
    double mean_oos_log_growth{};
    std::string reason;
};
// Chronological walk-forward out-of-sample validation: trains only on prefix [0..i-1]
// and evaluates realized log-wealth growth on held-out sample [i]. Activates only when
// sufficient held-out OOS trades were taken and cumulative OOS log-growth is positive.
ValidationSummary validate_empirical_model(const PolicyInput& input,
                                           std::size_t min_train_samples = 4,
                                           std::size_t min_oos_samples = 2);

enum class PositionAction { Unknown, Hold, Exit };
struct ContinuationInput {
    double immediate_exit_value{}; // finite executable net cash; fees may exceed proceeds
    // WHOLE POSITION incremental net cash versus liquidating NOW, NOT per-unit
    // fractions despite the shared OutcomeSample field name. Includes all fees.
    std::vector<OutcomeSample> incremental_outcomes;
    std::uint64_t asof_ms{};
    bool quote_valid{}, exposure_feasible{};
    // Path conditioning (opt-in). When enabled, each incremental outcome is
    // weighted by the similarity of the path state it was observed in to the
    // position's current path state. The decision rule itself is unchanged: the
    // weighted mean incremental net cash is still compared with zero. Because the
    // weights depend on the position's own path, two positions with identical
    // current liquidation value and different excursions can legitimately reach
    // different HOLD/EXIT outcomes.
    bool path_conditioned{};
    PathState current_path{};
    // Same length as incremental_outcomes when path_conditioned. A size mismatch
    // is a programming error and produces Unknown, never a silent partial match.
    std::vector<PathState> sample_paths{};
};
struct ContinuationDecision {
    PositionAction action{PositionAction::Unknown};
    double expected_incremental_net{};
    std::string reason;
};
ContinuationDecision assess_continuation(const ContinuationInput& input);
} // namespace native_trading
