#include "contract_catalog.hpp"
#include <charconv>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace native_trading {
namespace {
std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> result;
    std::size_t begin = 0, end;
    while ((end = text.find('\t', begin)) != std::string::npos) {
        result.push_back(text.substr(begin, end - begin)); begin = end + 1;
    }
    result.push_back(text.substr(begin)); return result;
}
template<class T> bool number(const std::string& text, T& result) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result);
    return ec == std::errc{} && end == text.data() + text.size();
}
bool date_ok(const std::string& date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return false;
    for (std::size_t i = 0; i < date.size(); ++i)
        if (i != 4 && i != 7 && (date[i] < '0' || date[i] > '9')) return false;
    int y = 0, m = 0, d = 0;
    if (!number(date.substr(0, 4), y) || !number(date.substr(5, 2), m) || !number(date.substr(8, 2), d)) return false;
    return y >= 1970 && std::chrono::year_month_day{std::chrono::year{y}, std::chrono::month{unsigned(m)}, std::chrono::day{unsigned(d)}}.ok();
}
std::string india_date(std::uint64_t ms) {
    using namespace std::chrono;
    const auto day = floor<days>(sys_time<milliseconds>{milliseconds{static_cast<std::int64_t>(ms)}} + minutes{330});
    const year_month_day ymd{day};
    auto pad = [](unsigned n) { return (n < 10 ? "0" : "") + std::to_string(n); };
    return std::to_string(int(ymd.year())) + "-" + pad(unsigned(ymd.month())) + "-" + pad(unsigned(ymd.day()));
}
bool text_ok(const std::string& s) {
    return !s.empty() && s.size() <= 256 && s.front() != ' ' && s.back() != ' ' &&
        std::all_of(s.begin(), s.end(), [](unsigned char ch) { return ch >= 32 && ch <= 126; });
}
bool key_ok(const Contract& c) {
    const std::string prefix = c.underlying == "SENSEX" ? "BSE_FO|" : "NSE_FO|";
    return c.provider_key.starts_with(prefix) && c.provider_key.size() > prefix.size() &&
        std::all_of(c.provider_key.begin() + prefix.size(), c.provider_key.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
}
}
bool ContractCatalog::load_tsv(const std::string& path, std::uint64_t now_ms, std::string& error) {
    contracts_.clear(); loaded_today_.clear(); fresh_through_date_.clear(); error.clear();
    auto fail = [&](const std::string& reason) { error = reason; return false; };
    // Keep chrono conversion bounded, and never accept pre-epoch/overflowed clocks.
    constexpr std::uint64_t end_9999_ms = 253402280999999ULL;
    if (!now_ms || now_ms > end_9999_ms) return fail("invalid current timestamp");
    std::ifstream input(path);
    std::string line;
    if (!std::getline(input, line)) return fail("missing header");
    auto h = split(line);
    std::uint64_t asof = 0;
    if (h.size() != 3 || h[0] != "#native-contracts-v1" || h[2] != "upstox" || !number(h[1], asof) ||
        !asof || asof > now_ms || now_ms - asof > max_age_ms) return fail("invalid provider/asof or stale master");
    const auto today = india_date(now_ms);
    std::vector<Contract> parsed;
    std::set<std::string> keys;
    std::set<std::tuple<std::string, std::string, std::string, double, std::string>> identities;
    std::size_t bytes = line.size();
    while (std::getline(input, line)) {
        bytes += line.size() + 1;
        if (bytes > 32 * 1024 * 1024 || parsed.size() >= 100000 || line.size() > 4096) return fail("catalog capacity exceeded");
        auto f = split(line);
        if (f.size() != 9) return fail("invalid row width at line " + std::to_string(parsed.size() + 2));
        Contract c{f[0], f[1], f[2], f[3], f[4], 0, 0, 0, f[8], asof, h[2]};
        if (!text_ok(c.provider_key) || !text_ok(c.symbol) ||
            (c.underlying != "NIFTY" && c.underlying != "BANKNIFTY" && c.underlying != "SENSEX") || !key_ok(c)) return fail("invalid contract identity");
        if (!date_ok(c.expiry) || c.expiry < today) return fail("invalid or expired contract date");
        if (!number(f[5], c.strike) || !number(f[6], c.lot_size) || !number(f[7], c.tick_size) ||
            !std::isfinite(c.strike) || !std::isfinite(c.tick_size) || c.lot_size <= 0 || c.tick_size <= 0) return fail("invalid contract numeric metadata");
        const bool option = c.instrument_type == "OPTION" && (c.option_type == "CE" || c.option_type == "PE") && c.strike > 0;
        const bool future = c.instrument_type == "FUTURE" && c.option_type.empty() && c.strike == 0;
        if (!option && !future) return fail("invalid derivative type/right/strike");
        if (!keys.insert(c.provider_key).second || !identities.emplace(c.underlying, c.expiry, c.option_type, c.strike, c.instrument_type).second) return fail("duplicate key or contract identity");
        parsed.push_back(std::move(c));
    }
    if (input.bad() || parsed.empty()) return fail("empty or unreadable catalog");
    contracts_ = std::move(parsed); loaded_today_ = today;
    fresh_through_date_ = india_date(std::min(asof + max_age_ms, end_9999_ms));
    return true;
}
const Contract* ContractCatalog::find(const std::string& provider, const std::string& key) const noexcept {
    for (const auto& c : contracts_) if (c.provider == provider && c.provider_key == key) return &c;
    return nullptr;
}
std::vector<Contract> ContractCatalog::subscriptions(const std::string& provider,
    const std::map<std::string, double>& spots, const std::string& today, std::size_t max_instruments) const {
    std::vector<Contract> result;
    if (provider != "upstox" || !date_ok(today) || loaded_today_.empty() || today < loaded_today_ || today > fresh_through_date_ || !max_instruments) return result;
    for (const auto& c : contracts_) {
        auto spot = spots.find(c.underlying);
        if (c.provider != provider || c.expiry < today || spot == spots.end() || !std::isfinite(spot->second) || spot->second <= 0) continue;
        result.push_back(c);
    }
    // Relative strike distance compares different underlying scales fairly. Futures have
    // no strike, so use zero distance, with deterministic type/key tie breaks.
    auto rank = [&](const Contract& c) {
        const double distance = c.instrument_type == "FUTURE" ? 0.0 : std::abs(c.strike / spots.at(c.underlying) - 1.0);
        return std::tuple{c.expiry, distance, c.underlying, c.instrument_type, c.option_type, c.provider_key};
    };
    std::sort(result.begin(), result.end(), [&](const Contract& a, const Contract& b) { return rank(a) < rank(b); });
    // A global expiry sort can spend the ENTIRE feed capacity on one index's
    // earlier expiry. Interleave per-underlying ladders so discovery does not
    // silently collapse back to a single-underlying desk.
    std::map<std::string,std::vector<Contract>> ladders;
    for(auto& c:result)ladders[c.underlying].push_back(std::move(c));
    result.clear();
    for(std::size_t level=0;result.size()<max_instruments;++level) {
        bool added=false;
        for(const auto& [underlying,ladder]:ladders) {
            (void)underlying;
            if(level<ladder.size()){result.push_back(ladder[level]);added=true;}
            if(result.size()==max_instruments)break;
        }
        if(!added)break;
    }
    return result;
}
}
