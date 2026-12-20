#include "native_paper_engine.hpp"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <sstream>
#include <iomanip>
namespace native_trading {
namespace {
std::string index_underlying(const std::string& key) {
    if(key=="NSE_INDEX|Nifty 50")return "NIFTY";
    if(key=="NSE_INDEX|Nifty Bank")return "BANKNIFTY";
    if(key=="BSE_INDEX|SENSEX")return "SENSEX";
    return "";
}
std::string dte(const std::string& expiry,uint64_t now) {
    using namespace std::chrono;
    const auto date_text=utc_datetime(now+19800000ULL).substr(0,10);
    auto parse=[](const std::string& s) {return sys_days{year{std::stoi(s.substr(0,4))}/month{static_cast<unsigned>(std::stoi(s.substr(5,2)))}/day{static_cast<unsigned>(std::stoi(s.substr(8,2)))}};};
    try {return "DTE"+std::to_string((parse(expiry)-parse(date_text)).count());}catch(...){return "UNKNOWN";}
}
}
ProcessResult NativePaperEngine::process(const CanonicalOptionTick& t,const Contract* contract,const SessionContext& ctx) {
    ProcessResult result;
    CandidateState state{contract && contract->provider_key==t.instrument_key && contract->provider=="upstox" &&
        contract->catalog_asof_ms && contract->catalog_asof_ms<=ctx.asof_ms &&
        ctx.asof_ms-contract->catalog_asof_ms<=ContractCatalog::max_age_ms,
        ctx.session_open,ctx.asof_ms,10000};
    MicrostructureFeatures feature; // unavailable features remain explicitly unknown
    auto previous=previous_.find(t.instrument_key);
    const bool fresh=t.is_real_data && t.timestamp_ms>0 && t.timestamp_ms<=ctx.asof_ms &&
        ctx.asof_ms-t.timestamp_ms<=state.max_age_ms && std::isfinite(t.ltp) && t.ltp>0;
    const auto underlying=index_underlying(t.instrument_key);
    if(!underlying.empty()) {
        if(fresh) {
            if(previous!=previous_.end() && t.timestamp_ms<=previous->second.timestamp_ms)
                return {"INDEX_REFERENCE_ONLY",0,0};
            std::string regime="UNKNOWN";
            if(previous!=previous_.end() && t.timestamp_ms>previous->second.timestamp_ms &&
               t.timestamp_ms-previous->second.timestamp_ms<=state.max_age_ms)
                regime=t.ltp>previous->second.ltp?"UP":t.ltp<previous->second.ltp?"DOWN":"FLAT";
            regimes_[underlying]={t.timestamp_ms,regime,previous!=previous_.end()?previous->second.ltp:0,t.ltp};
            previous_[t.instrument_key]=t;
        }
        result.reason="INDEX_REFERENCE_ONLY";
        // Reference quotes are context, not option proposals; no synthetic decision/fill.
        return result;
    }
    if(previous!=previous_.end() && t.timestamp_ms && t.timestamp_ms<=previous->second.timestamp_ms)
        return {"DUPLICATE_OR_OUT_OF_ORDER_QUOTE",0,0};
    const std::string uid="native-decision-"+std::to_string(ctx.asof_ms)+"-"+std::to_string(++sequence_);
    auto record=[&](const std::string& action,const std::string& why,const std::string& detail="{}",double commitment=0) {
        const auto journal_id=action=="ENTRY_PROPOSAL"?"native-proposal-"+t.instrument_key+"-"+std::to_string(t.timestamp_ms):uid+"-"+std::to_string(++sequence_);
        return store_.journal(journal_id,t.symbol,action,why,
            decision_snapshot(t,feature,state,why,detail),commitment);
    };
    const bool book=fresh && std::isfinite(t.bid_price) && std::isfinite(t.ask_price) &&
        t.bid_price>0 && t.ask_price>=t.bid_price && t.bid_qty>0 && t.ask_qty>0;
    if(book && previous!=previous_.end() && previous->second.bid_qty>0 && previous->second.ask_qty>0 &&
       std::isfinite(previous->second.bid_price) && previous->second.bid_price>0 &&
       std::isfinite(previous->second.ask_price) && previous->second.ask_price>=previous->second.bid_price &&
       previous->second.timestamp_ms<t.timestamp_ms && t.timestamp_ms-previous->second.timestamp_ms<=state.max_age_ms) {
        const auto& p=previous->second;
        feature.order_flow_imbalance=(t.bid_price>=p.bid_price?static_cast<double>(t.bid_qty):0)-
            (t.bid_price<=p.bid_price?static_cast<double>(p.bid_qty):0)-
            (t.ask_price<=p.ask_price?static_cast<double>(t.ask_qty):0)+
            (t.ask_price>=p.ask_price?static_cast<double>(p.ask_qty):0);
        feature.ofi_available=true;
    }
    PaperFees fees;
    if(t.instrument_key.rfind("BSE_FO|",0)==0)fees.exchange_rate=0.000325;

    // Manage the existing position FIRST, independently of new-entry evidence/gates.
    bool positions_known=false;
    auto positions=store_.positions(positions_known);
    if(!positions_known) {record("NO_TRADE","POSITION_STATE_UNKNOWN");return {"POSITION_STATE_UNKNOWN",0,0};}
    auto account=store_.account();
    // Path accumulation uses the same executable mark and the same ordering rules.
    // It runs before any evaluation throttle so excursion evidence is not lost when
    // entries are being skipped; it needs the owner position to attribute the mark.
    const PaperPosition* owner=nullptr;
    {
        const auto suffix=" ("+t.instrument_key+")";
        for(const auto& candidate:positions) {
            const bool match=candidate.provider_key.empty()
                ? (candidate.instrument==t.instrument_key || candidate.instrument.ends_with(suffix))
                : (candidate.provider_key==t.instrument_key);
            if(match){owner=&candidate;break;}
        }
    }
    PathState path;
    if(owner) {
        bool accepted=false;
        const auto prior=paths_.find(owner->id);
        const auto updated=observe_path(prior==paths_.end()?PathState{}:prior->second,t.bid_price,
            t.timestamp_ms,ctx.asof_ms,book && ctx.session_open && ctx.feed_active,state.max_age_ms,accepted);
        if(accepted){paths_[owner->id]=updated;path=updated;}
        else if(prior!=paths_.end())path=prior->second;
    }
    if(book && previous!=previous_.end() && previous->second.bid_price>0 &&
        std::isfinite(previous->second.bid_price) && t.timestamp_ms>previous->second.timestamp_ms) {
        // Real, already-observed same-contract quote increments. Converted to whole-
        // position incremental liquidation cash below, never claimed as an OOS model.
        // Each increment keeps the path state it was observed in, so continuation can
        // be conditioned on like-for-like market history.
        auto& history=increments_[t.instrument_key];
        if(t.timestamp_ms-previous->second.timestamp_ms>state.max_age_ms)history.clear();
        else history.push_back({{t.timestamp_ms,t.bid_price/previous->second.bid_price-1.0,true},path});
        if(history.size()>4096)history.pop_front(); // bounded observation storage
    }
    if(fresh)previous_[t.instrument_key]=t;
    if(!ctx.evaluate_entries && !ctx.evaluate_positions)return {"OBSERVED_QUOTE_ONLY",0,0};
    bool same_context_open=false;
    int available_exit_depth=t.bid_qty;
    for(const auto& p:positions) {
        const auto suffix=" ("+t.instrument_key+")";
        if(!p.provider_key.empty()) {if(p.provider!="upstox"||p.provider_key!=t.instrument_key)continue;}
        else if(p.instrument!=t.instrument_key && !p.instrument.ends_with(suffix))continue;
        same_context_open=true;
        if(!ctx.evaluate_positions)continue;
        unavailable_.erase(p.id);
        if(!book || !ctx.session_open || !ctx.feed_active) {
            record("POSITION_UNKNOWN","EXECUTABLE_LIQUIDATION_UNAVAILABLE");continue;
        }
        ContinuationInput ci;
        ci.immediate_exit_value=p.quantity*t.bid_price-fees.order(t.bid_price,p.quantity,false);
        ci.asof_ms=ctx.asof_ms;ci.quote_valid=true;ci.exposure_feasible=account.known &&
            std::isfinite(account.deposit+account.realised_net) && account.deposit+account.realised_net>=account.committed;
        ci.path_conditioned=true;
        const auto own=paths_.find(p.id);
        if(own!=paths_.end())ci.current_path=own->second;
        for(const auto& s:increments_[t.instrument_key]) {
            ci.incremental_outcomes.push_back({s.sample.observed_at_ms,
                p.quantity*t.bid_price*s.sample.net_return_per_unit*(1.0-fees.unit_rate(false)),true});
            ci.sample_paths.push_back(s.path);
        }
        const auto assessment=assess_continuation(ci);
        const std::string action=assessment.action==PositionAction::Hold?"HOLD":assessment.action==PositionAction::Exit?"EXIT_PROPOSAL":"POSITION_UNKNOWN";
        // Observable path evidence: excursions and elapsed time are measurements of
        // observed executable marks, and are reported as null when unavailable rather
        // than as a zero that would look like a flat path.
        const auto path_summary=summarize_path(ci.current_path);
        std::ostringstream pd;pd<<std::setprecision(17)<<"{\"position_id\":"<<json_string(p.id)
            <<",\"path_known\":"<<(path_summary.known?"true":"false")
            <<",\"observations\":"<<path_summary.observations
            <<",\"elapsed_ms\":"<<path_summary.elapsed_ms
            <<",\"entry_mark\":"<<(ci.current_path.seen?std::to_string(ci.current_path.entry_mark):"null")
            <<",\"mfe\":"<<(ci.current_path.seen?std::to_string(ci.current_path.mfe):"null")
            <<",\"mae\":"<<(ci.current_path.seen?std::to_string(ci.current_path.mae):"null")
            <<",\"gain_from_entry\":"<<(path_summary.known?std::to_string(path_summary.gain_from_entry):"null")
            <<",\"drawdown_from_mfe\":"<<(path_summary.known?std::to_string(path_summary.drawdown_from_mfe):"null")
            <<",\"mfe_gain\":"<<(path_summary.known?std::to_string(path_summary.mfe_gain):"null")
            <<",\"mae_loss\":"<<(path_summary.known?std::to_string(path_summary.mae_loss):"null")
            <<",\"kernel\":"<<json_string(PathKernel::version)
            <<",\"conditioning\":"<<json_string(assessment.reason.find("PATH_WEIGHTED")!=std::string::npos?"path-weighted":
                assessment.reason.find("PATH_UNMATCHED")!=std::string::npos?"unmatched-fallback":"unavailable")
            <<",\"immediate_exit_value\":"<<ci.immediate_exit_value
            <<",\"expected_incremental_net\":"<<(assessment.action==PositionAction::Unknown?"null":std::to_string(assessment.expected_incremental_net))
            <<",\"samples\":"<<ci.incremental_outcomes.size()<<"}";
        if(!record(action,assessment.reason,pd.str()))return {"JOURNAL_UNAVAILABLE",0,0};
        if(assessment.action==PositionAction::Exit) {
            if(available_exit_depth<p.quantity){record("POSITION_UNKNOWN","EXIT_DEPTH_INSUFFICIENT");continue;}
            std::string why;
            if(store_.close(p.id,t.bid_price,t.timestamp_ms,ctx.asof_ms,fees.order(t.bid_price,p.quantity,false),why)) {
                available_exit_depth-=p.quantity;++result.exits;record("EXIT_FILLED",why);
                paths_.erase(p.id);   // a closed position has no live path to condition on
            }else record("POSITION_UNKNOWN",why);
        }
    }
    // Never close and immediately reopen on the same observation.
    if(result.exits){result.reason="PAPER_CLOSED";return result;}
    if(!ctx.evaluate_entries)return {"POSITION_SUPERVISION_ONLY",0,0};
    result.reason=candidate_data_status(t,state);
    if(result.reason!="DATA_READY") {record("NO_TRADE",result.reason);return result;}
    if(!ctx.feed_active) {result.reason="FEED_NOT_ACTIVE";record("NO_TRADE",result.reason);return result;}
    if(contract->instrument_type!="OPTION") {
        result.reason="PAYOFF_MARGIN_MODEL_UNSUPPORTED";record("NO_TRADE",result.reason);return result;
    }
    const auto funds=paper_funds(account);
    if(!funds.known||funds.available<=0){result.reason=funds.reason;record("NO_TRADE",result.reason);return result;}
    auto regime=regimes_.find(contract->underlying);
    if(regime==regimes_.end() || regime->second.source_ms>ctx.asof_ms || ctx.asof_ms-regime->second.source_ms>state.max_age_ms) {
        result.reason="REFERENCE_MARKET_STATE_UNKNOWN";record("NO_TRADE",result.reason);return result;
    }
    const auto context=contract->underlying+"~"+contract->option_type+"~"+regime->second.direction+"~"+dte(contract->expiry,ctx.asof_ms);
    bool history_known=false;const auto history=store_.history(context,ctx.asof_ms,history_known);
    if(!history_known){result.reason="HISTORY_READ_UNAVAILABLE";record("NO_TRADE",result.reason);return result;}
    // Avoid repeated unresolved experiments for one market/right/expiry context;
    // this is experiment idempotence, not a global fixed open-position limit.
    for(const auto& p:positions)if(p.context_key==context)same_context_open=true;
    if(same_context_open){result.reason="UNRESOLVED_CONTEXT_EXPOSURE";record("NO_TRADE",result.reason);return result;}
    PolicyInput input;
    input.available_funds=funds.available;input.account_known=true;input.quote_valid=true;
    input.model_validated=store_.empirical_model_active(context,ctx.asof_ms);
    input.price=t.ask_price;input.exit_price=t.ask_price;input.lot_size=contract->lot_size;
    input.available_depth=t.ask_qty;input.asof_ms=ctx.asof_ms;
    input.exploration_cooldown_ms=1800000; // 30m cooldown allows re-exploration after early losses
    input.entry_fee_per_order=fees.fixed();input.exit_fee_per_order=fees.fixed();
    input.per_unit_entry_fee_rate=fees.unit_rate(true);input.per_unit_exit_fee_rate=fees.unit_rate(false);
    input.exploration_allowed=(regime->second.direction=="UP" && contract->option_type=="CE") ||
        (regime->second.direction=="DOWN" && contract->option_type=="PE");
    for(const auto& s:history)input.history.push_back({s.observed_ms,s.gross_fraction*t.ask_price,true});
    const auto allocation=allocate(input);
    std::ostringstream detail;detail<<std::setprecision(17)<<"{\"model\":\"empirical-log-v1\",\"context\":"<<json_string(context)
        <<",\"position_id\":"<<json_string("native-paper-"+t.instrument_key+"-"+std::to_string(t.timestamp_ms))
        <<",\"contract\":{\"provider\":"<<json_string(contract->provider)<<",\"provider_key\":"<<json_string(contract->provider_key)
        <<",\"underlying\":"<<json_string(contract->underlying)<<",\"expiry\":"<<json_string(contract->expiry)
        <<",\"right\":"<<json_string(contract->option_type)<<",\"strike\":"<<contract->strike<<",\"lot_size\":"<<contract->lot_size
        <<",\"tick_size_provider_units\":"<<contract->tick_size<<",\"catalog_asof_ms\":"<<contract->catalog_asof_ms<<"}"
        <<",\"reference\":{\"source_ms\":"<<regime->second.source_ms<<",\"previous\":"<<regime->second.previous
        <<",\"current\":"<<regime->second.current<<",\"direction\":"<<json_string(regime->second.direction)<<"}"
        <<",\"fees_version\":"<<json_string(PaperFees::version)<<",\"exploratory\":"<<(allocation.exploratory?"true":"false")
        <<",\"model_activated\":"<<(input.model_validated?"true":"false")
        <<",\"exploratory_history_samples\":"<<std::count_if(history.begin(),history.end(),[](const auto& s){return s.exploratory;})
        <<",\"quantity\":"<<allocation.quantity<<",\"available_funds\":"<<funds.available
        <<",\"commitment\":"<<allocation.commitment<<",\"history_samples\":"<<history.size()
        <<",\"expected_net\":"<<(history.empty()?"null":std::to_string(allocation.expected_net))
        <<",\"uncertainty\":"<<(history.size()<2?"null":std::to_string(allocation.uncertainty))<<"}";
    result.reason=allocation.reason;
    if(!record(allocation.approved?"ENTRY_PROPOSAL":"NO_TRADE",result.reason,detail.str(),allocation.commitment))return {"JOURNAL_UNAVAILABLE",0,0};
    if(!allocation.approved)return result;
    PaperEntry entry;
    entry.id="native-paper-"+t.instrument_key+"-"+std::to_string(t.timestamp_ms);
    entry.instrument=t.symbol+" ("+t.instrument_key+")";entry.underlying=contract->underlying;
    entry.expiry=contract->expiry;entry.option_type=contract->option_type;entry.lot_size=contract->lot_size;
    entry.quantity=allocation.quantity;entry.price=t.ask_price;entry.entry_cost=fees.order(t.ask_price,entry.quantity,true);
    entry.exit_reserve=fees.order(t.ask_price,entry.quantity,false);
    entry.source_ms=t.timestamp_ms;entry.asof_ms=ctx.asof_ms;entry.metadata_known=true;
    entry.exploratory=allocation.exploratory;entry.context_key=context;
    std::string why;
    if(store_.open(entry,why)){
        ++result.entries;result.reason="PAPER_FILLED";
        // Seed the path from the mark we actually filled against, so "distance from
        // entry" is measured against what a close would have realised at entry time.
        bool accepted=false;
        const auto seeded=observe_path(PathState{},t.bid_price,t.timestamp_ms,ctx.asof_ms,book,state.max_age_ms,accepted);
        if(accepted)paths_[entry.id]=seeded;
        record("BUY_"+entry.option_type,why,detail.str(),allocation.commitment);
    }
    else {result.reason=why;record("NO_TRADE",why,detail.str());}
    return result;
}

void NativePaperEngine::supervise_unavailable(const SessionContext& ctx) {
    bool known=false;const auto positions=store_.positions(known);
    if(!known)return; // store errors are reported by the adapter; no invented position
    std::map<std::string,std::string> current;
    for(const auto& p:positions) {
        const auto start=p.instrument.rfind(" (");
        const auto key=start!=std::string::npos && p.instrument.ends_with(')')?
            p.instrument.substr(start+2,p.instrument.size()-start-3):p.instrument;
        auto it=previous_.find(key);
        const bool fresh=it!=previous_.end() && it->second.timestamp_ms &&
            it->second.timestamp_ms<=ctx.asof_ms && ctx.asof_ms-it->second.timestamp_ms<=10000;
        if(fresh && ctx.feed_active && ctx.session_open)continue;
        const std::string why=!ctx.session_open?"SESSION_CLOSED_CARRY_UNRESOLVED":!ctx.feed_active?
            "FEED_UNAVAILABLE_POSITION_UNRESOLVED":"POSITION_QUOTE_STALE_OR_MISSING";
        current[p.id]=why;
        if(unavailable_[p.id]==why)continue;
        CanonicalOptionTick tick;if(it!=previous_.end())tick=it->second;
        tick.instrument_key=key;
        CandidateState state{true,ctx.session_open,ctx.asof_ms,10000};
        const auto snapshot=decision_snapshot(tick,{},state,why,"{\"position_id\":"+json_string(p.id)+"}");
        const auto id="native-monitor-"+std::to_string(ctx.asof_ms)+"-"+std::to_string(++sequence_);
        if(!store_.journal(id,p.instrument,"POSITION_UNKNOWN",why,snapshot))current.erase(p.id);
    }
    unavailable_=std::move(current);
}
}
