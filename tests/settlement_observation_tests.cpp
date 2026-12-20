// Hermetic checks for the settlement-file loader. No network, database or feed.
#include "market_data/settlement_observations.hpp"
#include "engine/paper_settlement.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::cerr << "FAIL line " << __LINE__ << ": " #x "\n"; } } while (0)

namespace {

const char* kDigest = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const uint64_t kNow = 1793108628114ULL;      // generation time used by the fixtures
const uint64_t kSource = 1791885600000ULL;   // 15:30 IST on the expiry date

std::string path_for(const char* tag) {
    // Honour the caller's scratch directory; fall back to the working directory.
    const char* dir = std::getenv("TMPDIR");
    const std::string base = (dir && *dir) ? std::string(dir) : std::string(".");
    return base + "/native_settlement_fixture_" + tag + ".tsv";
}

bool write_file_text(const std::string& path, const std::string& body) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    return static_cast<bool>(out);
}

std::string header(uint64_t generated, const std::string& digest, const std::string& providers) {
    return "#native-settlements-v1\t" + std::to_string(generated) + "\t" + digest + "\t" + providers + "\n";
}

std::string row(const std::string& provider, const std::string& underlying, const std::string& expiry,
                const std::string& price, uint64_t source, uint64_t available,
                const std::string& url, const std::string& digest) {
    return provider + "\t" + underlying + "\t" + expiry + "\t" + price + "\t" +
           std::to_string(source) + "\t" + std::to_string(available) + "\t" + url + "\t" + digest + "\n";
}

const char* kNse = "https://nsearchives.nseindia.com/content/fo/BhavCopy_NSE_FO_0_0_0_20261013_F_0000.csv.zip";
const char* kBse = "https://www.bseindia.com/download/BhavCopy/Derivative/BhavCopy_BSE_FO_0_0_0_20261022_F_0000.csv";

} // namespace

int main() {
    using namespace native_trading;

    // ---- valid file, both exchanges ------------------------------------
    {
        const auto path = path_for("ok");
        std::string body = header(kNow, kDigest, "bse,nse");
        body += row("nse", "NIFTY", "2026-10-13", "22721.95", kSource, kNow, kNse, kDigest);
        body += row("bse", "SENSEX", "2026-10-22", "73249.39", kSource, kNow, kBse, kDigest);
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error = "unset";
        CHECK(catalog.load_tsv(path, kNow + 1000, error));
        CHECK(error.empty());
        CHECK(catalog.observations().size() == 2);
        const auto* nse = catalog.find("nse", "NIFTY", "2026-10-13");
        CHECK(nse != nullptr);
        if (nse) {
            CHECK(nse->settlement_price == 22721.95);
            CHECK(nse->final);
            CHECK(nse->provenance_verified);
            CHECK(nse->source_url == kNse);
        }
        const auto* bse = catalog.find("bse", "SENSEX", "2026-10-22");
        CHECK(bse != nullptr);
        // Unknown identity is simply absent: never a zero-priced settlement.
        CHECK(catalog.find("nse", "BANKNIFTY", "2026-10-13") == nullptr);
        CHECK(catalog.find("nse", "NIFTY", "2026-10-14") == nullptr);
        CHECK(catalog.find("bse", "NIFTY", "2026-10-13") == nullptr);
        std::remove(path.c_str());
    }

    // ---- a file with no recorded digest keeps every row non-final ------
    {
        const auto path = path_for("nodigest");
        std::string body = header(kNow, "-", "nse");
        body += row("nse", "NIFTY", "2026-10-13", "22721.95", kSource, kNow, kNse, "-");
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(catalog.load_tsv(path, kNow + 1000, error));
        const auto* nse = catalog.find("nse", "NIFTY", "2026-10-13");
        CHECK(nse != nullptr && !nse->final && !nse->provenance_verified);
        std::remove(path.c_str());
    }

    // ---- rejections: nothing is inferred from a malformed file ---------
    const std::string good_row = row("nse", "NIFTY", "2026-10-13", "22721.95", kSource, kNow, kNse, kDigest);
    {
        // Unsupported version banner.
        const auto path = path_for("version");
        CHECK(write_file_text(path, "#native-settlements-v2\t" + std::to_string(kNow) + "\t" +
                                        kDigest + "\tnse\n" + good_row));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        CHECK(!error.empty());
        CHECK(catalog.observations().empty());
        std::remove(path.c_str());
    }
    {
        // generated in the future
        const auto path = path_for("genfuture");
        CHECK(write_file_text(path, header(kNow + 600000, kDigest, "nse") + good_row));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow, error));
        std::remove(path.c_str());
    }
    {
        // stale beyond max_age_ms
        const auto path = path_for("stale");
        CHECK(write_file_text(path, header(kNow, kDigest, "nse") + good_row));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + SettlementObservations::max_age_ms + 1, error));
        CHECK(!error.empty());
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("dup");
        std::string body = header(kNow, kDigest, "nse") + good_row + good_row;
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("url");
        std::string body = header(kNow, kDigest, "nse");
        body += row("nse", "NIFTY", "2026-10-13", "22721.95", kSource, kNow,
                    "https://example.com/bhavcopy.csv", kDigest);
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("price");
        std::string body = header(kNow, kDigest, "nse");
        body += row("nse", "NIFTY", "2026-10-13", "-5", kSource, kNow, kNse, kDigest);
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("order");
        std::string body = header(kNow, kDigest, "nse");
        body += row("nse", "NIFTY", "2026-10-13", "22721.95", kNow, kSource, kNse, kDigest);
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("provider");
        std::string body = header(kNow, kDigest, "nse");
        body += row("upstox", "NIFTY", "2026-10-13", "22721.95", kSource, kNow, kNse, kDigest);
        CHECK(write_file_text(path, body));
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow + 1000, error));
        std::remove(path.c_str());
    }
    {
        const auto path = path_for("absent");
        std::remove(path.c_str());
        SettlementObservations catalog;
        std::string error;
        CHECK(!catalog.load_tsv(path, kNow, error));
        CHECK(!error.empty());

    }

    // ---- a failed load clears prior state -------------------------------
    {
        const auto path = path_for("clear");
        CHECK(write_file_text(path, header(kNow, kDigest, "nse") + good_row));
        SettlementObservations catalog;
        std::string error;
        CHECK(catalog.load_tsv(path, kNow + 1000, error));
        CHECK(catalog.observations().size() == 1);
        CHECK(!catalog.load_tsv(path_for("absent"), kNow + 1000, error));
        CHECK(catalog.observations().empty());
        CHECK(catalog.find("nse", "NIFTY", "2026-10-13") == nullptr);
        std::remove(path.c_str());
    }

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
