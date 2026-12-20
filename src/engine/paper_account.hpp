#ifndef ENGINE_PAPER_ACCOUNT_HPP
#define ENGINE_PAPER_ACCOUNT_HPP

#include <cmath>
#include <string>

namespace native_trading {

struct PaperAccount {
    bool known = false;
    bool enabled = false;
    std::string mode;
    double deposit = 0.0;
    double realised_net = 0.0;
    double committed = 0.0; // includes open entry charges, not just premiums
};

struct PaperFunds {
    bool known = false;
    double available = 0.0;
    std::string reason = "ACCOUNT_STATE_UNKNOWN";
};

// The paper table holds a gross deposit/realised ledger, NOT a provider net-available
// balance. Live wallet adapters must declare their basis rather than reuse this formula.
inline PaperFunds paper_funds(const PaperAccount& account) {
    if (!account.known || !std::isfinite(account.deposit) ||
        !std::isfinite(account.realised_net) || !std::isfinite(account.committed) ||
        account.deposit < 0.0 || account.committed < 0.0)
        return {};
    if (!account.enabled || account.mode != "PAPER")
        return {false, 0.0, "PAPER_ACCOUNT_DISABLED"};
    const double equity = account.deposit + account.realised_net;
    const double available = equity - account.committed;
    if (!std::isfinite(equity) || !std::isfinite(available)) return {};
    if (available <= 0.0) return {true, 0.0, "ACCOUNT_FUNDS_EXHAUSTED"};
    return {true, available, "ACCOUNT_KNOWN"};
}

struct PaperFees {
    // Versioned simulation assumptions, NOT an assertion of a current broker bill.
    // These economic costs are not monetary position caps.
    static constexpr const char* version = "paper-fees-v1-legacy-assumptions";
    double brokerage = 20.0;
    double exchange_rate = 0.000355;
    double stt_sell_rate = 0.0015;
    double stamp_buy_rate = 0.00003;
    double sebi_rate = 0.000001;
    double gst_rate = 0.18;

    double order(double price, int quantity, bool buy) const {
        if (!std::isfinite(price) || price <= 0.0 || quantity <= 0) return NAN;
        for (double value : {brokerage, exchange_rate, stt_sell_rate, stamp_buy_rate,
                             sebi_rate, gst_rate}) {
            if (!std::isfinite(value) || value < 0.0) return NAN;
        }
        const double turnover = price * quantity;
        const double exchange = turnover * exchange_rate;
        const double sebi = turnover * sebi_rate;
        const double cost = brokerage + exchange + sebi +
            gst_rate * (brokerage + exchange + sebi) +
            turnover * (buy ? stamp_buy_rate : stt_sell_rate);
        return std::isfinite(cost) && cost >= 0 ? cost : NAN;
    }
    double fixed() const { return brokerage * (1.0 + gst_rate); }
    double unit_rate(bool buy) const {
        return (exchange_rate + sebi_rate) * (1.0 + gst_rate) +
            (buy ? stamp_buy_rate : stt_sell_rate);
    }
};

} // namespace native_trading
#endif
