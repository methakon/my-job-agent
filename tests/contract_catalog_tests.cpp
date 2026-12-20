#include "market_data/contract_catalog.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unistd.h>
using namespace native_trading;
namespace {
int checks = 0;
void check(bool ok, const char* message) { ++checks; if (!ok) throw std::runtime_error(message); }
constexpr std::uint64_t now = 1793059200000ULL; // 2026-10-27 UTC
const std::string header = "#native-contracts-v1\t1793059200000\tupstox\n";
const std::string option = "NSE_FO|50978\tNIFTY 27000 CE 29 DEC 26\tNIFTY\t2026-12-29\tCE\t27000\t65\t0.05\tOPTION\n";
std::filesystem::path path;
bool load(ContractCatalog& c, const std::string& text, std::uint64_t clock = now) {
    { std::ofstream out(path); out << text; }
    std::string error;
    const bool ok = c.load_tsv(path.string(), clock, error);
    check(ok == error.empty(), "error must reflect status");
    return ok;
}
}
int main() {
    path = std::filesystem::current_path() / ("catalog-test-" + std::to_string(getpid()) + ".tsv");
    try {
        ContractCatalog c;
        check(load(c, header + option), "valid authoritative option must load");
        check(c.contracts().size() == 1, "one contract");
        const auto* x = c.find("upstox", "NSE_FO|50978");
        check(x && x->lot_size == 65 && x->catalog_asof_ms == now && x->provider == "upstox", "metadata preserved");
        const std::string future = "NSE_FO|48704\tNIFTY FUT 27 OCT 26\tNIFTY\t2026-10-27\t\t0\t65\t0.10\tFUTURE\n";
        check(load(c, header + option + future), "valid future with empty right and zero strike");
        check(c.find("fyers", "NSE_FO|50978") == nullptr, "provider identity isolated");
        auto rejected = [&](std::string text, std::uint64_t clock = now) {
            check(load(c, header + option), "seed before failure");
            check(!load(c, text, clock), "invalid catalog must reject");
            check(c.contracts().empty() && !c.find("upstox", "NSE_FO|50978"), "failure clears stale state");
        };
        rejected(header + option + option);
        auto changed = [&](const std::string& from, const std::string& to) {
            std::string text = header + option;
            text.replace(text.find(from), from.size(), to); rejected(text);
        };
        changed("2026-12-29", "2026-10-26");
        changed("2026-12-29", "2026-02-30");
        changed("2026-12-29", "2026-2-03");
        changed("27000\t65", "nan\t65");
        changed("0.05", "inf"); changed("0.05", "0");
        changed("\t65\t", "\t0\t"); changed("\t65\t", "\t1.5\t");
        changed("\t27000\t", "\t-1\t");
        changed("NSE_FO|50978", "NSE_INDEX|Nifty 50");
        changed("\tNIFTY\t", "\tUNKNOWN\t");
        changed("\tCE\t", "\tXX\t"); changed("OPTION", "INDEX");
        changed("upstox", "fyers"); changed("1793059200000", "0");
        changed("1793059200000", "1793059200001");
        rejected(header + option, now + ContractCatalog::max_age_ms + 1);
        rejected(header); rejected("bad header\n" + option);
        rejected(header + option + "broken\n");
        std::string error;
        check(!c.load_tsv(path.string() + ".missing", now, error) && !error.empty(), "missing file rejects");
        check(load(c, header + option, now + ContractCatalog::max_age_ms), "freshness boundary inclusive");
        const std::string near = "NSE_FO|50979\tNIFTY 26900 PE 29 DEC 26\tNIFTY\t2026-12-29\tPE\t26900\t65\t0.05\tOPTION\n";
        check(load(c, header + option + near + future), "ranking fixture loads");
        auto selected = c.subscriptions("upstox", {{"NIFTY", 26910}}, "2026-10-27", 3);
        check(selected.size() == 3 && selected[0].instrument_type == "FUTURE" && selected[1].provider_key == "NSE_FO|50979", "expiry then relative ATM distance ranks");
        selected = c.subscriptions("upstox", {{"NIFTY", 27001}}, "2026-10-28", 1);
        check(selected.size() == 1 && selected[0].provider_key == "NSE_FO|50978", "spot changes ranking and expired future excluded");
        check(c.subscriptions("fyers", {{"NIFTY", 27000}}, "2026-10-27", 99).empty(), "no cross-provider routing");
        check(c.subscriptions("upstox", {}, "2026-10-27", 99).empty(), "missing spot fails closed");
        check(c.subscriptions("upstox", {{"NIFTY", 0}}, "2026-10-27", 99).empty(), "zero spot fails closed");
        check(c.subscriptions("upstox", {{"NIFTY", std::numeric_limits<double>::quiet_NaN()}}, "2026-10-27", 99).empty(), "nan spot fails closed");
        check(c.subscriptions("upstox", {{"NIFTY", 27000}}, "2026-10-27", 0).empty(), "capacity zero");
        check(c.subscriptions("upstox", {{"NIFTY", 27000}}, "2026-02-30", 99).empty(), "bad today rejects");
        check(c.subscriptions("upstox", {{"NIFTY", 27000}}, "2026-10-26", 99).empty(), "clock rollback rejects");
        check(c.subscriptions("upstox", {{"NIFTY", 27000}}, "2026-10-29", 99).empty(), "master cannot survive beyond freshness date");
        for (const auto& s : c.subscriptions("upstox", {{"NIFTY", 27000}}, "2026-10-27", 99))
            check(s.instrument_type != "INDEX" && s.provider_key.starts_with("NSE_FO|"), "derivatives only");
        std::filesystem::remove(path);
        std::cout << checks << " assertions passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::filesystem::remove(path);
        std::cerr << "FAIL: " << e.what() << '\n'; return 1;
    }
}
