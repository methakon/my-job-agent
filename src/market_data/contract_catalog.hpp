#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace native_trading {
struct Contract {
    std::string provider_key, symbol, underlying, expiry, option_type;
    double strike{};
    int lot_size{};
    double tick_size{};
    std::string instrument_type;
    std::uint64_t catalog_asof_ms{};
    std::string provider;
};
class ContractCatalog {
public:
    // A master is usable for 24 hours from successful download; future asof fails closed.
    // Failure clears all prior state. Revalidate with current now_ms before each selection
    // cycle: subscriptions(today) can enforce date-level freshness only, not intraday age.
    // Single-owner API; find() pointers/references expire on the next load_tsv().
    static constexpr std::uint64_t max_age_ms = 24ULL * 60 * 60 * 1000;
    bool load_tsv(const std::string& path, std::uint64_t now_ms, std::string& error);
    const std::vector<Contract>& contracts() const noexcept { return contracts_; }
    const Contract* find(const std::string& provider, const std::string& key) const noexcept;
    // Capacity only, NOT position sizing. Returned copies retain provider provenance.
    std::vector<Contract> subscriptions(const std::string& provider,
        const std::map<std::string, double>& spots, const std::string& today,
        std::size_t max_instruments) const;
private:
    std::vector<Contract> contracts_;
    std::string loaded_today_, fresh_through_date_;
};
} // namespace native_trading
