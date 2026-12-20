#include "option_observation.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>

namespace native_trading {
namespace {
bool positive(double value) { return std::isfinite(value) && value > 0; }
bool text_ok(const std::string& value) {
    return !value.empty() && value.front() != ' ' && value.back() != ' ' &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}
std::string normalized(std::string_view value) {
    std::string result;
    for (unsigned char c : value) {
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) result += char(c);
    }
    return result;
}
bool index_shaped(const std::string& value, const std::string& underlying) {
    std::string upper = value;
    for (auto& c : upper) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (upper.find("INDEX") != std::string::npos) return true;
    auto name = normalized(value);
    if (name == normalized(underlying)) return true;
    if (upper.starts_with("NSE:") || upper.starts_with("BSE:")) name = normalized(value.substr(4));
    return name == "NIFTY" || name == "NIFTY50" || name == "BANKNIFTY" ||
        name == "NIFTYBANK" || name == "SENSEX" || name == "BSESENSEX";
}
bool authoritative_symbol(const std::string& symbol) {
    // A numeric broker token (possibly exchange-qualified) is not a trading symbol.
    if (symbol.find('|') != std::string::npos) return false;
    const auto start = symbol.find_last_of(':');
    const auto name = std::string_view(symbol).substr(start == std::string::npos ? 0 : start + 1);
    return std::any_of(name.begin(), name.end(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    });
}
bool expiry_valid(const std::string& expiry, std::uint64_t asof) {
    using namespace std::chrono;
    if (expiry.size() != 10 || expiry[4] != '-' || expiry[7] != '-') return false;
    for (std::size_t i = 0; i < expiry.size(); ++i)
        if (i != 4 && i != 7 && (expiry[i] < '0' || expiry[i] > '9')) return false;
    auto number = [&](std::size_t start, std::size_t length) {
        int result = 0;
        for (auto i = start; i < start + length; ++i) result = result * 10 + expiry[i] - '0';
        return result;
    };
    const int y = number(0, 4);
    const year_month_day date{year{y}, month{unsigned(number(5, 2))}, day{unsigned(number(8, 2))}};
    const auto today = floor<days>(sys_time<milliseconds>{milliseconds{static_cast<std::int64_t>(asof)}} + minutes{330});
    return y >= 1970 && date.ok() && sys_days{date} >= today;
}
}
std::string fyers_option_suffix(std::string_view symbol, std::string_view exchange_prefix,
                                std::string_view underlying, std::string_view option_type) {
    if ((exchange_prefix != "NSE:" && exchange_prefix != "BSE:") || underlying.empty() ||
        (option_type != "CE" && option_type != "PE")) return {};
    // Underlying is validated catalog metadata; require an exact nonempty anchor.
    if (!std::all_of(underlying.begin(), underlying.end(), [](unsigned char ch) {
            return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        })) return {};
    if (!symbol.starts_with(exchange_prefix)) return {};
    symbol.remove_prefix(exchange_prefix.size());
    if (!symbol.starts_with(underlying)) return {};
    symbol.remove_prefix(underlying.size());
    if (symbol.size() <= option_type.size() || !symbol.ends_with(option_type) ||
        symbol.front() < '0' || symbol.front() > '9') return {};
    const auto body = symbol.substr(0, symbol.size() - option_type.size());
    if (!std::all_of(body.begin(), body.end(), [](unsigned char ch) {
            return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        }) || body.back() < '0' || body.back() > '9') return {};
    return std::string(symbol);
}
bool resolve_option_observation(const CanonicalOptionTick& tick, const Contract* contract,
                                std::uint64_t asof_ms, OptionObservation& out, std::string& reason) {
    out = {}; reason.clear();
    auto fail = [&](const char* message) { reason = message; return false; };
    // Same IST representable date bound as ContractCatalog; avoids integer/chrono overflow.
    if (!asof_ms || asof_ms > 253402280999999ULL) return fail("invalid validation clock");
    if (!contract) return fail("unresolved contract");
    const auto& c = *contract;
    if (!text_ok(c.provider_key) || tick.instrument_key != c.provider_key)
        return fail("provider key mismatch or missing");
    if (!((c.provider == "upstox" && tick.provenance == "UPSTOX_WS") ||
          (c.provider == "fyers" && tick.provenance == "FYERS_WS")))
        return fail("provider/provenance mismatch");
    if (!tick.is_real_data) return fail("synthetic tick");
    if (c.instrument_type != "OPTION") return fail("not an option contract");
    if (!text_ok(c.underlying) || !text_ok(c.symbol) || (c.provider == "upstox" && c.symbol == c.provider_key) ||
        !authoritative_symbol(c.symbol) || index_shaped(c.symbol, c.underlying) ||
        index_shaped(c.provider_key, c.underlying)) return fail("invalid authoritative option identity");
    if (!expiry_valid(c.expiry, asof_ms)) return fail("invalid or expired expiry in IST");
    if ((c.option_type != "CE" && c.option_type != "PE") || !positive(c.strike) || c.lot_size <= 0)
        return fail("invalid option metadata");
    if (!c.catalog_asof_ms || c.catalog_asof_ms > asof_ms ||
        asof_ms - c.catalog_asof_ms > ContractCatalog::max_age_ms) return fail("stale or invalid catalog clock");
    if (!positive(tick.ltp)) return fail("invalid LTP");
    if (!tick.timestamp_ms || !tick.received_timestamp_ms || tick.timestamp_ms > asof_ms ||
        tick.received_timestamp_ms > asof_ms || tick.timestamp_ms > tick.received_timestamp_ms)
        return fail("invalid source/received clocks");
    if (asof_ms - tick.timestamp_ms > 10000) return fail("stale source quote");
    out.provider = c.provider; out.instrument_key = c.provider_key;
    out.provider_trading_symbol = c.symbol; out.underlying = c.underlying;
    if (c.provider == "fyers") {
        // Catalog-supported underlyings have verified exchanges; do not trust a
        // prefix merely because it occurred in the provider's display symbol.
        const std::string_view prefix = c.underlying == "SENSEX" ? "BSE:" :
            (c.underlying == "NIFTY" || c.underlying == "BANKNIFTY") ? "NSE:" : "";
        out.contract_symbol = fyers_option_suffix(c.symbol, prefix, c.underlying, c.option_type);
    }
    out.identity_status = out.contract_symbol.empty() ? "UNRESOLVED" : "RESOLVED";
    out.expiry = c.expiry; out.option_type = c.option_type;
    out.strike = c.strike; out.lot_size = c.lot_size; out.catalog_asof_ms = c.catalog_asof_ms;
    out.source_ms = tick.timestamp_ms; out.received_ms = tick.received_timestamp_ms;
    out.validated_asof_ms = asof_ms;
    out.ltp = tick.ltp;
    out.book_available = positive(tick.bid_price) && positive(tick.ask_price) &&
        tick.bid_price <= tick.ask_price && tick.bid_qty > 0 && tick.ask_qty > 0;
    if (out.book_available) {
        out.bid = tick.bid_price; out.ask = tick.ask_price;
        out.bid_qty = tick.bid_qty; out.ask_qty = tick.ask_qty;
    }
    return true;
}
} // namespace native_trading
