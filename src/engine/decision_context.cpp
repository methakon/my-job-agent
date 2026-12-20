#include "decision_context.hpp"
#include <cmath>
#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>
namespace native_trading {
std::string candidate_data_status(const CanonicalOptionTick& t, const CandidateState& s) {
    if (t.instrument_key.find("_INDEX|") != std::string::npos ||
        t.symbol.rfind("NSE_INDEX|",0)==0 || t.symbol.rfind("BSE_INDEX|",0)==0)
        return "INDEX_REFERENCE_ONLY";
    if (!s.metadata_known) return "CONTRACT_METADATA_UNKNOWN";
    if (!s.session_open) return "SESSION_NOT_OPEN";
    if (!t.is_real_data || !std::isfinite(t.ltp) || t.ltp <= 0 ||
        !std::isfinite(t.bid_price) || !std::isfinite(t.ask_price)) return "QUOTE_INVALID";
    if (!t.timestamp_ms || !s.asof_ms) return "SOURCE_TIMESTAMP_UNKNOWN";
    if (t.timestamp_ms > s.asof_ms) return "SOURCE_TIMESTAMP_FUTURE";
    if (s.asof_ms-t.timestamp_ms > s.max_age_ms) return "SOURCE_TIMESTAMP_STALE";
    if (t.bid_price <= 0 || t.ask_price <= 0 || t.bid_qty <= 0 || t.ask_qty <= 0)
        return "DEPTH_UNAVAILABLE";
    if (t.bid_price > t.ask_price) return "CROSSED_MARKET";
    return "DATA_READY";
}
std::string json_string(const std::string& s) {
    std::ostringstream out; out << '"';
    for (unsigned char c : s) {
        switch(c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if(c < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
            else out << c;
        }
    }
    out << '"'; return out.str();
}
std::string decision_snapshot(const CanonicalOptionTick& t, const MicrostructureFeatures& f,
                              const CandidateState& s, const std::string& reason,
                              const std::string& detail) {
    std::ostringstream out; out.imbue(std::locale::classic()); out << std::setprecision(17);
    auto number = [](double v) {
        if (!std::isfinite(v)) return std::string("null");
        std::ostringstream n; n.imbue(std::locale::classic()); n << std::setprecision(17) << v; return n.str();
    };
    out << "{\"schema\":\"native-decision-v1\",\"instrument_key\":" << json_string(t.instrument_key)
        << ",\"provider\":" << json_string(t.provenance)
        << ",\"symbol\":" << json_string(t.symbol)
        << ",\"source_timestamp_ms\":" << t.timestamp_ms
        << ",\"received_timestamp_ms\":" << t.received_timestamp_ms
        << ",\"asof_ms\":" << s.asof_ms
        << ",\"metadata_known\":" << (s.metadata_known?"true":"false")
        << ",\"session_open\":" << (s.session_open?"true":"false")
        << ",\"ltp\":" << number(t.ltp) << ",\"bid\":" << number(t.bid_price)
        << ",\"ask\":" << number(t.ask_price) << ",\"bid_qty\":" << t.bid_qty
        << ",\"ask_qty\":" << t.ask_qty << ",\"volume\":" << t.volume
        << ",\"ofi\":" << (f.ofi_available?number(f.order_flow_imbalance):"null")
        << ",\"ofi_available\":" << (f.ofi_available?"true":"false")
        << ",\"depth_available\":" << ((t.bid_qty>0 && t.ask_qty>0)?"true":"false")
        << ",\"reason\":" << json_string(reason)
        << ",\"policy\":" << detail << "}";
    return out.str();
}
std::string utc_datetime(uint64_t epoch_ms) {
    if (!epoch_ms || epoch_ms / 1000 > 253402300799ULL) return "";
    std::time_t seconds = static_cast<std::time_t>(epoch_ms/1000);
    std::tm tm{}; if (!gmtime_r(&seconds,&tm)) return "";
    char b[32]; if (!std::strftime(b,sizeof(b),"%Y-%m-%d %H:%M:%S",&tm)) return "";
    std::ostringstream out; out << b << '.' << std::setw(3) << std::setfill('0') << epoch_ms%1000;
    return out.str();
}
}
