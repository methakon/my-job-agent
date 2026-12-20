#include "engine/paper_settlement.hpp"
#include "engine/market_calendar.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <utility>

namespace native_trading {
namespace {

bool parse_expiry(const std::string& expiry, std::chrono::year_month_day& out) {
    if (expiry.size() != 10 || expiry[4] != '-' || expiry[7] != '-') return false;
    for (size_t i = 0; i < expiry.size(); ++i) {
        if (i != 4 && i != 7 && !std::isdigit(static_cast<unsigned char>(expiry[i]))) return false;
    }
    const int year = std::stoi(expiry.substr(0, 4));
    const unsigned month = static_cast<unsigned>(std::stoi(expiry.substr(5, 2)));
    const unsigned day = static_cast<unsigned>(std::stoi(expiry.substr(8, 2)));
    if (year < 1970) return false;
    const std::chrono::year_month_day ymd{std::chrono::year{year},
                                          std::chrono::month{month},
                                          std::chrono::day{day}};
    if (!ymd.ok()) return false;
    out = ymd;
    return true;
}

bool finite_nonnegative(double value) {
    return std::isfinite(value) && value >= 0.0;
}

SettlementAssessment fail(SettlementAssessment out, const char* reason) {
    out.ready = false;
    out.reason = reason;
    out.payoff = 0.0;
    out.gross = 0.0;
    out.charges = 0.0;
    out.net = 0.0;
    out.released_commitment = 0.0;
    return out;
}

} // namespace

bool expiry_close_deadline_ms(const std::string& expiry, uint64_t& deadline_ms_out) {
    std::chrono::year_month_day ymd;
    if (!parse_expiry(expiry, ymd)) return false;
    const auto day_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::sys_days{ymd}.time_since_epoch()).count();
    // 15:30 IST on the expiry date. The calendar constant is the session close, not a stop.
    const int64_t close_ms = day_ms +
        static_cast<int64_t>(hermes::MarketCalendar::MARKET_CLOSE_MIN) * 60'000LL -
        static_cast<int64_t>(hermes::MarketCalendar::IST_OFFSET_MS);
    if (close_ms < 0) return false;
    deadline_ms_out = static_cast<uint64_t>(close_ms);
    return true;
}

SettlementAssessment assess_expiry_settlement(const PaperPosition& position,
                                              const SettlementObservation& observation,
                                              const SettlementCosts& costs,
                                              uint64_t asof_ms) {
    SettlementAssessment out;

    // ---- position contract metadata ------------------------------------
    if (position.underlying.empty() || position.provider.empty() ||
        (position.option_type != "CE" && position.option_type != "PE") ||
        !std::isfinite(position.strike) || position.strike <= 0.0 ||
        !std::isfinite(position.entry_price) || position.entry_price <= 0.0 ||
        !finite_nonnegative(position.entry_cost) ||
        !finite_nonnegative(position.exit_reserve) ||
        position.lot_size <= 0 || position.quantity <= 0) {
        return fail(std::move(out), "SETTLEMENT_POSITION_INVALID");
    }
    std::chrono::year_month_day position_expiry;
    if (!parse_expiry(position.expiry, position_expiry)) {
        return fail(std::move(out), "SETTLEMENT_EXPIRY_INVALID");
    }
    if (position.quantity % position.lot_size != 0) {
        return fail(std::move(out), "SETTLEMENT_LOT_INVALID");
    }

    // ---- observation identity -------------------------------------------
    if (observation.provider != position.provider) {
        return fail(std::move(out), "SETTLEMENT_PROVIDER_MISMATCH");
    }
    if (observation.underlying != position.underlying) {
        return fail(std::move(out), "SETTLEMENT_UNDERLYING_MISMATCH");
    }
    if (observation.expiry != position.expiry) {
        return fail(std::move(out), "SETTLEMENT_EXPIRY_MISMATCH");
    }

    // ---- observation scalars and timestamp ordering ----------------------
    if (!finite_nonnegative(observation.settlement_price) ||
        observation.source_ms == 0 || observation.available_ms == 0) {
        return fail(std::move(out), "SETTLEMENT_OBSERVATION_INVALID");
    }
    if (observation.available_ms < observation.source_ms || asof_ms < observation.available_ms) {
        return fail(std::move(out), "SETTLEMENT_TIMESTAMP_INVALID");
    }

    out.observation_provider = observation.provider;
    out.observation_underlying = observation.underlying;
    out.observation_expiry = observation.expiry;
    out.observation_settlement_price = observation.settlement_price;
    out.observation_source_ms = observation.source_ms;
    out.observation_available_ms = observation.available_ms;
    out.observation_source_url = observation.source_url;
    out.observation_source_digest = observation.source_digest;
    out.observation_final = observation.final;
    out.observation_provenance_verified = observation.provenance_verified;

    // ---- exchange expiry-close boundary ----------------------------------
    uint64_t deadline_ms = 0;
    if (!expiry_close_deadline_ms(position.expiry, deadline_ms)) {
        return fail(std::move(out), "SETTLEMENT_EXPIRY_INVALID");
    }
    if (observation.source_ms < deadline_ms || observation.available_ms < deadline_ms ||
        asof_ms < deadline_ms) {
        return fail(std::move(out), "SETTLEMENT_NOT_DUE");
    }

    // ---- official final observation and provenance presence --------------
    if (!observation.final) {
        return fail(std::move(out), "SETTLEMENT_NOT_FINAL");
    }
    if (!observation.provenance_verified || observation.source_url.empty() ||
        observation.source_digest.empty()) {
        return fail(std::move(out), "SETTLEMENT_PROVENANCE_UNVERIFIED");
    }

    // ---- explicit modelled costs, never invented ------------------------
    if (!costs.known) {
        return fail(std::move(out), "SETTLEMENT_COSTS_UNKNOWN");
    }
    if (!finite_nonnegative(costs.exit_cost) || costs.model_version.empty()) {
        return fail(std::move(out), "SETTLEMENT_COSTS_INVALID");
    }

    // ---- cash-settled long-option outcome -------------------------------
    const double payoff = position.option_type == "CE"
        ? std::max(observation.settlement_price - position.strike, 0.0)
        : std::max(position.strike - observation.settlement_price, 0.0);
    const double gross = static_cast<double>(position.quantity) * (payoff - position.entry_price);
    const double charges = position.entry_cost + costs.exit_cost;
    const double net = gross - charges;
    const double released_commitment = position.entry_price * static_cast<double>(position.quantity) +
                                       position.entry_cost + position.exit_reserve;
    if (!std::isfinite(payoff) || !std::isfinite(gross) || !std::isfinite(charges) ||
        !std::isfinite(net) || !std::isfinite(released_commitment)) {
        return fail(std::move(out), "SETTLEMENT_ARITHMETIC_INVALID");
    }

    out.ready = true;
    out.reason = "SETTLEMENT_READY";
    out.payoff = payoff;
    out.gross = gross;
    out.charges = charges;
    out.net = net;
    out.released_commitment = released_commitment;
    return out;
}

} // namespace native_trading
