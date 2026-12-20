#ifndef ENGINE_PAPER_ORDER_HPP
#define ENGINE_PAPER_ORDER_HPP
#include <cstdint>
#include <string>
#include <vector>
#include "engine/paper_account.hpp"

namespace native_trading {
struct PaperEntry {
    std::string id;
    std::string instrument;
    std::string underlying;
    std::string expiry;
    std::string option_type;
    int lot_size = 0;
    int quantity = 0;
    double price = 0.0;
    double entry_cost = 0.0;
    uint64_t source_ms = 0;
    uint64_t asof_ms = 0;
    bool metadata_known = false;
    bool exploratory = false;
    std::string context_key;
    double exit_reserve = 0.0; // modeled fee reservation, not a realised charge
};
struct PaperPosition {
    std::string id;
    std::string instrument;
    std::string underlying;
    int quantity = 0;
    double entry_price = 0.0;
    double entry_cost = 0.0;
    uint64_t entry_ms = 0;
    std::string context_key;
    double exit_reserve = 0.0;
    std::string provider{},provider_key{},expiry{},option_type{};
    double strike = 0.0;
    int lot_size = 0;
};
struct HistoricalReturn {
    uint64_t observed_ms = 0;
    double gross_fraction = 0.0; // realised gross premium return; fees applied once
    bool exploratory = false;
};
// Pure checks are also repeated by the transactional writer. A caller's approval
// is not a substitute for identity, time and funding checks at persistence.
std::string paper_entry_status(const PaperEntry& entry, const PaperAccount& account);
}
#endif
