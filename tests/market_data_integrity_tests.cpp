// Hermetic regression checks: no broker, database, environment or process startup.
#include "engine/tick_receiver.hpp"
#include "market_data/upstox/upstox_decoder.hpp"
#include <iostream>
#include <string>
#include <vector>

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::cerr << "FAIL line " << __LINE__ << ": " #x "\n"; } } while (0)

static void varint(std::vector<uint8_t>& b, uint64_t v) {
    while (v >= 128) { b.push_back(static_cast<uint8_t>(v) | 128); v >>= 7; }
    b.push_back(static_cast<uint8_t>(v));
}
static void field(std::vector<uint8_t>& b, int n, const std::vector<uint8_t>& value) {
    varint(b, static_cast<uint64_t>(n << 3) | 2); varint(b, value.size());
    b.insert(b.end(), value.begin(), value.end());
}
static void integer(std::vector<uint8_t>& b,int n,uint64_t v){varint(b,n<<3);varint(b,v);}
static void real(std::vector<uint8_t>& b,int n,double v){varint(b,(n<<3)|1);auto p=reinterpret_cast<const uint8_t*>(&v);b.insert(b.end(),p,p+8);}

int main() {
    // Old convenience parsers invented an option, quote, depth and current time even for junk.
    for (const auto& t : {OptionTickReceiver::parse_upstox_payload("{}"),
                          OptionTickReceiver::parse_fyers_payload("not a quote")}) {
        CHECK(!t.is_real_data); CHECK(t.instrument_key.empty()); CHECK(t.ltp == 0.0);
        CHECK(t.timestamp_ms == 0); CHECK(t.bid_qty == 0 && t.ask_qty == 0);
    }
    std::string json = "{\"instrument_key\":\"NSE_INDEX|Nifty 50\",\"ltp\":25000.0}";
    std::vector<CanonicalOptionTick> ticks;
    CHECK(UpstoxDecoder::decode_frame(reinterpret_cast<const uint8_t*>(json.data()), json.size(), false, ticks));
    CHECK(ticks.size() == 1);
    if (!ticks.empty()) {
        CHECK(ticks[0].timestamp_ms == 0); // receive time is not an exchange event timestamp
        CHECK(ticks[0].received_timestamp_ms > 0);
        CHECK(ticks[0].bid_price == 0 && ticks[0].ask_price == 0); // LTP is not a book
    }
    // Protobuf FeedResponse -> feeds entry -> Feed.ltpc -> LTPC.ltp (double), no ltt/book.
    std::vector<uint8_t> ltpc{9};
    double price = 100.0;
    auto bytes = reinterpret_cast<const uint8_t*>(&price);
    ltpc.insert(ltpc.end(), bytes, bytes + sizeof(price));
    std::vector<uint8_t> feed; field(feed, 1, ltpc);
    std::string key = "NSE_FO|40716";
    std::vector<uint8_t> entry; field(entry, 1, {key.begin(), key.end()}); field(entry, 2, feed);
    std::vector<uint8_t> response; field(response, 2, entry);
    ticks.clear();
    CHECK(UpstoxDecoder::decode_frame(response.data(), response.size(), true, ticks));
    CHECK(ticks.size() == 1);
    if (!ticks.empty()) {
        CHECK(ticks[0].ltp == 100.0);
        CHECK(ticks[0].timestamp_ms == 0);
        CHECK(ticks[0].bid_price == 0 && ticks[0].ask_price == 0);
    }
    // Official v3 protocol: askQ=3, askP=4; vtt=6, oi=7; response.currentTs=3.
    // These are byte fixtures, not historical market/performance evidence.
    for(bool full:{false,true}) {
        std::vector<uint8_t> q;integer(q,1,250);real(q,2,99.9);integer(q,3,275);real(q,4,100.1);
        std::vector<uint8_t> body;field(body,1,ltpc);
        if(full) {
            std::vector<uint8_t> level;field(level,1,q);field(body,2,level);integer(body,6,10000);real(body,7,5000);
            std::vector<uint8_t> ff;field(ff,1,body);feed.clear();field(feed,2,ff);
        }else{field(body,2,q);integer(body,4,10000);real(body,5,5000);feed.clear();field(feed,3,body);}
        entry.clear();field(entry,1,{key.begin(),key.end()});field(entry,2,feed);
        response.clear();field(response,2,entry);integer(response,3,1791955662000ULL);ticks.clear();
        CHECK(UpstoxDecoder::decode_frame(response.data(),response.size(),true,ticks));CHECK(ticks.size()==1);
        if(!ticks.empty()) {
            CHECK(ticks[0].bid_qty==250 && ticks[0].ask_qty==275);
            CHECK(ticks[0].bid_price==99.9 && ticks[0].ask_price==100.1);
            CHECK(ticks[0].timestamp_ms==1791955662000ULL);
            CHECK(ticks[0].volume==10000 && ticks[0].open_interest==5000);
        }
    }
    std::cout << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
