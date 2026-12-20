#include "engine/paper_order.hpp"
#include <iostream>
#include <limits>
static int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::cerr<<"FAIL "<<__LINE__<<": " #x "\n";}}while(0)
int main(){using namespace native_trading;
 PaperAccount a{true,true,"PAPER",10000,0,0};
 PaperEntry e;e.id="paper-fixture";e.instrument="NIFTY (NSE_FO|40716)";e.underlying="NIFTY";
 e.expiry="2099-01-01";e.option_type="CE";e.lot_size=25;e.quantity=25;e.price=100;e.entry_cost=25;
 e.source_ms=1791955662000;e.asof_ms=e.source_ms+100;e.metadata_known=true;
 CHECK(paper_entry_status(e,a)=="ENTRY_READY");
 e.quantity=26;CHECK(paper_entry_status(e,a)=="LOT_SIZE_INVALID");
 e.quantity=25;e.metadata_known=false;CHECK(paper_entry_status(e,a)=="CONTRACT_METADATA_UNKNOWN");
 e.metadata_known=true;e.expiry="2026-10-13";CHECK(paper_entry_status(e,a)=="CONTRACT_EXPIRED");
 e.expiry="2099-02-30";CHECK(paper_entry_status(e,a)=="EXPIRY_INVALID");
 e.expiry="2099-01-01";e.source_ms=0;CHECK(paper_entry_status(e,a)=="SOURCE_TIMESTAMP_UNKNOWN");
 e.source_ms=e.asof_ms+1;CHECK(paper_entry_status(e,a)=="SOURCE_TIMESTAMP_INVALID");
 e.source_ms=e.asof_ms-11000;CHECK(paper_entry_status(e,a)=="SOURCE_TIMESTAMP_INVALID");
 e.source_ms=e.asof_ms-100;e.price=std::numeric_limits<double>::quiet_NaN();CHECK(paper_entry_status(e,a)=="ORDER_INVALID");
 e.price=100;e.entry_cost=-1;CHECK(paper_entry_status(e,a)=="ORDER_INVALID");
 e.entry_cost=25;e.quantity=100;CHECK(paper_entry_status(e,a)=="INSUFFICIENT_AVAILABLE_FUNDS");
 e.quantity=25;a.mode="LIVE";CHECK(paper_entry_status(e,a)=="PAPER_ACCOUNT_DISABLED");
 a.mode="PAPER";e.exit_reserve=-1;CHECK(paper_entry_status(e,a)=="ORDER_INVALID");
 e.exit_reserve=8000;CHECK(paper_entry_status(e,a)=="INSUFFICIENT_AVAILABLE_FUNDS");
 std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
