// Hermetic checks for position path state. No network, database, feed or clock.
#include "engine/position_path.hpp"
#include "engine/adaptive_policy.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <string>

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::cerr << "FAIL line " << __LINE__ << ": " #x "\n"; } } while (0)

using namespace native_trading;

namespace {

constexpr std::uint64_t kFresh = 10000;

PathState seed(double mark = 100.0, std::uint64_t at = 1000) {
    PathState state;
    bool ok = false;
    state = observe_path(state, mark, at, at, true, kFresh, ok);
    if (!ok) std::cerr << "FIXTURE BROKEN: seed rejected\n";
    return state;
}

} // namespace

int main() {
    // ---- accumulation from observed executable marks only -----------------
    {
        PathState state;
        bool ok = false;
        state = observe_path(state, 100.0, 1000, 1000, true, kFresh, ok);
        CHECK(ok);
        CHECK(state.seen);
        CHECK(state.entry_mark == 100.0 && state.last == 100.0);
        CHECK(state.mfe == 100.0 && state.mae == 100.0);
        CHECK(state.observations == 1);
        CHECK(state.first_ms == 1000 && state.last_ms == 1000);

        state = observe_path(state, 130.0, 2000, 2000, true, kFresh, ok);
        CHECK(ok && state.mfe == 130.0 && state.mfe_ms == 2000 && state.mae == 100.0);
        state = observe_path(state, 70.0, 3000, 3000, true, kFresh, ok);
        CHECK(ok && state.mae == 70.0 && state.mae_ms == 3000 && state.mfe == 130.0);
        state = observe_path(state, 90.0, 4000, 4000, true, kFresh, ok);
        CHECK(ok && state.last == 90.0 && state.mfe == 130.0 && state.mae == 70.0);
        CHECK(state.observations == 4);

        const auto summary = summarize_path(state);
        CHECK(summary.known);
        CHECK(std::abs(summary.gain_from_entry - (-0.10)) < 1e-12);   // 90 vs 100
        CHECK(std::abs(summary.mfe_gain - 0.30) < 1e-12);            // 130 vs 100
        CHECK(std::abs(summary.mae_loss - (-0.30)) < 1e-12);         // 70 vs 100
        CHECK(std::abs(summary.drawdown_from_mfe - (40.0 / 130.0)) < 1e-12);
        CHECK(summary.elapsed_ms == 3000);
        CHECK(summary.observations == 4);
    }

    // ---- a rejected observation must not create or move an excursion ------
    {
        const auto base = seed(100.0, 1000);
        bool ok = true;
        struct Case { const char* tag; double bid; std::uint64_t source, asof; bool executable; std::uint64_t age; };
        const Case cases[] = {
            {"zero price", 0.0, 2000, 2000, true, kFresh},
            {"negative price", -5.0, 2000, 2000, true, kFresh},
            {"nan price", std::numeric_limits<double>::quiet_NaN(), 2000, 2000, true, kFresh},
            {"inf price", std::numeric_limits<double>::infinity(), 2000, 2000, true, kFresh},
            {"not executable", 200.0, 2000, 2000, false, kFresh},
            {"no source time", 200.0, 0, 2000, true, kFresh},
            {"future source", 200.0, 5000, 2000, true, kFresh},
            {"stale source", 200.0, 1000, 30000, true, kFresh},
            {"duplicate time", 200.0, 1000, 1000, true, kFresh},
            {"out of order", 200.0, 500, 1000, true, kFresh},
        };
        for (const auto& c : cases) {
            ok = true;
            const auto after = observe_path(base, c.bid, c.source, c.asof, c.executable, c.age, ok);
            CHECK(!ok);
            CHECK(!after.seen || (after.mfe == base.mfe && after.mae == base.mae &&
                                  after.last == base.last && after.observations == base.observations));
        }
        // An unacceptable mark must also not be able to seed a fresh path.
        ok = true;
        const PathState empty;
        const auto seeded = observe_path(empty, 100.0, 1000, 1000, false, kFresh, ok);
        CHECK(!ok && !seeded.seen);
    }

    // ---- an unavailable path is never similar ----------------------------
    {
        const auto live = seed(100.0, 1000);
        const PathState unknown;
        CHECK(path_similarity(live, unknown) == 0.0);
        CHECK(path_similarity(unknown, live) == 0.0);
        CHECK(path_similarity(unknown, unknown) == 0.0);
        CHECK(path_similarity(live, live) == 1.0);          // exact match
        CHECK(path_similarity(live, live) == path_similarity(live, live));
    }

    // ---- similarity is symmetric, bounded and shape-relative -------------
    {
        bool ok = false;
        PathState a; a = observe_path(a, 100.0, 1000, 1000, true, kFresh, ok);
        a = observe_path(a, 150.0, 2000, 2000, true, kFresh, ok);
        a = observe_path(a, 120.0, 3000, 3000, true, kFresh, ok);

        // Same geometry, ten times the premium: normalisation must make it match.
        PathState scaled; scaled = observe_path(scaled, 1000.0, 1000, 1000, true, kFresh, ok);
        scaled = observe_path(scaled, 1500.0, 2000, 2000, true, kFresh, ok);
        scaled = observe_path(scaled, 1200.0, 3000, 3000, true, kFresh, ok);
        CHECK(std::abs(path_similarity(a, scaled) - 1.0) < 1e-9);

        // A different shape must score strictly lower.
        PathState other; other = observe_path(other, 100.0, 1000, 1000, true, kFresh, ok);
        other = observe_path(other, 60.0, 2000, 2000, true, kFresh, ok);
        other = observe_path(other, 55.0, 3000, 3000, true, kFresh, ok);
        const double close = path_similarity(a, scaled);
        const double far = path_similarity(a, other);
        CHECK(far < close);
        CHECK(far >= 0.0 && far <= 1.0);
        CHECK(std::abs(path_similarity(a, other) - path_similarity(other, a)) < 1e-12);
    }

    // ---- continuation: opt-in path conditioning --------------------------
    // Two positions with the SAME incremental outcomes and the SAME current
    // liquidation value reach different outcomes because their paths differ.
    {
        ContinuationInput base;
        base.immediate_exit_value = 100.0;
        base.asof_ms = 5000;
        base.quote_valid = true;
        base.exposure_feasible = true;
        base.incremental_outcomes = {{1000, 30.0, true}, {2000, -20.0, true}};

        bool ok = false;
        // Sample 0 was observed while the position was rising; sample 1 while it fell.
        PathState up; up = observe_path(up, 100.0, 900, 900, true, kFresh, ok);
        up = observe_path(up, 160.0, 1000, 1000, true, kFresh, ok);
        PathState down; down = observe_path(down, 100.0, 1900, 1900, true, kFresh, ok);
        down = observe_path(down, 55.0, 2000, 2000, true, kFresh, ok);

        // Position A: currently on the rising path -> the +30 sample dominates.
        ContinuationInput a = base;
        a.path_conditioned = true;
        a.current_path = up;
        a.sample_paths = {up, down};
        const auto da = assess_continuation(a);
        CHECK(da.action == PositionAction::Hold);
        CHECK(da.reason.find("PATH_WEIGHTED") != std::string::npos);

        // Position B: identical outcomes and identical immediate_exit_value, but
        // currently on the falling path -> the -20 sample dominates -> EXIT.
        ContinuationInput b = base;
        b.path_conditioned = true;
        b.current_path = down;
        b.sample_paths = {up, down};
        const auto db = assess_continuation(b);
        CHECK(db.action == PositionAction::Exit);
        CHECK(db.reason.find("PATH_WEIGHTED") != std::string::npos);

        // The weighted estimates must actually differ; the conclusion follows from
        // the evidence weights, not from an added rule.
        CHECK(std::abs(da.expected_incremental_net - db.expected_incremental_net) > 1e-6);
        // Unweighted, the same outcomes are unambiguously positive.
        const auto unweighted = assess_continuation(base);
        CHECK(unweighted.action == PositionAction::Hold);
        CHECK(std::abs(unweighted.expected_incremental_net - 5.0) < 1e-12);
        CHECK(unweighted.reason.find("PATH_") == std::string::npos);
    }

    // ---- continuation: disabled path conditioning is byte-identical ------
    {
        ContinuationInput p;
        p.immediate_exit_value = 100.0;
        p.asof_ms = 5000;
        p.quote_valid = true;
        p.exposure_feasible = true;
        p.incremental_outcomes = {{1000, 20.0, true}, {2000, -10.0, true}};
        const auto off = assess_continuation(p);
        p.path_conditioned = true;      // requested, but no path is available
        const auto unavailable = assess_continuation(p);
        CHECK(off.action == unavailable.action);
        CHECK(std::abs(off.expected_incremental_net - unavailable.expected_incremental_net) < 1e-12);
        CHECK(unavailable.reason.find("PATH_UNAVAILABLE_UNWEIGHTED") != std::string::npos);
    }

    // ---- continuation: malformed path input abstains ---------------------
    {
        ContinuationInput p;
        p.immediate_exit_value = 100.0;
        p.asof_ms = 5000;
        p.quote_valid = true;
        p.exposure_feasible = true;
        p.incremental_outcomes = {{1000, 20.0, true}, {2000, -10.0, true}};
        p.path_conditioned = true;
        p.current_path = seed(100.0, 1000);
        p.sample_paths = {p.current_path};   // one path for two outcomes
        const auto mismatch = assess_continuation(p);
        CHECK(mismatch.action == PositionAction::Unknown);
        CHECK(mismatch.reason == "PATH_SAMPLE_MISMATCH");

        // No sample carries a path: disclosed fallback, not a silent match.
        p.sample_paths = {PathState{}, PathState{}};
        const auto unmatched = assess_continuation(p);
        CHECK(unmatched.action == PositionAction::Hold);
        CHECK(unmatched.reason.find("PATH_UNMATCHED_UNWEIGHTED") != std::string::npos);

        // Ineligible samples are excluded before weighting, so a path vector of
        // the right length is still required but contributes no weight.
        p.incremental_outcomes = {{1000, -20.0, false}, {2000, -10.0, true}};
        p.sample_paths = {PathState{}, p.current_path};
        const auto one = assess_continuation(p);
        CHECK(one.action == PositionAction::Exit);
        CHECK(one.reason.find("PATH_WEIGHTED") != std::string::npos);
    }

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
