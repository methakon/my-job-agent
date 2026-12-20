#include "adaptive_policy.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace native_trading {
namespace {
bool nonnegative(double x) { return std::isfinite(x) && x>=0; }
bool representable(long double x) {
    return std::isfinite(x) && std::abs(x)<=std::numeric_limits<double>::max();
}
}
Allocation allocate(const PolicyInput& p) {
    auto deny=[](const char* r) { Allocation a; a.reason=r; return a; };
    if (!p.account_known || !p.quote_valid || !p.asof_ms)
        return deny("UNKNOWN_ACCOUNT_OR_CURRENT_DATA");
    if (!nonnegative(p.available_funds) || !nonnegative(p.price) || p.price==0 ||
        !nonnegative(p.exit_price) || !nonnegative(p.entry_fee_per_order) ||
        !nonnegative(p.exit_fee_per_order) || !nonnegative(p.per_unit_entry_fee_rate) ||
        !nonnegative(p.per_unit_exit_fee_rate) || p.lot_size<=0 || p.available_depth<0)
        return deny("INVALID_INPUT");
    const long double wallet=p.available_funds;
    const long double fixed=static_cast<long double>(p.entry_fee_per_order)+p.exit_fee_per_order;
    const long double variable=static_cast<long double>(p.price)*p.per_unit_entry_fee_rate+
        static_cast<long double>(p.exit_price)*p.per_unit_exit_fee_rate;
    const long double unit=static_cast<long double>(p.price)+variable;
    if (!representable(fixed) || !representable(unit)) return deny("NUMERIC_OVERFLOW");
    if (wallet<=fixed) return deny("INSUFFICIENT_FUNDS");
    const long double capacity=std::floor((wallet-fixed)/unit/p.lot_size);
    const int depth_lots=p.available_depth/p.lot_size;
    int max_lots=static_cast<int>(std::min(capacity,static_cast<long double>(depth_lots)));
    // Keep the domain of log wealth valid even for the bounded full-premium-loss
    // scenario, not merely the losses that happened in a tiny empirical sample.
    if(max_lots>0 && fixed+static_cast<long double>(max_lots)*p.lot_size*unit>=wallet)--max_lots;
    if (max_lots<1) return deny("INSUFFICIENT_FUNDS_OR_DEPTH");
    std::vector<long double> scenarios;
    std::uint64_t latest_observed_ms=0;
    for (const auto& s:p.history) {
        if (!s.eligible || s.observed_at_ms>p.asof_ms) continue;
        if (!s.observed_at_ms || !std::isfinite(s.net_return_per_unit) ||
            s.net_return_per_unit < -p.price) return deny("INVALID_BOUNDED_LONG_HISTORY");
        if (s.observed_at_ms > latest_observed_ms) latest_observed_ms = s.observed_at_ms;
        // Each premium-change scenario has its OWN future exit turnover. The
        // executable current mark is a reserve/liquidation input, not a forecast.
        const long double exit_premium=static_cast<long double>(p.price)+s.net_return_per_unit;
        const long double net=static_cast<long double>(s.net_return_per_unit)-
            static_cast<long double>(p.price)*p.per_unit_entry_fee_rate-exit_premium*p.per_unit_exit_fee_rate;
        if(!representable(net))return deny("NUMERIC_OVERFLOW");
        scenarios.push_back(net);
    }
    const bool exploratory=!p.model_validated || scenarios.size()<2;
    if (exploratory && !p.exploration_allowed)
        return deny(scenarios.size()<2?"INSUFFICIENT_HISTORY":"EMPIRICAL_MODEL_NOT_ACTIVATED");
    auto score=[&](int lots) {
        const long double q=static_cast<long double>(lots)*p.lot_size;
        long double mean=0; std::size_t n=0;
        for (auto s:scenarios) {
            const long double pnl=q*s-fixed;
            const long double wealth=wallet+pnl;
            if (!(wealth>0) || !representable(pnl) || !representable(wealth))
                return -std::numeric_limits<long double>::infinity();
            const auto growth=std::log1p(pnl/wallet);
            if (!std::isfinite(growth)) return -std::numeric_limits<long double>::infinity();
            mean+=(growth-mean)/static_cast<long double>(++n);
        }
        return mean;
    };
    int lots=1;
    bool cooldown_probe=false;
    if(exploratory && scenarios.size()>=2 && !(score(1)>0)) {
        const bool cooldown_elapsed = p.exploration_cooldown_ms > 0 && latest_observed_ms > 0 &&
            p.asof_ms > latest_observed_ms && (p.asof_ms - latest_observed_ms) >= p.exploration_cooldown_ms;
        if (!cooldown_elapsed) return deny("NONPOSITIVE_PROVISIONAL_EVIDENCE");
        cooldown_probe=true;
    }
    if (!exploratory) {
        // The positive-quantity objective is concave. Search its integer maximum;
        // compare that maximum separately against the zero-fee abstention point.
        int lo=1, hi=max_lots;
        while (lo<hi) {
            const int mid=lo+(hi-lo)/2;
            if (score(mid+1)>score(mid)) lo=mid+1; else hi=mid;
        }
        lots=lo;
        if (!(score(lots)>0)) return deny("NONPOSITIVE_EMPIRICAL_LOG_GROWTH");
    }
    Allocation a;
    a.quantity=lots*p.lot_size; a.lots=lots;
    const long double commitment=fixed+static_cast<long double>(a.quantity)*unit;
    if (!representable(commitment) || commitment>wallet) return deny("NUMERIC_OR_CAPITAL_INFEASIBILITY");
    // Provisional exploration still cannot consume all wealth under total loss.
    if (exploratory && !(wallet-commitment>0)) return deny("NONPOSITIVE_WORST_CASE_WEALTH");
    long double mean=0; std::size_t n=0;
    for (auto s:scenarios) mean+=(s-mean)/static_cast<long double>(++n);
    const long double net=scenarios.empty()?0:static_cast<long double>(a.quantity)*mean-fixed;
    long double variance=0;
    if (scenarios.size()>1) {
        for (auto s:scenarios) {
            const long double d=(s-mean)*a.quantity;
            variance+=d*d/static_cast<long double>(scenarios.size()-1);
        }
    }
    const long double uncertainty=std::sqrt(variance);
    if (!representable(net) || !representable(uncertainty)) return deny("NUMERIC_OVERFLOW");
    a.approved=true; a.exploratory=exploratory; a.commitment=static_cast<double>(commitment);
    a.expected_net=static_cast<double>(net); a.uncertainty=static_cast<double>(uncertainty);
    a.reason=exploratory?
        (cooldown_probe ? "EXPLORATORY_PAPER: cooldown re-exploration after prior nonpositive evidence"
                        : "EXPLORATORY_PAPER: provisional; model not activated or insufficient history; expected_net=0 when unavailable") :
        "EMPIRICAL_LOG_GROWTH: in-sample evidence, not validated out-of-sample";
    return a;
}
ContinuationDecision assess_continuation(const ContinuationInput& p) {
    auto unknown=[](const char* reason) {
        return ContinuationDecision{PositionAction::Unknown,0,reason};
    };
    if (!p.quote_valid || !p.asof_ms || !std::isfinite(p.immediate_exit_value))
        return unknown("UNKNOWN_EXECUTABLE_LIQUIDATION");
    if (!p.exposure_feasible)
        return {PositionAction::Exit,0,"INFEASIBLE_EXPOSURE"};
    const bool use_path = p.path_conditioned && p.current_path.seen;
    // The sample-path vector is only required when weighting is actually possible.
    // Without a current path the refinement cannot run, so an absent vector degrades
    // to the disclosed unweighted estimate instead of becoming a hard error.
    if (use_path && p.sample_paths.size() != p.incremental_outcomes.size())
        return unknown("PATH_SAMPLE_MISMATCH");
    long double weighted_sum = 0, weight_sum = 0;
    long double mean=0; std::size_t n=0;
    for (std::size_t i=0;i<p.incremental_outcomes.size();++i) {
        const auto& s=p.incremental_outcomes[i];
        if (!s.eligible || s.observed_at_ms>p.asof_ms) continue;
        if (!s.observed_at_ms || !std::isfinite(s.net_return_per_unit))
            return unknown("INVALID_INCREMENTAL_HISTORY");
        mean+=(static_cast<long double>(s.net_return_per_unit)-mean)/static_cast<long double>(++n);
        if (use_path) {
            const long double weight=path_similarity(p.current_path,p.sample_paths[i]);
            if (!std::isfinite(static_cast<double>(weight)) || weight<0.0L)
                return unknown("PATH_WEIGHT_INVALID");
            weighted_sum+=static_cast<long double>(s.net_return_per_unit)*weight;
            weight_sum+=weight;
        }
    }
    if (!n) return unknown("NO_AVAILABLE_INCREMENTAL_HISTORY");
    if (!representable(mean) || !representable(static_cast<long double>(p.immediate_exit_value)+mean))
        return unknown("NUMERIC_OVERFLOW");
    if (use_path) {
        // No sample is close to the current path: the refinement has no matched
        // evidence. Disclose it and fall back to the unweighted estimate rather
        // than pretending a distant observation is a match or abstaining where the
        // unweighted rule already speaks.
        if (!(weight_sum>0)) {
            return {mean>0?PositionAction::Hold:PositionAction::Exit, static_cast<double>(mean),
                mean>0?"POSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT:PATH_UNMATCHED_UNWEIGHTED":
                        "NONPOSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT:PATH_UNMATCHED_UNWEIGHTED"};
        }
        const long double weighted=weighted_sum/weight_sum;
        if (!representable(weighted) || !representable(static_cast<long double>(p.immediate_exit_value)+weighted))
            return unknown("NUMERIC_OVERFLOW");
        return {weighted>0?PositionAction::Hold:PositionAction::Exit, static_cast<double>(weighted),
            weighted>0?"POSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT:PATH_WEIGHTED":
                        "NONPOSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT:PATH_WEIGHTED"};
    }
    const char* suffix = p.path_conditioned ? ":PATH_UNAVAILABLE_UNWEIGHTED" : "";
    return {mean>0?PositionAction::Hold:PositionAction::Exit, static_cast<double>(mean),
        mean>0?(std::string("POSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT")+suffix)
               :(std::string("NONPOSITIVE_INCREMENTAL_NET_VS_EXECUTABLE_EXIT")+suffix)};
}

ValidationSummary validate_empirical_model(const PolicyInput& p,
                                           std::size_t min_train_samples,
                                           std::size_t min_oos_samples) {
    ValidationSummary vs;
    if (!p.account_known || !p.quote_valid || !p.asof_ms || !nonnegative(p.available_funds) ||
        !nonnegative(p.price) || p.price==0 || !nonnegative(p.exit_price) ||
        !nonnegative(p.entry_fee_per_order) || !nonnegative(p.exit_fee_per_order) ||
        !nonnegative(p.per_unit_entry_fee_rate) || !nonnegative(p.per_unit_exit_fee_rate) ||
        p.lot_size<=0 || p.available_depth<0) {
        vs.reason="INVALID_VALIDATION_INPUT";
        return vs;
    }
    std::vector<OutcomeSample> ordered;
    ordered.reserve(p.history.size());
    for (const auto& s : p.history) {
        if (!s.eligible || s.observed_at_ms>p.asof_ms) continue;
        if (!s.observed_at_ms || !std::isfinite(s.net_return_per_unit) ||
            s.net_return_per_unit < -p.price) {
            vs.reason="INVALID_BOUNDED_LONG_HISTORY";
            return vs;
        }
        ordered.push_back(s);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const OutcomeSample& a, const OutcomeSample& b){ return a.observed_at_ms < b.observed_at_ms; });
    vs.eligible_samples = ordered.size();
    if (ordered.size() < min_train_samples + min_oos_samples) {
        vs.reason="INSUFFICIENT_WALK_FORWARD_HISTORY";
        return vs;
    }
    const long double wallet = p.available_funds;
    const long double fixed = static_cast<long double>(p.entry_fee_per_order) + p.exit_fee_per_order;
    long double cumulative_oos_growth = 0;
    for (std::size_t i = min_train_samples; i < ordered.size(); ++i) {
        ++vs.oos_evaluated;
        PolicyInput step = p;
        step.model_validated = true;
        step.exploration_allowed = false;
        step.asof_ms = ordered[i].observed_at_ms;
        step.history.assign(ordered.begin(), ordered.begin() + static_cast<std::ptrdiff_t>(i));
        const Allocation alloc = allocate(step);
        if (!alloc.approved || alloc.quantity <= 0) continue;
        const long double r = ordered[i].net_return_per_unit;
        const long double exit_prem = static_cast<long double>(p.price) + r;
        const long double net = r - static_cast<long double>(p.price) * p.per_unit_entry_fee_rate -
            exit_prem * p.per_unit_exit_fee_rate;
        const long double pnl = static_cast<long double>(alloc.quantity) * net - fixed;
        const long double wealth = wallet + pnl;
        if (!(wealth > 0) || !representable(pnl) || !representable(wealth)) {
            vs.reason="OOS_BANKRUPTCY_OR_OVERFLOW";
            return vs;
        }
        const long double g = std::log1p(pnl / wallet);
        if (!std::isfinite(g)) {
            vs.reason="NUMERIC_OVERFLOW";
            return vs;
        }
        cumulative_oos_growth += g;
        ++vs.oos_trades;
    }
    if (vs.oos_trades < min_oos_samples) {
        vs.reason="INSUFFICIENT_OOS_TRADES";
        return vs;
    }
    vs.mean_oos_log_growth = static_cast<double>(cumulative_oos_growth / static_cast<long double>(vs.oos_trades));
    if (cumulative_oos_growth > 0) {
        vs.activated = true;
        vs.reason = "WALK_FORWARD_OOS_VALIDATED";
    } else {
        vs.reason = "NONPOSITIVE_OOS_LOG_GROWTH";
    }
    return vs;
}
} // namespace native_trading
