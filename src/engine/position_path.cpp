#include "engine/position_path.hpp"

#include <cmath>

namespace native_trading {
namespace {

constexpr double kMaxAgeFloor = 0.0;

double clamp(double value, double low, double high) {
    return value < low ? low : (value > high ? high : value);
}

} // namespace

bool valid_executable_mark(double bid) {
    return std::isfinite(bid) && bid > 0.0;
}

PathState observe_path(const PathState& prior, double bid, std::uint64_t source_ms,
                       std::uint64_t asof_ms, bool executable, std::uint64_t max_age_ms,
                       bool& accepted) {
    accepted = false;
    if (!executable || !valid_executable_mark(bid)) return prior;
    if (!source_ms || !asof_ms) return prior;
    if (source_ms > asof_ms) return prior;
    if (max_age_ms > kMaxAgeFloor && asof_ms - source_ms > max_age_ms) return prior;
    if (prior.seen && source_ms <= prior.last_ms) return prior; // duplicate / out of order

    PathState next = prior;
    if (!next.seen) {
        next.seen = true;
        next.first_ms = source_ms;
        next.entry_mark = bid;
        next.last = bid;
        next.mfe = bid;
        next.mae = bid;
        next.mfe_ms = source_ms;
        next.mae_ms = source_ms;
        next.observations = 1;
    } else {
        next.last = bid;
        if (bid > next.mfe) { next.mfe = bid; next.mfe_ms = source_ms; }
        if (bid < next.mae) { next.mae = bid; next.mae_ms = source_ms; }
        if (next.observations < UINT64_MAX) ++next.observations;
    }
    next.last_ms = source_ms;
    accepted = true;
    return next;
}

double path_similarity(const PathState& a, const PathState& b) {
    // An unavailable path is not evidence of similarity. Zero weight, never one.
    if (!a.seen || !b.seen) return 0.0;
    if (a.entry_mark <= 0.0 || b.entry_mark <= 0.0) return 0.0;
    if (a.mfe <= 0.0 || b.mfe <= 0.0) return 0.0;

    // Compare shape, not level: each state is normalised by its own reference
    // point, so the same geometry at a different premium is treated as the same
    // geometry. Gain is clamped to a bounded range so a single extreme excursion
    // cannot dominate the metric.
    const double gain_a = clamp((a.mfe - a.entry_mark) / a.entry_mark, -1.0, 3.0);
    const double gain_b = clamp((b.mfe - b.entry_mark) / b.entry_mark, -1.0, 3.0);
    const double draw_a = clamp((a.mfe - a.mae) / a.mfe, 0.0, 1.0);
    const double draw_b = clamp((b.mfe - b.mae) / b.mfe, 0.0, 1.0);
    const double log_a = std::log1p(static_cast<double>(a.last_ms - a.first_ms) / 60000.0);
    const double log_b = std::log1p(static_cast<double>(b.last_ms - b.first_ms) / 60000.0);

    const double d_gain = (gain_a - gain_b) / PathKernel::gain_bandwidth;
    const double d_draw = (draw_a - draw_b) / PathKernel::drawdown_bandwidth;
    const double d_time = (log_a - log_b) / PathKernel::elapsed_bandwidth;
    const double exponent = -0.5 * (d_gain * d_gain + d_draw * d_draw + d_time * d_time);
    if (!std::isfinite(exponent)) return 0.0;
    const double weight = std::exp(exponent);
    if (!std::isfinite(weight) || weight < 0.0) return 0.0;
    return weight > 1.0 ? 1.0 : weight;
}

PathSummary summarize_path(const PathState& state) {
    PathSummary out;
    if (!state.seen || state.entry_mark <= 0.0) return out;
    out.known = true;
    out.observations = state.observations;
    out.elapsed_ms = state.last_ms > state.first_ms ? state.last_ms - state.first_ms : 0;
    // `last` is not stored separately: the caller's live mark equals the most
    // recent observation, and these helpers describe excursions relative to the
    // references that ARE stored.
    out.mfe_gain = (state.mfe - state.entry_mark) / state.entry_mark;
    out.mae_loss = (state.mae - state.entry_mark) / state.entry_mark;
    out.gain_from_entry = (state.last - state.entry_mark) / state.entry_mark;
    out.drawdown_from_mfe = state.mfe > 0.0
        ? clamp((state.mfe - state.last) / state.mfe, 0.0, 1.0) : 0.0;
    for (double value : {out.gain_from_entry, out.drawdown_from_mfe, out.mfe_gain, out.mae_loss})
        if (!std::isfinite(value)) return PathSummary{};
    return out;
}

} // namespace native_trading
