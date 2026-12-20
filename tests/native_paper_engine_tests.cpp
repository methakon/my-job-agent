#include "engine/native_paper_engine.hpp"
#include <iostream>
#include <algorithm>
#include <cmath>
static int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::cerr<<"FAIL "<<__LINE__<<": " #x "\n";}}while(0)
struct OfflineStore : native_trading::PaperStore {
 native_trading::PaperAccount wallet{true,true,"PAPER",10000,0,0};
 std::vector<native_trading::PaperPosition> open_positions;
 std::vector<native_trading::HistoricalReturn> completed;
 std::vector<std::string> records;
 bool writable=true,history_known=true,model_active=false;int fill_quantity=0;
 bool empirical_model_active(const std::string&,uint64_t) override{return model_active;}
 native_trading::PaperAccount account() override{return wallet;}
 std::vector<native_trading::PaperPosition> positions(bool& k) override{k=true;return open_positions;}
 std::vector<native_trading::HistoricalReturn> history(const std::string&,uint64_t,bool& k) override{k=history_known;return completed;}
 bool journal(const std::string&,const std::string&,const std::string& action,const std::string& why,const std::string& snapshot,double) override{
  if(!writable)return false;
  records.push_back(action+":"+why+":"+snapshot);return true;
 }
 bool open(const native_trading::PaperEntry& e,std::string& why) override{
  why=native_trading::paper_entry_status(e,wallet);if(why!="ENTRY_READY")return false;
  wallet.committed+=e.price*e.quantity+e.entry_cost+e.exit_reserve;fill_quantity=e.quantity;
  open_positions.push_back({e.id,e.instrument,e.underlying,e.quantity,e.price,e.entry_cost,e.source_ms,e.context_key,e.exit_reserve});why="PAPER_FILLED";return true;
 }
 bool close(const std::string& id,double bid,uint64_t,uint64_t,double fee,std::string& why) override{
  auto it=std::find_if(open_positions.begin(),open_positions.end(),[&](auto& p){return p.id==id;});if(it==open_positions.end())return false;
  wallet.realised_net+=it->quantity*(bid-it->entry_price)-it->entry_cost-fee;
  wallet.committed-=it->quantity*it->entry_price+it->entry_cost+it->exit_reserve;open_positions.erase(it);why="PAPER_CLOSED";return true;
 }
};
static CanonicalOptionTick quote(std::string key,double px,uint64_t time){
 CanonicalOptionTick t;t.instrument_key=key;t.symbol=key;t.provenance="UPSTOX_WS";t.is_real_data=true;
 t.ltp=px;t.bid_price=px-.1;t.ask_price=px+.1;t.bid_qty=250;t.ask_qty=250;t.timestamp_ms=time;t.received_timestamp_ms=time;return t;
}
int main(){using namespace native_trading;
 const uint64_t now=1791955662000;
 Contract c{"NSE_FO|40716","NIFTY-TEST-CE","NIFTY","2099-01-01","CE",25000,25,5,"OPTION",now,"upstox"};
 OfflineStore s;NativePaperEngine engine(s);SessionContext ctx{now,true,true};
 auto idx=quote("NSE_INDEX|Nifty 50",25000,now);
 CHECK(engine.process(idx,nullptr,ctx).reason=="INDEX_REFERENCE_ONLY");
 idx=quote("NSE_INDEX|Nifty 50",25001,now+100);ctx.asof_ms+=100;engine.process(idx,nullptr,ctx);
 auto q=quote(c.provider_key,100,now+200);ctx.asof_ms=now+200;
 auto r=engine.process(q,&c,ctx);CHECK(r.entries==1);CHECK(s.fill_quantity==25);
 CHECK(s.open_positions.size()==1);CHECK(s.wallet.committed>2500);
 CHECK(s.open_positions[0].exit_reserve>0);
 CHECK(!s.records.empty() && s.records.back().find("\"exploratory\":true")!=std::string::npos);
 CHECK(engine.process(q,&c,ctx).entries==0);
 q=quote(c.provider_key,102,now+300);ctx.asof_ms=now+300;r=engine.process(q,&c,ctx);
 CHECK(r.exits==0);CHECK(s.open_positions.size()==1);
 // S9: path state accumulates from observed executable marks and is exported.
 // Entry filled at ask 100.1 (bid 99.9), then the mark rises to 102 (bid 101.9):
 // entry mark 99.9, MFE 101.9, two observations.
 {
  bool path_known=false,entry_mark_seen=false,mfe_seen=false,kernel_seen=false,conditioning_seen=false;
  for(const auto& rec:s.records) {
   if(rec.find("\"path_known\":true")!=std::string::npos)path_known=true;
   if(rec.find("\"entry_mark\":99.9")!=std::string::npos)entry_mark_seen=true;
   if(rec.find("\"mfe\":101.9")!=std::string::npos)mfe_seen=true;
   if(rec.find("\"kernel\":\"path-kernel-v1\"")!=std::string::npos)kernel_seen=true;
   if(rec.find("\"conditioning\":")!=std::string::npos)conditioning_seen=true;
  }
  CHECK(path_known);CHECK(entry_mark_seen);CHECK(mfe_seen);
  CHECK(kernel_seen);CHECK(conditioning_seen);
  bool two_observations=false;
  for(const auto& rec:s.records) if(rec.find("\"observations\":2")!=std::string::npos)two_observations=true;
  CHECK(two_observations);
 }
 const auto n=s.records.size();engine.supervise_unavailable({now+20000,false,false});
 CHECK(s.records.size()==n+1);CHECK(s.records.back().find("SESSION_CLOSED_CARRY_UNRESOLVED")!=std::string::npos);
 engine.supervise_unavailable({now+20001,false,false});CHECK(s.records.size()==n+1);
 q=quote(c.provider_key,90,now+20002);ctx.asof_ms=now+20002;r=engine.process(q,nullptr,ctx);
 CHECK(r.exits==0); // a gap invalidates the prior next-observation distribution
 q=quote(c.provider_key,89,now+20102);ctx.asof_ms=now+20102;r=engine.process(q,nullptr,ctx); // exits do not require entry metadata
 CHECK(r.exits==1);CHECK(s.open_positions.empty());CHECK(std::abs(s.wallet.committed)<1e-8);CHECK(s.wallet.realised_net<0);
 OfflineStore blocked;blocked.writable=false;NativePaperEngine b(blocked);
 b.process(quote("NSE_INDEX|Nifty 50",25000,now),nullptr,{now,true,true});
 b.process(quote("NSE_INDEX|Nifty 50",25001,now+1),nullptr,{now+1,true,true});
 CHECK(b.process(quote(c.provider_key,100,now+2),&c,{now+2,true,true}).entries==0);
 CHECK(blocked.open_positions.empty());
 OfflineStore mature;mature.model_active=true;mature.completed={{now-2,.2,false},{now-1,.25,false}};NativePaperEngine m(mature);
 m.process(quote("NSE_INDEX|Nifty 50",25000,now),nullptr,{now,true,true});m.process(quote("NSE_INDEX|Nifty 50",25001,now+1),nullptr,{now+1,true,true});
 CHECK(m.process(quote(c.provider_key,100,now+2),&c,{now+2,true,true}).entries==1);
 CHECK(mature.fill_quantity>25);CHECK(mature.wallet.committed<=10000);
 OfflineStore missing;missing.history_known=false;NativePaperEngine un(missing);
 CHECK(un.process(quote(c.provider_key,100,now),&c,{now,true,true}).entries==0);
 // Cooldown re-exploration: 2 losses deny immediate re-entry, but 30m later allows 1-lot probe.
 OfflineStore cd;
 cd.completed={{now+10,-0.05,true},{now+20,-0.08,true}};
 NativePaperEngine cde(cd);
 cde.process(quote("NSE_INDEX|Nifty 50",25000,now+30),nullptr,{now+30,true,true});
 cde.process(quote("NSE_INDEX|Nifty 50",25001,now+40),nullptr,{now+40,true,true});
 CHECK(cde.process(quote(c.provider_key,100,now+50),&c,{now+50,true,true}).entries==0);
 const uint64_t after_cd=now+20+1800000ULL+50;
 cde.process(quote("NSE_INDEX|Nifty 50",25000,after_cd-20),nullptr,{after_cd-20,true,true});
 cde.process(quote("NSE_INDEX|Nifty 50",25002,after_cd-10),nullptr,{after_cd-10,true,true});
 CHECK(cde.process(quote(c.provider_key,100,after_cd),&c,{after_cd,true,true}).entries==1);
 CHECK(cd.fill_quantity==25);
 // Walk-forward OOS validation activates empirical sizing end-to-end.
 struct WalkForwardStore : OfflineStore {
  bool empirical_model_active(const std::string&,uint64_t asof) override {
   PolicyInput p; p.available_funds=wallet.deposit; p.price=100; p.exit_price=100;
   p.lot_size=25; p.available_depth=1000; p.asof_ms=asof; p.account_known=true; p.quote_valid=true;
   for(const auto& h:completed) p.history.push_back({h.observed_ms,h.gross_fraction*100.0,true});
   return validate_empirical_model(p).activated;
  }
 } wf;
 wf.completed={{now-600,.2,true},{now-500,.25,true},{now-400,.2,true},{now-300,.25,true},{now-200,.2,false},{now-100,.25,false}};
 NativePaperEngine wfe(wf);
 wfe.process(quote("NSE_INDEX|Nifty 50",25000,now),nullptr,{now,true,true});
 wfe.process(quote("NSE_INDEX|Nifty 50",25001,now+1),nullptr,{now+1,true,true});
 CHECK(wfe.process(quote(c.provider_key,100,now+2),&c,{now+2,true,true}).entries==1);
 CHECK(wf.fill_quantity>25);
 CHECK(!wf.records.empty() && wf.records.back().find("\"model_activated\":true")!=std::string::npos);
 std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
