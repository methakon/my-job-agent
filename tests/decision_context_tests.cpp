#include "engine/decision_context.hpp"
#include <iostream>
#include <limits>
static int checks=0, failures=0;
#define CHECK(x) do {++checks; if(!(x)){++failures;std::cerr<<"FAIL "<<__LINE__<<": " #x "\n";}}while(0)
int main(){
 using namespace native_trading;
 CanonicalOptionTick t;t.instrument_key="NSE_INDEX|Nifty 50";t.symbol=t.instrument_key;
 t.ltp=25000;t.timestamp_ms=1000;t.received_timestamp_ms=1001;
 CandidateState s{false,true,1010,100};
 CHECK(candidate_data_status(t,s)=="INDEX_REFERENCE_ONLY");
 t.instrument_key="NSE_FO|40716";t.symbol=t.instrument_key;
 CHECK(candidate_data_status(t,s)=="CONTRACT_METADATA_UNKNOWN");
 s.metadata_known=true;s.session_open=false;
 CHECK(candidate_data_status(t,s)=="SESSION_NOT_OPEN");
 s.session_open=true;t.timestamp_ms=0;
 CHECK(candidate_data_status(t,s)=="SOURCE_TIMESTAMP_UNKNOWN");
 t.timestamp_ms=2000;CHECK(candidate_data_status(t,s)=="SOURCE_TIMESTAMP_FUTURE");
 t.timestamp_ms=800;CHECK(candidate_data_status(t,s)=="SOURCE_TIMESTAMP_STALE");
 t.timestamp_ms=1000;CHECK(candidate_data_status(t,s)=="DEPTH_UNAVAILABLE");
 t.bid_price=99;t.ask_price=100;t.bid_qty=25;t.ask_qty=25;
 CHECK(candidate_data_status(t,s)=="DATA_READY");
 t.bid_price=101;CHECK(candidate_data_status(t,s)=="CROSSED_MARKET");
 t.bid_price=99;t.ltp=std::numeric_limits<double>::quiet_NaN();
 CHECK(candidate_data_status(t,s)=="QUOTE_INVALID");
 MicrostructureFeatures f;f.order_flow_imbalance=2;f.ofi_available=true;
 auto j=decision_snapshot(t,f,s,"QUOTE_INVALID");
 CHECK(j!="{}");CHECK(j.find("\"ltp\":null")!=std::string::npos);
 CHECK(j.find("\"ofi\":2")!=std::string::npos);
 CHECK(j.find("\"source_timestamp_ms\":1000")!=std::string::npos);
 CHECK(json_string("a\"\n\\b")=="\"a\\\"\\n\\\\b\"");
 CHECK(utc_datetime(1000)=="1970-01-01 00:00:01.000");
 CHECK(utc_datetime(0).empty());
 f.ofi_available=false;CHECK(decision_snapshot(t,f,s,"QUOTE_INVALID").find("\"ofi\":null")!=std::string::npos);
 std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
