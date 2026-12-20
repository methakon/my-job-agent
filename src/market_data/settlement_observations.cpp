#include "market_data/settlement_observations.hpp"

#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

namespace native_trading {
namespace {

constexpr const char* kVersion = "#native-settlements-v1";
constexpr std::uint64_t kEnd9999Ms = 253402300799999ULL;

bool digits_of(const std::string& s, std::size_t from, std::size_t count) {
    if (s.size() < from + count) return false;
    for (std::size_t i = from; i < from + count; ++i)
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    return true;
}

bool iso_date(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    if (!digits_of(s, 0, 4) || !digits_of(s, 5, 2) || !digits_of(s, 8, 2)) return false;
    const int month = std::stoi(s.substr(5, 2));
    const int day = std::stoi(s.substr(8, 2));
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

bool hex_digest(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// Only the two exchange hosts this importer is allowed to read. A vendor or an
// arbitrary URL cannot be presented as an official settlement source.
bool official_url(const std::string& url) {
    const std::string https = "https://";
    if (url.compare(0, https.size(), https) != 0) return false;
    const auto host_end = url.find('/', https.size());
    const std::string host = url.substr(https.size(), host_end == std::string::npos
        ? std::string::npos : host_end - https.size());
    return host == "nsearchives.nseindia.com" || host == "www.bseindia.com" ||
           host == "bseindia.com";
}

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (true) {
        const auto tab = line.find('\t', start);
        out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) break;
        start = tab + 1;
    }
    return out;
}

bool number(const std::string& text, double& out) {
    if (text.empty()) return false;
    std::size_t used = 0;
    try { out = std::stod(text, &used); } catch (...) { return false; }
    return used == text.size() && std::isfinite(out);
}

bool integer(const std::string& text, std::uint64_t& out) {
    if (text.empty() || text.size() > 20) return false;
    for (unsigned char c : text) if (!std::isdigit(c)) return false;
    try { out = std::stoull(text); } catch (...) { return false; }
    return out > 0 && out <= kEnd9999Ms;
}

} // namespace

bool SettlementObservations::load_tsv(const std::string& path, std::uint64_t now_ms,
                                     std::string& error) {
    rows_.clear();
    generated_ms_ = 0;
    if (!now_ms || now_ms > kEnd9999Ms) { error = "invalid current time"; return false; }
    std::ifstream input(path, std::ios::binary);
    if (!input) { error = "settlement file unavailable"; return false; }

    std::string header;
    if (!std::getline(input, header)) { error = "empty settlement file"; return false; }
    if (!header.empty() && header.back() == '\r') header.pop_back();
    const auto head = split(header);
    if (head.size() != 4 || head[0] != kVersion) { error = "unsupported settlement version"; return false; }
    std::uint64_t generated = 0;
    if (!integer(head[1], generated)) { error = "invalid generation time"; return false; }
    if (generated > now_ms) { error = "settlement file dated in the future"; return false; }
    if (now_ms - generated > max_age_ms) { error = "settlement file stale"; return false; }
    // head[2] is the bhavcopy digest this file was derived from; "-" means the
    // importer could not record one, which keeps every row non-final.
    const std::string stated_digest = head[2] == "-" ? std::string() : head[2];
    if (!stated_digest.empty() && !hex_digest(stated_digest)) {
        error = "invalid settlement file digest";
        return false;
    }

    std::map<std::tuple<std::string, std::string, std::string>, SettlementObservation> unique;
    std::string line;
    std::size_t line_number = 1;
    while (std::getline(input, line)) {
        ++line_number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const auto f = split(line);
        if (f.size() != 8) { error = "malformed settlement row " + std::to_string(line_number); return false; }
        SettlementObservation o;
        o.provider = f[0];
        o.underlying = f[1];
        o.expiry = f[2];
        if (o.provider != "nse" && o.provider != "bse") { error = "unsupported settlement provider"; return false; }
        if (o.underlying.empty() || o.underlying.size() > 32) { error = "invalid underlying"; return false; }
        for (unsigned char c : o.underlying)
            if (!std::isalnum(c) && c != '_' && c != '-') { error = "invalid underlying"; return false; }
        if (!iso_date(o.expiry)) { error = "invalid settlement expiry"; return false; }
        if (!number(f[3], o.settlement_price) || o.settlement_price < 0.0) {
            error = "invalid settlement price"; return false;
        }
        if (!integer(f[4], o.source_ms) || !integer(f[5], o.available_ms)) {
            error = "invalid settlement timestamps"; return false;
        }
        if (o.available_ms < o.source_ms) { error = "settlement available before source"; return false; }
        if (!official_url(f[6])) { error = "settlement source is not an official exchange URL"; return false; }
        o.source_url = f[6];
        o.source_digest = f[7];
        if (f[7] != "-" && !hex_digest(f[7])) { error = "invalid settlement digest"; return false; }
        // A row is only marked final when the importer emitted an explicit 1 AND a
        // digest was recorded; absence stays a non-final observation, never a guess.
        o.final = f[7] != "-";
        o.provenance_verified = o.final && !stated_digest.empty() && official_url(o.source_url);
        const auto key = std::make_tuple(o.provider, o.underlying, o.expiry);
        if (unique.count(key)) { error = "duplicate settlement identity"; return false; }
        unique.emplace(key, std::move(o));
    }
    if (input.bad()) { error = "settlement read failure"; return false; }
    if (unique.empty()) { error = "empty settlement catalog"; return false; }
    for (auto& entry : unique) rows_.push_back(std::move(entry.second));
    generated_ms_ = generated;
    error.clear();
    return true;
}

const SettlementObservation* SettlementObservations::find(const std::string& provider,
                                                          const std::string& underlying,
                                                          const std::string& expiry) const noexcept {
    for (const auto& row : rows_)
        if (row.provider == provider && row.underlying == underlying && row.expiry == expiry) return &row;
    return nullptr;
}

} // namespace native_trading
