#pragma once
#include <cstdint>
#include <string>

namespace native_trading {

// Path state of one paper position, accumulated only from observed executable
// exit marks. Every field is a measurement or a count; nothing here is modelled,
// interpolated or inferred from the entry premium.
//
// `entry_mark` is the executable exit mark (bid) at the position's first
// observation, NOT the premium paid. Distance travelled must be measured against
// what a close would actually have realised at that moment.
struct PathState {
    bool seen = false;          // false means "no valid observation yet", not zero
    std::uint64_t first_ms = 0;
    std::uint64_t last_ms = 0;
    std::uint64_t observations = 0;
    double entry_mark = 0.0;
    double last = 0.0;          // most recent observed executable exit mark
    double mfe = 0.0;           // maximum favourable excursion (highest bid seen)
    double mae = 0.0;           // maximum adverse excursion (lowest bid seen)
    std::uint64_t mfe_ms = 0;
    std::uint64_t mae_ms = 0;
};

// Declared conditioning resolution for path similarity. This is a smoothing
// bandwidth, NOT a risk limit and NOT a trade gate: it only shapes how much
// weight an earlier observation receives. Changing it is a new version and
// therefore a new trial under AD-09.
struct PathKernel {
    static constexpr const char* version = "path-kernel-v1";
    static constexpr double drawdown_bandwidth = 0.25;  // fraction of MFE
    static constexpr double gain_bandwidth = 0.25;      // fraction of entry mark
    static constexpr double elapsed_bandwidth = 1.0;    // log-ratio of elapsed time
};

bool valid_executable_mark(double bid);

// Accumulates one observed mark. Rejects non-finite/non-positive prices, marks
// that were not executable, unknown/future/stale source times, and duplicate or
// out-of-order observations. On rejection `prior` is returned unchanged and
// `accepted` is false: an unverified mark must never create or move an excursion.
PathState observe_path(const PathState& prior, double bid, std::uint64_t source_ms,
                       std::uint64_t asof_ms, bool executable, std::uint64_t max_age_ms,
                       bool& accepted);

// Symmetric similarity in [0, 1] between two path states. Returns 0 when either
// state is unavailable, so an absent path can never act as a perfect match.
double path_similarity(const PathState& a, const PathState& b);

// Derived, read-only description of a path. Every field is unavailable when
// `known` is false; none of them is a threshold.
struct PathSummary {
    bool known = false;
    std::uint64_t observations = 0;
    std::uint64_t elapsed_ms = 0;
    double gain_from_entry = 0.0;      // (last - entry_mark) / entry_mark
    double drawdown_from_mfe = 0.0;    // (mfe - last) / mfe, in [0, 1]
    double mfe_gain = 0.0;             // (mfe - entry_mark) / entry_mark
    double mae_loss = 0.0;             // (mae - entry_mark) / entry_mark, <= 0
};
PathSummary summarize_path(const PathState& state);

} // namespace native_trading
