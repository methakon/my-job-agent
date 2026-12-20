#include "native_paper_runtime.hpp"
#include "native_paper_engine.hpp"
#include "option_observation.hpp"
#include "common/env_loader.hpp"
#include "engine/market_calendar.hpp"
#include "engine/paper_settlement.hpp"
#include "market_data/settlement_observations.hpp"
#include "market_data/broker_feed_supervisor.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>
#include <tuple>
#include <set>
#include <cmath>
#include <condition_variable>
#include <mutex>
#ifndef HERMES_BUILD_GIT_SHA
#define HERMES_BUILD_GIT_SHA "unknown"
#endif
namespace {
uint64_t clock_ms() {return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
// Option capture is independent of entry/exit authorization. Keep DB latency off
// the market-data decision loop. This is bounded sampled capture, not an all-tick
// archive: latest pending observation replaces an older one for the same contract.
class OptionCaptureSink {
    std::shared_ptr<RoadmapDbClient> db_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::string,native_trading::OptionObservation> pending_;
    bool running_=true;
    std::thread worker_;
    void run() {
        uint64_t last_error=0;
        while(true) {
            native_trading::OptionObservation observation;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock,[&]{return !running_ || !pending_.empty();});
                if(!running_)return;
                auto it=pending_.begin();observation=std::move(it->second);pending_.erase(it);
            }
            std::string reason;
            bool stored=false;
            try {stored=db_->save_native_option_observation(observation,reason);}catch(...){reason="OPTION_CAPTURE_FAILED";}
            if(!stored) {
                const auto now=clock_ms();
                if(!last_error || now-last_error>=30000){
                    std::cerr<<"[NativePaper] OPTION_CAPTURE_UNAVAILABLE: "<<reason<<"; no stored-feed claim.\n";
                    last_error=now;
                }
                // Failures are disclosed. Do not create an unbounded retry backlog
                // or pretend a sampled observation was durably stored.
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }
    }
public:
    explicit OptionCaptureSink(std::shared_ptr<RoadmapDbClient> db):db_(std::move(db)),worker_([this]{run();}){}
    ~OptionCaptureSink(){
        {std::lock_guard<std::mutex> lock(mutex_);running_=false;}
        cv_.notify_all();if(worker_.joinable())worker_.join();
    }
    bool submit(const native_trading::OptionObservation& observation) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto key=observation.provider+"|"+observation.instrument_key;
        auto found=pending_.find(key);
        if(found==pending_.end() && pending_.size()>=512)return false;
        if(found==pending_.end() || found->second.source_ms<=observation.source_ms)pending_[key]=observation;
        cv_.notify_one();return true;
    }
};
std::string reference(const std::string& k) {
    if(k=="NSE_INDEX|Nifty 50")return "NIFTY";
    if(k=="NSE_INDEX|Nifty Bank")return "BANKNIFTY";
    if(k=="BSE_INDEX|SENSEX")return "SENSEX";
    return "";
}
class DbPaperStore final:public native_trading::PaperStore {
    std::shared_ptr<RoadmapDbClient> db_;
    uint64_t account_time_=0,positions_time_=0;
    native_trading::PaperAccount account_;
    bool positions_known_=false;
    std::vector<native_trading::PaperPosition> positions_;
    struct History {uint64_t at=0;bool known=false;std::vector<native_trading::HistoricalReturn> rows;};
    std::map<std::string,History> history_;
    void invalidate(){account_time_=positions_time_=0;history_.clear();}
public:
    explicit DbPaperStore(std::shared_ptr<RoadmapDbClient> db):db_(std::move(db)){}
    native_trading::PaperAccount account() override {
        const auto now=clock_ms();if(!account_time_||now-account_time_>=1000){account_=db_->native_paper_account();account_time_=now;}
        return account_;
    }
    std::vector<native_trading::PaperPosition> positions(bool& known) override {
        const auto now=clock_ms();if(!positions_time_||now-positions_time_>=1000){positions_=db_->native_open_positions(positions_known_);positions_time_=now;}
        known=positions_known_;return positions_;
    }
    std::vector<native_trading::HistoricalReturn> history(const std::string& key,uint64_t asof,bool& known) override {
        auto& h=history_[key];
        if(!h.at||asof<h.at||asof-h.at>=30000){
            h.rows=db_->native_closed_returns(key,asof,h.known);
            if(h.known && h.rows.size()<6) {
                const auto prior_path=EnvLoader::get("NATIVE_BOOTSTRAP_PRIORS","data/bootstrap_empirical_priors.tsv");
                std::ifstream in(prior_path);
                std::string line;
                while(std::getline(in,line)) {
                    if(line.empty()||line[0]=='#')continue;
                    std::istringstream ss(line);
                    std::string ctx; uint64_t obs=0; double ret=0; int exp=1;
                    if((ss>>ctx>>obs>>ret>>exp) && ctx==key && obs<=asof)
                        h.rows.push_back({obs,ret,exp!=0});
                }
            }
            h.at=asof;
        }
        known=h.known;return h.rows;
    }
    bool empirical_model_active(const std::string& key,uint64_t asof) override {
        bool known=false;
        const auto rows=history(key,asof,known);
        if(!known || rows.size()<6)return false;
        const auto acct=account();
        const auto funds=native_trading::paper_funds(acct);
        if(!funds.known || funds.available<=0)return false;
        native_trading::PaperFees fees;
        native_trading::PolicyInput p;
        p.available_funds=funds.available;
        p.price=100.0;
        p.exit_price=100.0;
        p.lot_size=25;
        p.available_depth=10000;
        p.asof_ms=asof;
        p.account_known=true;
        p.quote_valid=true;
        p.entry_fee_per_order=fees.fixed();
        p.exit_fee_per_order=fees.fixed();
        p.per_unit_entry_fee_rate=fees.unit_rate(true);
        p.per_unit_exit_fee_rate=fees.unit_rate(false);
        for(const auto& s:rows)p.history.push_back({s.observed_ms,s.gross_fraction*p.price,true});
        return native_trading::validate_empirical_model(p).activated;
    }
    bool journal(const std::string& id,const std::string& symbol,const std::string& action,const std::string& why,const std::string& snapshot,double commitment) override {
        const bool ok=db_->log_decision_journal_record(id,"native-paper-session",HERMES_BUILD_GIT_SHA,"adaptive-paper-v1",symbol,action,0,commitment,why,snapshot);
        if(!ok)std::cerr<<"[NativePaper] Decision journal unavailable; proposal refused.\n";
        return ok;
    }
    bool open(const native_trading::PaperEntry& e,std::string& why) override {
        const bool ok=db_->native_open_long_option(e,why);invalidate();return ok;
    }
    bool close(const std::string& id,double bid,uint64_t source,uint64_t now,double cost,std::string& why) override {
        const bool ok=db_->native_close_long_option(id,bid,source,now,cost,why);invalidate();return ok;
    }
};
}
void start_native_paper_runtime(std::shared_ptr<RoadmapDbClient> db) {
    std::thread([db=std::move(db)] {
        using namespace native_trading;
        OptionTickReceiver receiver;receiver.start_receiver();
        const std::vector<std::string> references{"NSE_INDEX|Nifty 50","NSE_INDEX|Nifty Bank","BSE_INDEX|SENSEX"};
        BrokerFeedSupervisor supervisor(db,receiver,references);
        DbPaperStore store(db);NativePaperEngine engine(store);ContractCatalog catalog;
        std::map<std::string,std::pair<double,uint64_t>> spots;
        std::map<std::string,uint64_t> last_entry_eval,last_position_eval;
        std::map<std::string,uint64_t> last_option_capture;
        const bool capture_enabled=EnvLoader::get("NATIVE_OPTION_QUOTE_CAPTURE","0")=="1";
        std::unique_ptr<OptionCaptureSink> option_capture;
        if(capture_enabled)option_capture=std::make_unique<OptionCaptureSink>(db);
        const auto path=EnvLoader::get("NATIVE_CONTRACT_CATALOG","data/native_contracts.tsv");
        const auto settlement_path=EnvLoader::get("NATIVE_SETTLEMENT_CATALOG","data/native_settlements.tsv");
        SettlementObservations settlements;
        // Feed capacity/poll intervals are technical constraints, never risk percentages
        // or monetary trade limits. Pending positions are pinned before discovery.
        const auto capacity=static_cast<size_t>(std::clamp(EnvLoader::get_int("NATIVE_FEED_CAPACITY",128),4,1500));
        uint64_t next_selection=0,last_monitor=0,next_settlement=0;
        std::string last_catalog_error;
        std::string last_settlement_error;
        std::map<std::string,std::string> settlement_reason;
        supervisor.start();
        std::cout<<"[NativePaper] PAPER only; authoritative contracts, wallet-based allocation, empirical evidence; no validated profit claim.\n";
        while(true) {
            try {
                const auto now=clock_ms();
                if(now>=next_selection) {
                    std::string error;
                    const bool loaded=catalog.load_tsv(path,now,error);
                    if(!loaded && error!=last_catalog_error)std::cerr<<"[NativePaper] CONTRACT_CATALOG_UNAVAILABLE: "<<error<<"\n";
                    last_catalog_error=loaded?"":error;
                    std::map<std::string,double> valid_spots;
                    for(const auto& [key,value]:spots)if(value.second<=now && now-value.second<=10000)valid_spots[key]=value.first;
                    std::set<std::string> keys(references.begin(),references.end());
                    bool positions_known=false;auto positions=store.positions(positions_known);
                    if(positions_known)for(const auto& p:positions) {
                        const auto start=p.instrument.rfind(" (");
                        if(start!=std::string::npos && p.instrument.ends_with(')')) {
                            const auto key=p.instrument.substr(start+2,p.instrument.size()-start-3);
                            if(key.rfind("NSE_FO|",0)==0||key.rfind("BSE_FO|",0)==0)keys.insert(key);
                        }
                    }
                    const auto today=utc_datetime(now+19800000ULL).substr(0,10);
                    if(loaded)for(const auto& c:catalog.subscriptions("upstox",valid_spots,today,capacity)) {
                        if(keys.size()>=capacity)break;
                        keys.insert(c.provider_key);
                    }
                    // If pending positions exceed transport capacity, keep all their keys;
                    // do not silently unsubscribe an exposure to make room for exploration.
                    supervisor.set_upstox_symbols({keys.begin(),keys.end()});
                    next_selection=now+60000;
                }
                const bool market_open=hermes::MarketCalendar::is_trading_day(now) &&
                    hermes::MarketCalendar::get_session_phase(now)==hermes::SessionPhase::MARKET_OPEN;
                auto status=supervisor.get_status();
                SessionContext ctx{now,market_open,status.is_paper_trading_active && status.active_provider=="upstox"};
                bool known_positions=false;std::set<std::string> position_keys;
                for(const auto& p:store.positions(known_positions)) {
                    const auto start=p.instrument.rfind(" (");
                    if(start!=std::string::npos && p.instrument.ends_with(')'))position_keys.insert(p.instrument.substr(start+2,p.instrument.size()-start-3));
                    else position_keys.insert(p.instrument);
                }
                std::vector<CanonicalOptionTick> batch;
                CanonicalOptionTick t;
                while(batch.size()<2048 && receiver.get_latest_tick(t))batch.push_back(t);
                std::map<std::string,CanonicalOptionTick> latest;
                for(const auto& quote:batch){auto it=latest.find(quote.instrument_key);if(it==latest.end()||quote.timestamp_ms>=it->second.timestamp_ms)latest[quote.instrument_key]=quote;}
                batch.clear();for(auto& [key,quote]:latest){(void)key;batch.push_back(std::move(quote));}
                const auto free=paper_funds(store.account());
                // Reference events first (source ordering retained). Then price candidates
                // by observed execution drag, NOT hardcoded instrument names or trade caps.
                auto rank=[&](const CanonicalOptionTick& q) {
                    if(!reference(q.instrument_key).empty())return std::tuple{0,0.0,q.timestamp_ms};
                    const auto* c=catalog.find("upstox",q.instrument_key);
                    double drag=std::numeric_limits<double>::infinity();
                    bool affordable=false;
                    if(c && std::isfinite(q.ask_price) && std::isfinite(q.bid_price) && q.ask_price>0 && q.bid_price>0 && q.ask_price>=q.bid_price && c->lot_size>0) {
                        PaperFees f;if(q.instrument_key.rfind("BSE_FO|",0)==0)f.exchange_rate=.000325;
                        drag=(q.ask_price-q.bid_price+(f.order(q.ask_price,c->lot_size,true)+f.order(q.bid_price,c->lot_size,false))/c->lot_size)/q.ask_price;
                        if(!std::isfinite(drag))drag=std::numeric_limits<double>::infinity();
                        const double commitment=q.ask_price*c->lot_size+f.order(q.ask_price,c->lot_size,true)+f.order(q.ask_price,c->lot_size,false);
                        affordable=free.known && commitment<free.available && q.ask_qty>=c->lot_size &&
                            q.is_real_data && std::isfinite(q.ltp) && q.ltp>0 && q.timestamp_ms &&
                            q.timestamp_ms<=now && now-q.timestamp_ms<=10000;
                    }
                    return std::tuple{affordable?1:2,drag,q.timestamp_ms};
                };
                std::stable_sort(batch.begin(),batch.end(),[&](const auto& a,const auto& b){return rank(a)<rank(b);});
                for(auto& quote:batch) {
                    // Observe wall time AT authorization, not at the start of a slow batch.
                    ctx.asof_ms=clock_ms();
                    ctx.session_open=hermes::MarketCalendar::is_trading_day(ctx.asof_ms) &&
                        hermes::MarketCalendar::get_session_phase(ctx.asof_ms)==hermes::SessionPhase::MARKET_OPEN;
                    const auto name=reference(quote.instrument_key);
                    if(!name.empty() && quote.is_real_data && std::isfinite(quote.ltp) && quote.ltp>0 &&
                       quote.timestamp_ms && quote.timestamp_ms<=ctx.asof_ms && ctx.asof_ms-quote.timestamp_ms<=10000)
                        spots[name]={quote.ltp,quote.timestamp_ms};
                    const auto* contract=catalog.find("upstox",quote.instrument_key);
                    // Revalidate master provenance/age on every decision, even between reloads.
                    if(contract && (contract->catalog_asof_ms>ctx.asof_ms || ctx.asof_ms-contract->catalog_asof_ms>ContractCatalog::max_age_ms))contract=nullptr;
                    if(contract) {quote.symbol=contract->symbol;quote.option_type=contract->option_type;quote.strike=contract->strike;}
                    if(option_capture && contract && ctx.asof_ms-last_option_capture[quote.instrument_key]>=1000) {
                        OptionObservation observation;std::string reason;
                        if(resolve_option_observation(quote,contract,ctx.asof_ms,observation,reason)) {
                            if(option_capture->submit(observation))last_option_capture[quote.instrument_key]=ctx.asof_ms;
                            else std::cerr<<"[NativePaper] OPTION_CAPTURE_QUEUE_FULL; sample not stored.\n";
                        }
                    }
                    // Ingest observations independently from bounded DB-backed decisions.
                    ctx.evaluate_entries=false;
                    if(contract) {
                        const auto slot=contract->underlying+"~"+contract->option_type;
                        if(ctx.asof_ms-last_entry_eval[slot]>=1000){ctx.evaluate_entries=true;last_entry_eval[slot]=ctx.asof_ms;}
                    }
                    ctx.evaluate_positions=position_keys.contains(quote.instrument_key) && ctx.asof_ms-last_position_eval[quote.instrument_key]>=250;
                    if(ctx.evaluate_positions)last_position_eval[quote.instrument_key]=ctx.asof_ms;
                    engine.process(quote,contract,ctx);
                }
                if(now-last_monitor>=1000){engine.supervise_unavailable(ctx);last_monitor=now;}
                // Expiry reconciliation is independent of quotes and of the session
                // being open: an expired contract must not stay reserved forever.
                if(now>=next_settlement) {
                    std::string error;
                    if(!settlements.load_tsv(settlement_path,now,error) && error!=last_settlement_error)
                        std::cerr<<"[NativePaper] SETTLEMENT_SOURCE_UNAVAILABLE: "<<error<<"\n";
                    last_settlement_error=error;
                    bool known=false;const auto candidates=db->native_settlement_candidates(now,known);
                    if(known) {
                        const auto today=utc_datetime(now+19800000ULL).substr(0,10);
                        for(const auto& p:candidates) {
                            if(p.expiry>today)continue;
                            const auto* observation=settlements.find(p.provider,p.underlying,p.expiry);
                            if(!observation)continue; // no verified official value: leave OPEN
                            SettlementCosts costs;
                            costs.known=true;
                            costs.exit_cost=p.exit_reserve;
                            costs.model_version=std::string(PaperFees::version)+":reused-exit-reserve;exercise-STT-unverified";
                            const auto assessment=assess_expiry_settlement(p,*observation,costs,now);
                            if(!assessment.ready) {
                                if(settlement_reason[p.id]!=assessment.reason) {
                                    settlement_reason[p.id]=assessment.reason;
                                    std::cerr<<"[NativePaper] SETTLEMENT_WITHHELD "<<p.instrument<<": "<<assessment.reason<<"\n";
                                }
                                continue;
                            }
                            std::string why;
                            if(db->native_settle_long_option(p,assessment,now,why)) {
                                settlement_reason.erase(p.id);
                                std::cout<<"[NativePaper] CASH SETTLED "<<p.instrument<<" payoff="<<assessment.payoff
                                         <<" net="<<assessment.net<<" settlement="<<observation->settlement_price<<"\n";
                            } else if(why!="ALREADY_SETTLED"&&settlement_reason[p.id]!=why) {
                                settlement_reason[p.id]=why;
                                std::cerr<<"[NativePaper] SETTLEMENT_REFUSED "<<p.instrument<<": "<<why<<"\n";
                            }
                        }
                    }
                    next_settlement=now+60000;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }catch(const std::exception&) {
                // Never log credentials/SQL/exception payloads; failed decisions create no fill.
                std::cerr<<"[NativePaper] Runtime operation failed; no substitute data or fallback execution.\n";
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }
    }).detach();
}
