#include "engine/option_observation.hpp"
#include <iostream>
#include <chrono>
#include <limits>
#include <stdexcept>
using namespace native_trading;
namespace {
int checks = 0;
void check(bool ok, const char* message) { ++checks; if (!ok) throw std::runtime_error(message); }
constexpr std::uint64_t now = 1793059200000ULL;
Contract contract() {
    return {"NSE_FO|50978", "NIFTY 27000 CE 29 DEC 26", "NIFTY", "2026-12-29", "CE",
            27000, 65, 0.05, "OPTION", now, "upstox"};
}
CanonicalOptionTick tick() {
    CanonicalOptionTick t;
    t.instrument_key = "NSE_FO|50978"; t.symbol = "untrusted tick display";
    t.ltp = 101; t.provenance = "UPSTOX_WS";
    t.timestamp_ms = now - 10; t.received_timestamp_ms = now;
    return t;
}
}
int main() {
    try {
        auto c = contract(); auto t = tick(); OptionObservation out; std::string reason;
        check(resolve_option_observation(t, &c, now, out, reason), "authoritative LTP resolves");
        check(reason.empty(), "success clears reason");
        check(out.contract_symbol.empty() && out.instrument_key == c.provider_key &&
              out.provider_trading_symbol == c.symbol && out.identity_status == "UNRESOLVED" &&
              out.provider == c.provider && out.underlying == c.underlying && out.expiry == c.expiry &&
              out.option_type == c.option_type && out.strike == c.strike && out.lot_size == c.lot_size &&
              out.catalog_asof_ms == now && out.source_ms == t.timestamp_ms &&
              out.received_ms == now && out.ltp == 101 && !out.book_available, "metadata and clocks preserved");
        auto rejects = [&](const CanonicalOptionTick& bad_tick, const Contract* bad_contract,
                           std::uint64_t clock = now) {
            out = {}; out.contract_symbol = "old quote"; out.provider_trading_symbol = "old native";
            out.identity_status = "RESOLVED"; out.book_available = true;
            reason.clear();
            check(!resolve_option_observation(bad_tick, bad_contract, clock, out, reason), "invalid input rejected");
            check(!reason.empty(), "failure explains rejection");
            check(out.contract_symbol.empty() && out.provider_trading_symbol.empty() &&
                  out.identity_status == "UNRESOLVED" && out.ltp == 0 && !out.book_available, "failure clears old output");
        };
        rejects(t, nullptr);
        auto bad_contract = [&](auto mutate) { auto x = c; mutate(x); rejects(t, &x); };
        auto bad_tick = [&](auto mutate) { auto x = t; mutate(x); rejects(x, &c); };
        bad_contract([](auto& x) { x.provider_key += "9"; });
        bad_contract([](auto& x) { x.provider = "fyers"; });
        bad_contract([](auto& x) { x.provider = "unknown"; });
        bad_contract([](auto& x) { x.instrument_type = "INDEX"; });
        bad_contract([](auto& x) { x.instrument_type = "FUTURE"; });
        bad_contract([](auto& x) { x.expiry = "2026-02-30"; });
        bad_contract([](auto& x) { x.expiry = "2026-10-26"; });
        bad_contract([](auto& x) { x.expiry = "2027-02-29"; });
        bad_contract([](auto& x) { x.expiry = "2026-2-03"; });
        bad_contract([](auto& x) { x.expiry = "0000-01-01"; });
        bad_contract([](auto& x) { x.option_type = "XX"; });
        bad_contract([](auto& x) { x.lot_size = 0; });
        bad_contract([](auto& x) { x.lot_size = -1; });
        bad_contract([](auto& x) { x.underlying.clear(); });
        bad_contract([](auto& x) { x.symbol.clear(); });
        bad_contract([](auto& x) { x.symbol = x.provider_key; });
        bad_contract([](auto& x) { x.symbol = "50979"; });
        bad_contract([](auto& x) { x.symbol = "NSE_FO|12345"; });
        bad_contract([](auto& x) { x.symbol = "NSE:NIFTY50-INDEX"; });
        bad_contract([](auto& x) { x.symbol = "NIFTY"; });
        bad_contract([](auto& x) { x.catalog_asof_ms = 0; });
        bad_contract([](auto& x) { x.catalog_asof_ms = now + 1; });
        bad_contract([](auto& x) { x.catalog_asof_ms = now - ContractCatalog::max_age_ms - 1; });
        for (double value : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity()}) {
            bad_contract([&](auto& x) { x.strike = value; });
            bad_tick([&](auto& x) { x.ltp = value; });
        }
        for (const auto& provenance : {"NSE_FEED", "NSE_SIMULATOR", "MODEL", "FYERS_WS", ""})
            bad_tick([&](auto& x) { x.provenance = provenance; });
        bad_tick([](auto& x) { x.is_real_data = false; });
        bad_tick([](auto& x) { x.timestamp_ms = 0; });
        bad_tick([](auto& x) { x.received_timestamp_ms = 0; });
        bad_tick([](auto& x) { x.timestamp_ms = now + 1; });
        bad_tick([](auto& x) { x.received_timestamp_ms = now + 1; });
        bad_tick([](auto& x) { x.received_timestamp_ms = x.timestamp_ms - 1; });
        bad_tick([](auto& x) { x.timestamp_ms = now - 10001; });
        rejects(t, &c, 0);
        rejects(t, &c, std::numeric_limits<std::uint64_t>::max());
        for (const auto& key : {"NSE_INDEX|Nifty 50", "BSE_INDEX|SENSEX", "NSE:NIFTY50-INDEX", "NIFTY"}) {
            auto x = c; auto y = t; x.provider_key = key; y.instrument_key = key;
            rejects(y, &x);
        }
        for (auto age : {0ULL, 10000ULL}) {
            auto x = t; x.timestamp_ms = now - age; x.received_timestamp_ms = x.timestamp_ms;
            check(resolve_option_observation(x, &c, now, out, reason), "source freshness boundary inclusive");
        }
        auto boundary = c; boundary.catalog_asof_ms = now - ContractCatalog::max_age_ms;
        check(resolve_option_observation(t, &boundary, now, out, reason), "catalog max age inclusive");
        boundary = c; boundary.expiry = "2028-02-29";
        check(resolve_option_observation(t, &boundary, now, out, reason), "Gregorian leap day accepted");
        // 18:30 UTC is midnight IST: same expiry allowed right up to local midnight.
        using namespace std::chrono;
        const auto midnight = duration_cast<milliseconds>((sys_days{year{2026}/10/28} - minutes{330}).time_since_epoch()).count();
        boundary = c; boundary.expiry = "2026-10-27";
        auto local = t; local.timestamp_ms = midnight - 1; local.received_timestamp_ms = midnight - 1;
        check(resolve_option_observation(local, &boundary, midnight - 1, out, reason), "expiry valid before IST midnight");
        local.timestamp_ms = midnight; local.received_timestamp_ms = midnight;
        rejects(local, &boundary, midnight);
        // Provider identity is not guessed from a symbol's display style.
        for (const auto& provider : {"upstox", "fyers"}) {
            auto x = c; auto y = t; x.provider = provider;
            x.symbol = provider == std::string("upstox") ? "NSE:NIFTY26DEC27000CE" : "NIFTY 27000 CE 29 DEC 26";
            y.provenance = provider == std::string("upstox") ? "UPSTOX_WS" : "FYERS_WS";
            check(resolve_option_observation(y, &x, now, out, reason), "authoritative style independent of provider");
            check(out.contract_symbol.empty() && out.identity_status == "UNRESOLVED" && out.provider_trading_symbol == x.symbol && out.instrument_key == "NSE_FO|50978", "never invent symbol from provider key");
        }
        auto fyers = c; auto ft = t; fyers.provider = "fyers";
        fyers.symbol = "NSE:NIFTY26DEC27000PE";
        fyers.provider_key = fyers.symbol; ft.instrument_key = fyers.provider_key;
        ft.provenance = "FYERS_WS"; fyers.option_type = "PE";
        check(resolve_option_observation(ft, &fyers, now, out, reason) && out.option_type == "PE", "FYERS key and PE preserved");
        check(out.contract_symbol == "26DEC27000PE" && out.identity_status == "RESOLVED" &&
              out.provider_trading_symbol == fyers.symbol && out.instrument_key == fyers.provider_key,
              "FYERS native symbol/token retained while exact suffix resolves");
        auto sensex = fyers; sensex.symbol = "BSE:SENSEX26O0171600CE";
        sensex.provider_key = sensex.symbol; sensex.underlying = "SENSEX"; sensex.option_type = "CE";
        sensex.strike = 71600; ft.instrument_key = sensex.provider_key;
        check(resolve_option_observation(ft, &sensex, now, out, reason) &&
              out.contract_symbol == "26O0171600CE" && out.expiry == c.expiry,
              "opaque weekly expiry suffix preserved; metadata expiry not inferred");
        check(fyers_option_suffix("BSE:SENSEX26O0171600CE", "BSE:", "SENSEX", "CE") == "26O0171600CE",
              "pure helper extracts exact anchor");
        check(fyers_option_suffix("NSE:BANKNIFTY26DEC27000PE", "NSE:", "BANKNIFTY", "PE") == "26DEC27000PE",
              "longer underlying exact anchor");
        for (const auto& symbol : {"", "SENSEX26O0171600CE", "MCX:SENSEX26O0171600CE",
             "NSE:SENSEX26O0171600CE", "BSE:XSENSEX26O0171600CE", "BSE:SENSEXOTHER26O0171600CE",
             "BSE:SENSEX", "BSE:SENSEX-INDEX", "BSE:SENSEX26O0171600PE", "BSE:SENSEXCE",
             "BSE:SENSEX26 O0171600CE", "BSE:SENSEX26O0171600CE-INDEX", "BSE:SENSEX26O0171600CECE"}) {
            check(fyers_option_suffix(symbol, "BSE:", "SENSEX", "CE").empty(), "malformed/wrong anchor not resolved");
        }
        check(fyers_option_suffix("BSE:SENSEX26O0171600CE", "BSE:", "", "CE").empty(), "empty underlying rejected");
        check(fyers_option_suffix("BSE:SENSEX26O0171600CE", "", "SENSEX", "CE").empty(), "empty prefix rejected");
        check(fyers_option_suffix("BSE:SENSEX26O0171600CE", "BSE:", "SENSEX", "XX").empty(), "invalid right rejected");
        check(fyers_option_suffix("NSE:BANKNIFTY26DEC27000PE", "NSE:", "NIFTY", "PE").empty(), "no word replacement");
        sensex.symbol = "NSE:SENSEX26O0171600CE";
        check(resolve_option_observation(ft, &sensex, now, out, reason) && out.contract_symbol.empty() &&
              out.identity_status == "UNRESOLVED", "wrong exchange prefix not resolved at resolver boundary");
        // Even FYERS-looking Upstox catalog symbols are not a vetted cross-provider mapping.
        auto unmapped = c; unmapped.symbol = "NSE:NIFTY26DEC27000CE";
        check(resolve_option_observation(t, &unmapped, now, out, reason) && out.contract_symbol.empty() &&
              out.identity_status == "UNRESOLVED" && out.provider_trading_symbol == unmapped.symbol,
              "Upstox never synthesizes FYERS suffix");
        // A resolved observation must not leak its suffix into the next unresolved one.
        ft.instrument_key = fyers.provider_key;
        check(resolve_option_observation(ft, &fyers, now, out, reason) && out.identity_status == "RESOLVED",
              "resolved state established");
        check(resolve_option_observation(t, &c, now, out, reason) && out.contract_symbol.empty() &&
              out.provider_trading_symbol == c.symbol && out.identity_status == "UNRESOLVED",
              "reused output clears prior resolved identity");
        for (const auto& anchor : {"", "nifty", "NIFTY ", "NIFTY:", "NIFTY|", "NIFTY-INDEX"})
            check(fyers_option_suffix("NSE:NIFTY26DEC27000CE", "NSE:", anchor, "CE").empty(), "invalid anchor cannot resolve");
        for (const auto& prefix : {"", "NSE", "nse:", "NFO:", "NSE::", " NSE:"})
            check(fyers_option_suffix("NSE:NIFTY26DEC27000CE", prefix, "NIFTY", "CE").empty(), "prefix must be exact");
        auto book = t; book.bid_price = 100; book.ask_price = 102; book.bid_qty = 10; book.ask_qty = 20;
        check(resolve_option_observation(book, &c, now, out, reason) && out.book_available &&
              out.bid == 100 && out.ask == 102 && out.bid_qty == 10 && out.ask_qty == 20,
              "valid two-sided book preserved");
        auto invalid_book = [&](auto mutate) {
            auto x = book; mutate(x);
            check(resolve_option_observation(x, &c, now, out, reason), "invalid book retains LTP observation");
            check(!out.book_available && out.ltp == 101 && out.bid == 0 && out.ask == 0 &&
                  out.bid_qty == 0 && out.ask_qty == 0, "unavailable book cleared for NULL binding");
        };
        for (double value : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity()}) {
            invalid_book([&](auto& x) { x.bid_price = value; });
            invalid_book([&](auto& x) { x.ask_price = value; });
        }
        for (int value : {0, -1}) {
            invalid_book([&](auto& x) { x.bid_qty = value; });
            invalid_book([&](auto& x) { x.ask_qty = value; });
        }
        invalid_book([](auto& x) { x.bid_price = x.ask_price + 1; });
        book.ask_price = book.bid_price;
        check(resolve_option_observation(book, &c, now, out, reason) && out.book_available, "locked book accepted");
        auto delayed = t; delayed.received_timestamp_ms = now - 5;
        reason = "previous error";
        check(resolve_option_observation(delayed, &c, now, out, reason) && reason.empty() &&
              out.validated_asof_ms == now && out.received_ms == now - 5 && out.source_ms == now - 10,
              "validation asof distinct from source and receipt clocks");
        std::cout << checks << " assertions passed\n";
    } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
