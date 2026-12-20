// Offline, synthetic-fixture tests for the pure cash-settled expiry reconciliation core.
// They assert correctness of the assessment arithmetic and rejection reasons only.
// No statement here is evidence of profitability, live behaviour or data availability.
#include "engine/paper_settlement.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

static int checks = 0, failures = 0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::cerr<<"FAIL "<<__LINE__<<": " #x "\n";}}while(0)

using namespace native_trading;

// 2026-10-27 15:30:00 IST == 2026-10-27T10:00:00Z, computed outside this code.
static constexpr uint64_t CLOSE_2026_10_27 = 1793095200000ULL;
static constexpr uint64_t CLOSE_2026_11_24 = 1795514400000ULL;

static PaperPosition fixture_position() {
    PaperPosition p;
    p.id = "paper-fixture-1";
    p.instrument = "NIFTY (NSE_FO|fixture)";
    p.underlying = "NIFTY";
    p.provider = "NSE";
    p.provider_key = "NSE_FO|fixture";
    p.expiry = "2026-10-27";
    p.option_type = "CE";
    p.strike = 25000.0;
    p.lot_size = 75;
    p.quantity = 75;
    p.entry_price = 100.0;
    p.entry_cost = 37.5;
    p.entry_ms = CLOSE_2026_10_27 - 7200000ULL;
    p.exit_reserve = 20.0;
    return p;
}

static SettlementObservation fixture_observation() {
    SettlementObservation o;
    o.provider = "NSE";
    o.underlying = "NIFTY";
    o.expiry = "2026-10-27";
    o.settlement_price = 25100.0;
    o.source_ms = CLOSE_2026_10_27 + 300000ULL;
    o.available_ms = o.source_ms + 60000ULL;
    o.source_url = "https://example.invalid/fixture/official-settlement";
    o.source_digest = "fixture-digest-0000000000000000";
    o.final = true;
    o.provenance_verified = true;
    return o;
}

static SettlementCosts fixture_costs() {
    SettlementCosts c;
    c.known = true;
    c.exit_cost = 25.5; // modeled total exit/exercise charge, synthetic fixture
    c.model_version = "fixture-cost-model-v1";
    return c;
}

static SettlementAssessment assess(const PaperPosition& p, const SettlementObservation& o,
                                   const SettlementCosts& c) {
    return assess_expiry_settlement(p, o, c, o.available_ms + 1000ULL);
}

int main() {
    // ---- deadline helper -------------------------------------------------
    uint64_t deadline = 0;
    CHECK(expiry_close_deadline_ms("2026-10-27", deadline));
    CHECK(deadline == CLOSE_2026_10_27);
    CHECK(expiry_close_deadline_ms("2026-11-24", deadline));
    CHECK(deadline == CLOSE_2026_11_24);
    CHECK(!expiry_close_deadline_ms("2026-02-30", deadline));
    CHECK(!expiry_close_deadline_ms("27-10-2026", deadline));
    CHECK(!expiry_close_deadline_ms("", deadline));

    // ---- CE in the money, ready path ------------------------------------
    SettlementAssessment a = assess(fixture_position(), fixture_observation(), fixture_costs());
    CHECK(a.ready);
    CHECK(a.reason == "SETTLEMENT_READY");
    CHECK(a.payoff == 100.0);
    CHECK(a.gross == 0.0);                 // 75 * (100 - 100)
    CHECK(a.charges == 63.0);              // 37.5 entry + 25.5 exit
    CHECK(a.net == -63.0);
    CHECK(a.released_commitment == 7557.5); // 100*75 + 37.5 + 20, released once
    CHECK(a.observation_provider == "NSE");
    CHECK(a.observation_underlying == "NIFTY");
    CHECK(a.observation_expiry == "2026-10-27");
    CHECK(a.observation_settlement_price == 25100.0);
    CHECK(a.observation_source_ms == CLOSE_2026_10_27 + 300000ULL);
    CHECK(a.observation_available_ms == CLOSE_2026_10_27 + 360000ULL);
    CHECK(a.observation_source_url == "https://example.invalid/fixture/official-settlement");
    CHECK(a.observation_source_digest == "fixture-digest-0000000000000000");
    CHECK(a.observation_final);
    CHECK(a.observation_provenance_verified);

    // ---- PE in the money -------------------------------------------------
    {
        PaperPosition p = fixture_position();
        p.option_type = "PE";
        p.strike = 25000.0;
        SettlementObservation o = fixture_observation();
        o.settlement_price = 24500.0;
        a = assess(p, o, fixture_costs());
        CHECK(a.ready);
        CHECK(a.payoff == 500.0);
        CHECK(a.gross == 30000.0); // 75 * (500 - 100)
        CHECK(a.net == 29937.0);
        CHECK(a.released_commitment == 7557.5);
    }

    // ---- worthless long option legitimately settles at zero payoff ------
    {
        SettlementObservation o = fixture_observation();
        o.settlement_price = 24000.0;
        a = assess(fixture_position(), o, fixture_costs());
        CHECK(a.ready);
        CHECK(a.payoff == 0.0);
        CHECK(a.gross == -7500.0);
        CHECK(a.net == -7563.0);
        CHECK(a.released_commitment == 7557.5);
    }
    {
        PaperPosition p = fixture_position();
        p.option_type = "PE";
        SettlementObservation o = fixture_observation();
        o.settlement_price = 25500.0;
        a = assess(p, o, fixture_costs());
        CHECK(a.ready);
        CHECK(a.payoff == 0.0);
        CHECK(a.net == -7563.0);
    }
    {
        // At the money on either right settles at zero intrinsic value.
        SettlementObservation o = fixture_observation();
        o.settlement_price = 25000.0;
        a = assess(fixture_position(), o, fixture_costs());
        CHECK(a.ready && a.payoff == 0.0);
        PaperPosition p = fixture_position();
        p.option_type = "PE";
        a = assess(p, o, fixture_costs());
        CHECK(a.ready && a.payoff == 0.0);
    }
    {
        // An official settlement price of exactly zero is not replaced by a last trade.
        SettlementObservation o = fixture_observation();
        o.settlement_price = 0.0;
        a = assess(fixture_position(), o, fixture_costs());
        CHECK(a.ready);
        CHECK(a.payoff == 0.0);
        CHECK(a.gross == -7500.0);
        CHECK(a.net == -7563.0);
    }

    // ---- costs must be explicit and known --------------------------------
    {
        SettlementCosts c = fixture_costs();
        c.known = false;
        a = assess(fixture_position(), fixture_observation(), c);
        CHECK(!a.ready);
        CHECK(a.reason == "SETTLEMENT_COSTS_UNKNOWN");
        CHECK(a.net == 0.0);
        CHECK(a.charges == 0.0);
        CHECK(a.released_commitment == 0.0);
        CHECK(a.observation_settlement_price == 25100.0); // audit metadata retained
    }
    {
        SettlementCosts c = fixture_costs();
        c.exit_cost = -0.01;
        CHECK(assess(fixture_position(), fixture_observation(), c).reason == "SETTLEMENT_COSTS_INVALID");
        c.exit_cost = std::numeric_limits<double>::quiet_NaN();
        CHECK(assess(fixture_position(), fixture_observation(), c).reason == "SETTLEMENT_COSTS_INVALID");
        c.exit_cost = std::numeric_limits<double>::infinity();
        CHECK(assess(fixture_position(), fixture_observation(), c).reason == "SETTLEMENT_COSTS_INVALID");
        c = fixture_costs();
        c.model_version.clear();
        CHECK(assess(fixture_position(), fixture_observation(), c).reason == "SETTLEMENT_COSTS_INVALID");
    }

    {
        // An explicit modelled zero exit charge is a known cost, not an unknown one.
        SettlementCosts c = fixture_costs();
        c.exit_cost = 0.0;
        a = assess(fixture_position(), fixture_observation(), c);
        CHECK(a.ready);
        CHECK(a.charges == 37.5);
        CHECK(a.net == -37.5);
        CHECK(a.released_commitment == 7557.5);
    }

    // ---- official-final and provenance presence -------------------------
    {
        SettlementObservation o = fixture_observation();
        o.final = false;
        a = assess(fixture_position(), o, fixture_costs());
        CHECK(a.reason == "SETTLEMENT_NOT_FINAL");
        CHECK(!a.ready && a.net == 0.0);
        o = fixture_observation();
        o.provenance_verified = false;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_PROVENANCE_UNVERIFIED");
        o = fixture_observation();
        o.source_url.clear();
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_PROVENANCE_UNVERIFIED");
        o = fixture_observation();
        o.source_digest.clear();
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_PROVENANCE_UNVERIFIED");
    }

    // ---- contract identity ----------------------------------------------
    {
        SettlementObservation o = fixture_observation();
        o.provider = "BSE";
        a = assess(fixture_position(), o, fixture_costs());
        CHECK(a.reason == "SETTLEMENT_PROVIDER_MISMATCH");
        // A mismatched observation must not leak into the audit metadata.
        CHECK(a.observation_settlement_price == 0.0);
        CHECK(a.observation_source_ms == 0);
        o = fixture_observation();
        o.underlying = "BANKNIFTY";
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_UNDERLYING_MISMATCH");
        o = fixture_observation();
        o.expiry = "2026-10-28";
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_EXPIRY_MISMATCH");
        o = fixture_observation();
        o.expiry = "2026-02-30";
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_EXPIRY_MISMATCH");
        PaperPosition p = fixture_position();
        p.provider.clear();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
    }

    // ---- position metadata ----------------------------------------------
    {
        PaperPosition p = fixture_position();
        p.underlying.clear();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.option_type = "ce";
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.option_type = "FUT";
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.strike = 0.0;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.strike = std::numeric_limits<double>::quiet_NaN();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.entry_price = 0.0;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.entry_price = std::numeric_limits<double>::quiet_NaN();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.entry_cost = -1.0;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.entry_cost = std::numeric_limits<double>::quiet_NaN();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.exit_reserve = -0.01;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.exit_reserve = std::numeric_limits<double>::infinity();
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.expiry = "2026-02-30";
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_EXPIRY_INVALID");
        p = fixture_position();
        p.expiry = "2026-2-27";
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_EXPIRY_INVALID");
    }

    // ---- whole lots only -------------------------------------------------
    {
        PaperPosition p = fixture_position();
        p.quantity = 76;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_LOT_INVALID");
        p = fixture_position();
        p.quantity = 0;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
        p = fixture_position();
        p.lot_size = 0;
        CHECK(assess(p, fixture_observation(), fixture_costs()).reason == "SETTLEMENT_POSITION_INVALID");
    }

    // ---- observation scalars --------------------------------------------
    {
        SettlementObservation o = fixture_observation();
        o.settlement_price = -0.01;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
        o = fixture_observation();
        o.settlement_price = std::numeric_limits<double>::quiet_NaN();
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
        o = fixture_observation();
        o.settlement_price = std::numeric_limits<double>::infinity();
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
        o = fixture_observation();
        o.settlement_price = -1.0; // absent default
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
        o = fixture_observation();
        o.source_ms = 0;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
        o = fixture_observation();
        o.available_ms = 0;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_OBSERVATION_INVALID");
    }

    // ---- source/availability/asof ordering ------------------------------
    {
        SettlementObservation o = fixture_observation();
        o.available_ms = o.source_ms - 1;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_TIMESTAMP_INVALID");
        o = fixture_observation();
        SettlementAssessment b = assess_expiry_settlement(fixture_position(), o, fixture_costs(),
                                                         o.available_ms - 1);
        CHECK(b.reason == "SETTLEMENT_TIMESTAMP_INVALID");
        CHECK(!b.ready);
    }

    // ---- exchange expiry-close boundary ---------------------------------
    {
        // One millisecond before the 15:30 IST expiry close is premature.
        SettlementObservation o = fixture_observation();
        o.source_ms = CLOSE_2026_10_27 - 1;
        o.available_ms = o.source_ms;
        SettlementAssessment b = assess_expiry_settlement(fixture_position(), o, fixture_costs(),
                                                         CLOSE_2026_10_27 - 1);
        CHECK(b.reason == "SETTLEMENT_NOT_DUE");
        CHECK(!b.ready);
        // An observation available before the close cannot settle the contract.
        o = fixture_observation();
        o.available_ms = CLOSE_2026_10_27 - 1;
        o.source_ms = o.available_ms - 1000;
        b = assess_expiry_settlement(fixture_position(), o, fixture_costs(), CLOSE_2026_10_27 + 1000);
        CHECK(b.reason == "SETTLEMENT_NOT_DUE");
        // A source timestamp stamped before the close is inconsistent.
        o = fixture_observation();
        o.source_ms = CLOSE_2026_10_27 - 1;
        b = assess_expiry_settlement(fixture_position(), o, fixture_costs(), o.available_ms + 1000);
        CHECK(b.reason == "SETTLEMENT_NOT_DUE");
        // The boundary instant itself is no longer premature.
        o = fixture_observation();
        o.source_ms = CLOSE_2026_10_27;
        o.available_ms = CLOSE_2026_10_27;
        b = assess_expiry_settlement(fixture_position(), o, fixture_costs(), CLOSE_2026_10_27);
        CHECK(b.ready);
        CHECK(b.reason == "SETTLEMENT_READY");
        // A future expiry cannot be settled at an earlier deadline.
        PaperPosition p = fixture_position();
        p.expiry = "2026-11-24";
        o = fixture_observation();
        o.expiry = "2026-11-24";
        b = assess_expiry_settlement(p, o, fixture_costs(), CLOSE_2026_10_27 + 86400000ULL);
        CHECK(b.reason == "SETTLEMENT_NOT_DUE");
        CHECK(!b.ready);
    }

    // ---- arithmetic overflow is rejected, not saturated ------------------
    {
        SettlementObservation o = fixture_observation();
        o.settlement_price = 1e308;
        CHECK(assess(fixture_position(), o, fixture_costs()).reason == "SETTLEMENT_ARITHMETIC_INVALID");
        PaperPosition p = fixture_position();
        p.entry_cost = 1e308;
        SettlementCosts c = fixture_costs();
        c.exit_cost = 1e308;
        CHECK(assess(p, fixture_observation(), c).reason == "SETTLEMENT_ARITHMETIC_INVALID");
    }

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
