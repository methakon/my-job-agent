#pragma once
#include "engine/tick_receiver.hpp"
#include "market_data/contract_catalog.hpp"
#include <cstdint>
#include <string>
#include <string_view>

namespace native_trading {
struct OptionObservation {
    std::string provider, instrument_key, provider_trading_symbol, underlying, contract_symbol, expiry, option_type;
    std::string identity_status{"UNRESOLVED"};
    double strike{};
    int lot_size{};
    std::uint64_t catalog_asof_ms{}, source_ms{}, received_ms{}, validated_asof_ms{};
    double ltp{}, bid{}, ask{};
    int bid_qty{}, ask_qty{};
    // When false, all four book fields are unavailable: persist NULL, not zeros.
    bool book_available{};
};
// Exact anchored extraction only; prefix must be NSE: or BSE:. No date/strike
// inference, replacement, token mapping or cross-provider translation.
std::string fyers_option_suffix(std::string_view symbol, std::string_view exchange_prefix,
                                std::string_view underlying, std::string_view option_type);
// Pure enrichment: authoritative contract identity, never inferred from tick labels.
// On failure clears out and sets reason; success clears reason. No wall clock/I/O.
bool resolve_option_observation(const CanonicalOptionTick& tick, const Contract* contract,
                                std::uint64_t asof_ms, OptionObservation& out,
                                std::string& reason);
} // namespace native_trading
