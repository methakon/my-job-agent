#include "paper_order.hpp"
#include "engine/decision_context.hpp"
#include <chrono>
#include <cmath>
#include <cctype>
namespace native_trading {
std::string paper_entry_status(const PaperEntry& e, const PaperAccount& a) {
    if (!e.metadata_known) return "CONTRACT_METADATA_UNKNOWN";
    if (e.id.empty() || e.instrument.empty() || e.underlying.empty() ||
        (e.option_type!="CE" && e.option_type!="PE") || !std::isfinite(e.price) ||
        e.price<=0 || !std::isfinite(e.entry_cost) || e.entry_cost<0 ||
        !std::isfinite(e.exit_reserve) || e.exit_reserve<0) return "ORDER_INVALID";
    if (e.lot_size<=0 || e.quantity<=0 || e.quantity%e.lot_size) return "LOT_SIZE_INVALID";
    if (!e.source_ms || !e.asof_ms) return "SOURCE_TIMESTAMP_UNKNOWN";
    if (e.source_ms>e.asof_ms || e.asof_ms-e.source_ms>10000) return "SOURCE_TIMESTAMP_INVALID";
    if (e.expiry.size()!=10 || e.expiry[4]!='-' || e.expiry[7]!='-') return "EXPIRY_INVALID";
    for(size_t i=0;i<e.expiry.size();++i) {
        if(i!=4 && i!=7 && !std::isdigit(static_cast<unsigned char>(e.expiry[i]))) return "EXPIRY_INVALID";
    }
    const int year=std::stoi(e.expiry.substr(0,4)), month=std::stoi(e.expiry.substr(5,2)), day=std::stoi(e.expiry.substr(8,2));
    if(year<1970 || !std::chrono::year_month_day{std::chrono::year{year},std::chrono::month{static_cast<unsigned>(month)},std::chrono::day{static_cast<unsigned>(day)}}.ok()) return "EXPIRY_INVALID";
    const auto today=utc_datetime(e.asof_ms+19800000ULL).substr(0,10);
    if(today.empty()) return "SOURCE_TIMESTAMP_INVALID";
    if(e.expiry<today) return "CONTRACT_EXPIRED";
    const auto funds=paper_funds(a);
    if(!funds.known) return funds.reason;
    const double commitment=e.price*e.quantity+e.entry_cost+e.exit_reserve;
    if(!std::isfinite(commitment) || commitment>=funds.available) return "INSUFFICIENT_AVAILABLE_FUNDS";
    return "ENTRY_READY";
}
}
