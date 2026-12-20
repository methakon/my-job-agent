#include "db_client.hpp"
#include "engine/decision_context.hpp"
#include "engine/market_calendar.hpp"
#include "engine/paper_settlement.hpp"
#include <chrono>
#include <cmath>
#include <cctype>
#include <iomanip>
#include <locale>
#include <sstream>
#include <limits>
#include <algorithm>
#include <stdexcept>

namespace {
uint64_t current_ms(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
bool session_open(uint64_t now){return hermes::MarketCalendar::is_trading_day(now)&&hermes::MarketCalendar::get_session_phase(now)==hermes::SessionPhase::MARKET_OPEN;}
using Result=std::unique_ptr<MYSQL_RES,decltype(&mysql_free_result)>;
Result select_rows(MYSQL* c,const std::string& sql) {
    if(mysql_query(c,sql.c_str()))return {nullptr,mysql_free_result};
    return {mysql_store_result(c),mysql_free_result};
}
std::string quoted(MYSQL* c,const std::string& s) {
    std::string out(s.size()*2+1,'\0');
    out.resize(mysql_real_escape_string(c,out.data(),s.data(),s.size()));return "'"+out+"'";
}
struct ConnectionLease {
    std::shared_ptr<MySQLConnectionPool> pool;
    MYSQL* conn=nullptr;
    std::string prior_zone;
    explicit ConnectionLease(std::shared_ptr<MySQLConnectionPool> p):pool(std::move(p)),conn(pool->acquire()) {
        if(!conn)return;
        auto rows=select_rows(conn,"SELECT @@session.time_zone");
        MYSQL_ROW row=rows?mysql_fetch_row(rows.get()):nullptr;
        if(row && row[0])prior_zone=row[0];
        rows.reset();
        // TIMESTAMP reads/writes use UTC on THIS lease only. Restore before pooling;
        // never mutate another connection's convention or depend on named TZ tables.
        if(prior_zone.empty() || mysql_query(conn,"SET time_zone='+00:00'")) {
            pool->release(conn);conn=nullptr;
        }
    }
    ~ConnectionLease(){if(conn){mysql_query(conn,("SET time_zone="+quoted(conn,prior_zone)).c_str());pool->release(conn);}}
};
struct NativeTransaction {
    MYSQL* conn;bool started,committed=false;
    explicit NativeTransaction(MYSQL* c):conn(c),started(mysql_query(c,"START TRANSACTION")==0){}
    ~NativeTransaction(){if(started&&!committed)mysql_query(conn,"ROLLBACK");}
    bool commit(){if(!started)return false;committed=mysql_query(conn,"COMMIT")==0;return committed;}
};
std::string number(double n){std::ostringstream s;s.imbue(std::locale::classic());s<<std::setprecision(17)<<n;return s.str();}
double numeric(const char* s){if(!s)throw std::runtime_error("missing numeric");size_t used=0;double n=std::stod(s,&used);if(used!=std::string(s).size()||!std::isfinite(n))throw std::runtime_error("invalid numeric");return n;}
native_trading::PaperFees instrument_fees(const std::string& instrument) {
    native_trading::PaperFees f;
    if(instrument.find("(BSE_FO|")!=std::string::npos || instrument.rfind("BSE_FO|",0)==0)f.exchange_rate=.000325;
    return f;
}
native_trading::PaperAccount account_rows(MYSQL* c,const std::string& portfolios,const std::string& trades,bool lock) {
    native_trading::PaperAccount a;
    auto r=select_rows(c,"SELECT capital,netPnl,autoTradeEnabled,executionMode FROM "+portfolios+" WHERE id='cpp-portfolio-v1'"+(lock?" FOR UPDATE":""));
    if(!r)return a;
    MYSQL_ROW row=mysql_fetch_row(r.get());if(!row)return a;
    try{a.deposit=numeric(row[0]);a.realised_net=numeric(row[1]);a.enabled=numeric(row[2])==1;a.mode=row[3]?row[3]:"";}catch(...){return {};}
    r.reset();
    const auto nse=instrument_fees("NSE_FO|");const auto bse=instrument_fees("BSE_FO|");
    // cost on OPEN rows is entry charges only. A modeled exit-fee reservation is
    // reconstructed under this version's immutable fee assumptions, not realised.
    const auto reserve="CASE WHEN algoSource LIKE 'NativeAdaptivePaper:v1:%' THEN "+number(nse.fixed())+
        "+quantity*entryPrice*(CASE WHEN INSTR(instrument,'(BSE_FO|')>0 THEN "+number(bse.unit_rate(false))+" ELSE "+number(nse.unit_rate(false))+" END) ELSE 0 END";
    auto p=select_rows(c,"SELECT IFNULL(SUM(quantity*entryPrice+cost+"+reserve+"),0),"
        "IFNULL(SUM(side IS NULL OR side<>'BUY' OR quantity IS NULL OR quantity<=0 OR entryPrice IS NULL OR entryPrice<=0 OR cost IS NULL OR cost<0),0) FROM "+trades+" WHERE status='OPEN'");
    if(!p)return {};
    row=mysql_fetch_row(p.get());if(!row)return {};
    try{a.committed=numeric(row[0]);if(numeric(row[1])!=0)return {};a.known=true;}catch(...){return {};}
    return a;
}
std::string algo(const native_trading::PaperEntry& e){return "NativeAdaptivePaper:v1:"+e.context_key+":"+(e.exploratory?"EXPLORATORY":"EMPIRICAL");}
// closedAt is a second-resolution datetime in the existing schema. A close recorded
// in second S can only be known at S.999, so history admits outcomes from STRICTLY
// earlier seconds than the decision. This loses at most one second of freshness and
// never lets a decision see an outcome that had not yet completed.
std::string availability_cutoff(uint64_t asof_ms) {
    const auto text=native_trading::utc_datetime(asof_ms);
    return text.size()>=19?text.substr(0,19):std::string();
}
std::string second_stamp(uint64_t ms) {
    const auto text=native_trading::utc_datetime(ms);
    return text.size()>=19?text.substr(0,19):std::string();
}
bool context_ok(const std::string& c) {
    if(c.empty()||c.size()>30)return false;
    for(unsigned char ch:c)if(!std::isalnum(ch)&&ch!='~'&&ch!='_'&&ch!='-')return false;
    return true;
}
// The exchange that cash-settles the contract is identified by the immutable
// provider key, not by the quote vendor that delivered the ticks.
std::string exchange_of(const std::string& provider_key) {
    if(provider_key.rfind("NSE_FO|",0)==0)return "nse";
    if(provider_key.rfind("BSE_FO|",0)==0)return "bse";
    return "";
}
}
native_trading::PaperAccount RoadmapDbClient::native_paper_account(){
    ConnectionLease lease(pool_);if(!lease.conn)return {};return account_rows(lease.conn,portfolios_table(),trade_reports_table(),false);
}
std::vector<native_trading::PaperPosition> RoadmapDbClient::native_open_positions(bool& known){
    known=false;std::vector<native_trading::PaperPosition> out;ConnectionLease lease(pool_);if(!lease.conn)return out;
    auto rows=select_rows(lease.conn,"SELECT id,instrument,quantity,entryPrice,cost,"
        "TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',orderedAt) DIV 1000,"
        "SUBSTRING_INDEX(SUBSTRING_INDEX(algoSource,':',3),':',-1) FROM "+trade_reports_table()+
        " WHERE status='OPEN' AND side='BUY' AND executionMode='PAPER' AND algoSource LIKE 'NativeAdaptivePaper:v1:%'");
    if(!rows)return out;
    try{MYSQL_ROW r;while((r=mysql_fetch_row(rows.get()))){
        if(!r[0]||!r[1]||!r[6])return {};
        const double qty=numeric(r[2]),time=numeric(r[5]),entry=numeric(r[3]),cost=numeric(r[4]);
        if(qty<=0||qty>std::numeric_limits<int>::max()||std::floor(qty)!=qty||time<=0||entry<=0||cost<0)return {};
        const int q=static_cast<int>(qty);const std::string context=r[6];
        out.push_back({r[0],r[1],context.substr(0,context.find('~')),q,entry,cost,static_cast<uint64_t>(time),context,instrument_fees(r[1]).order(entry,q,false)});
    }}catch(...){return {};}
    known=true;return out;
}
std::vector<native_trading::HistoricalReturn> RoadmapDbClient::native_closed_returns(const std::string& context,uint64_t asof,bool& known){
    known=false;std::vector<native_trading::HistoricalReturn> out;
    const auto cutoff=availability_cutoff(asof);if(cutoff.empty())return out;
    ConnectionLease lease(pool_);if(!lease.conn)return out;
    // Availability cutoff is close/decision time, NOT the older quote's source time.
    // Gross premium returns are used with today's separately modeled charges ONCE.
    auto rows=select_rows(lease.conn,"SELECT TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',closedAt) DIV 1000,"
        "(exitPrice-entryPrice)/entryPrice,algoSource FROM "+trade_reports_table()+
        " WHERE status='CLOSED' AND side='BUY' AND executionMode='PAPER' AND quantity>0 AND entryPrice>0"
        " AND algoSource IN ("+quoted(lease.conn,"NativeAdaptivePaper:v1:"+context+":EXPLORATORY")+","+
        quoted(lease.conn,"NativeAdaptivePaper:v1:"+context+":EMPIRICAL")+") AND closedAt<"+quoted(lease.conn,cutoff)+
        " ORDER BY closedAt DESC LIMIT 4096");
    if(!rows)return out;
    try{MYSQL_ROW r;while((r=mysql_fetch_row(rows.get()))){
        const double time=numeric(r[0]);if(time<=0||time>static_cast<double>(asof))return {};
        out.push_back({static_cast<uint64_t>(time),numeric(r[1]),r[2]&&std::string(r[2]).find(":EXPLORATORY")!=std::string::npos});
    }}catch(...){return {};}
    known=true;return out;
}
bool RoadmapDbClient::native_open_long_option(const native_trading::PaperEntry& e,std::string& reason){
    reason="ACCOUNT_STATE_UNKNOWN";ConnectionLease lease(pool_);if(!lease.conn)return false;
    NativeTransaction tx(lease.conn);if(!tx.started){reason="TRANSACTION_UNAVAILABLE";return false;}
    const auto a=account_rows(lease.conn,portfolios_table(),trade_reports_table(),true);
    auto checked=e;checked.asof_ms=current_ms();checked.exit_reserve=instrument_fees(e.instrument).order(e.price,e.quantity,false);
    reason=native_trading::paper_entry_status(checked,a);if(reason!="ENTRY_READY")return false;
    if(!context_ok(e.context_key)){reason="CONTEXT_INVALID";return false;}
    const auto stamp=native_trading::utc_datetime(e.source_ms);
    // The wallet row serializes native writers; duplicate events never replace a fill.
    auto duplicate=select_rows(lease.conn,"SELECT id FROM "+trade_reports_table()+" WHERE id="+quoted(lease.conn,e.id)+
        " OR (instrument="+quoted(lease.conn,e.instrument)+" AND signal_timestamp="+quoted(lease.conn,stamp)+
        " AND executionMode='PAPER' AND algoSource="+quoted(lease.conn,algo(e))+") LIMIT 1");
    if(!duplicate){reason="IDEMPOTENCY_READ_FAILED";return false;}
    if(mysql_num_rows(duplicate.get())){reason="DUPLICATE_PROPOSAL";return false;}duplicate.reset();
    // One unresolved experiment per market-context. Enforced under the SAME lock as
    // the wallet, because two engines can pass an in-memory snapshot check.
    auto same_context=select_rows(lease.conn,"SELECT id FROM "+trade_reports_table()+" WHERE status='OPEN'"
        " AND executionMode='PAPER' AND algoSource LIKE "+quoted(lease.conn,"NativeAdaptivePaper:v1:"+e.context_key+":%")+" LIMIT 1");
    if(!same_context){reason="CONTEXT_READ_FAILED";return false;}
    if(mysql_num_rows(same_context.get())){reason="UNRESOLVED_CONTEXT_EXPOSURE";return false;}same_context.reset();
    // Remote I/O may have stalled. Recheck source freshness and the venue session
    // at the WRITE boundary, never against an earlier loop/batch timestamp.
    checked.asof_ms=current_ms();
    reason=native_trading::paper_entry_status(checked,a);if(reason!="ENTRY_READY")return false;
    if(!session_open(checked.asof_ms)){reason="SESSION_NOT_OPEN";return false;}
    const auto sql="INSERT INTO "+trade_reports_table()+
        " (id,tradeUuid,instrument,side,quantity,entryPrice,exitPrice,grossPnl,cost,netPnl,status,orderedAt,signal_timestamp,algoSource,executionMode) VALUES ("+
        quoted(lease.conn,e.id)+","+quoted(lease.conn,e.id)+","+quoted(lease.conn,e.instrument)+",'BUY',"+
        std::to_string(e.quantity)+","+number(e.price)+",0,0,"+number(e.entry_cost)+",0,'OPEN',"+
        quoted(lease.conn,native_trading::utc_datetime(checked.asof_ms))+","+quoted(lease.conn,stamp)+","+quoted(lease.conn,algo(e))+",'PAPER')";
    if(mysql_query(lease.conn,sql.c_str())){reason="PAPER_INSERT_FAILED";return false;}
    const double committed=a.committed+e.quantity*e.price+e.entry_cost+checked.exit_reserve;
    if(mysql_query(lease.conn,("UPDATE "+portfolios_table()+" SET deployed="+number(committed)+" WHERE id='cpp-portfolio-v1'").c_str())){reason="RESERVATION_WRITE_FAILED";return false;}
    if(!tx.commit()){reason="COMMIT_UNCONFIRMED";return false;}reason="PAPER_FILLED";return true;
}
bool RoadmapDbClient::native_close_long_option(const std::string& id,double bid,uint64_t source,uint64_t asof,double exit_cost,std::string& reason){
    reason="EXIT_QUOTE_INVALID";
    if(id.empty()||!std::isfinite(bid)||bid<=0||!std::isfinite(exit_cost)||exit_cost<0||!source||source>asof||asof-source>10000)return false;
    ConnectionLease lease(pool_);if(!lease.conn){reason="ACCOUNT_STATE_UNKNOWN";return false;}
    NativeTransaction tx(lease.conn);if(!tx.started){reason="TRANSACTION_UNAVAILABLE";return false;}
    const auto a=account_rows(lease.conn,portfolios_table(),trade_reports_table(),true);
    if(!a.known||a.mode!="PAPER"){reason="ACCOUNT_STATE_UNKNOWN";return false;}
    auto rows=select_rows(lease.conn,"SELECT quantity,entryPrice,cost,instrument FROM "+trade_reports_table()+" WHERE id="+quoted(lease.conn,id)+
        " AND status='OPEN' AND side='BUY' AND executionMode='PAPER' AND algoSource LIKE 'NativeAdaptivePaper:v1:%' FOR UPDATE");
    if(!rows){reason="POSITION_READ_FAILED";return false;}
    MYSQL_ROW r=mysql_fetch_row(rows.get());if(!r){reason="POSITION_NOT_OPEN";return false;}
    double q,entry,entry_cost,reserved;
    try{
        q=numeric(r[0]);entry=numeric(r[1]);entry_cost=numeric(r[2]);
        if(q<=0||q!=std::floor(q)||q>std::numeric_limits<int>::max()||entry<=0||entry_cost<0||!r[3]){reason="POSITION_INVALID";return false;}
        reserved=instrument_fees(r[3]).order(entry,static_cast<int>(q),false);
    }catch(...){reason="POSITION_INVALID";return false;}rows.reset();
    const auto close_time=current_ms();
    if(source>close_time||close_time-source>10000){reason="EXIT_QUOTE_STALE_AT_WRITE";return false;}
    if(!session_open(close_time)){reason="SESSION_NOT_OPEN";return false;}
    const double gross=q*(bid-entry),cost=entry_cost+exit_cost,net=gross-cost;
    if(!std::isfinite(net)||!std::isfinite(a.realised_net+net)){reason="OUTCOME_INVALID";return false;}
    const auto sql="UPDATE "+trade_reports_table()+" SET exitPrice="+number(bid)+",grossPnl="+number(gross)+",cost="+number(cost)+",netPnl="+number(net)+
        ",status='CLOSED',closedAt="+quoted(lease.conn,second_stamp(close_time))+" WHERE id="+quoted(lease.conn,id)+" AND status='OPEN'";
    if(mysql_query(lease.conn,sql.c_str())||mysql_affected_rows(lease.conn)!=1){reason="CLOSE_WRITE_FAILED";return false;}
    const double released=q*entry+entry_cost+reserved;
    if(!std::isfinite(released)||a.committed+1e-7<released){reason="RESERVATION_MISMATCH";return false;}
    if(mysql_query(lease.conn,("UPDATE "+portfolios_table()+" SET netPnl=netPnl+"+number(net)+",deployed="+number(std::max(0.0,a.committed-released))+" WHERE id='cpp-portfolio-v1'").c_str())){reason="SETTLEMENT_WRITE_FAILED";return false;}
    if(!tx.commit()){reason="COMMIT_UNCONFIRMED";return false;}reason="PAPER_CLOSED";return true;
}

std::vector<native_trading::PaperPosition> RoadmapDbClient::native_settlement_candidates(uint64_t asof_ms,bool& known){
    known=false;std::vector<native_trading::PaperPosition> out;
    if(!asof_ms)return out;
    ConnectionLease lease(pool_);if(!lease.conn)return out;
    const auto journal=is_test_isolation_?"hermes_cpp_decision_journal_test":"hermes_cpp_decision_journal";
    // Contract economics live only in the ENTRY_PROPOSAL snapshot: the position id
    // encodes provider key and source time, so the journal row is recoverable by a
    // deterministic id rewrite. No expiry/strike/right is inferred from a symbol.
    auto rows=select_rows(lease.conn,"SELECT t.id,t.instrument,t.quantity,t.entryPrice,t.cost,"
        "TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',t.orderedAt) DIV 1000,"
        "SUBSTRING_INDEX(SUBSTRING_INDEX(t.algoSource,':',3),':',-1),"
        "JSON_UNQUOTE(JSON_EXTRACT(j.feature_snapshot_json,'$.policy.contract.expiry')),"
        "JSON_UNQUOTE(JSON_EXTRACT(j.feature_snapshot_json,'$.policy.contract.right')),"
        "JSON_EXTRACT(j.feature_snapshot_json,'$.policy.contract.strike'),"
        "JSON_EXTRACT(j.feature_snapshot_json,'$.policy.contract.lot_size'),"
        "JSON_UNQUOTE(JSON_EXTRACT(j.feature_snapshot_json,'$.policy.contract.provider_key'))"
        " FROM "+trade_reports_table()+" t JOIN "+journal+
        " j ON j.decision_uuid=REPLACE(t.id,'native-paper-','native-proposal-')"
        " WHERE t.status='OPEN' AND t.side='BUY' AND t.executionMode='PAPER'"
        " AND t.algoSource LIKE 'NativeAdaptivePaper:v1:%'");
    if(!rows)return out;
    try{
        MYSQL_ROW r;
        while((r=mysql_fetch_row(rows.get()))){
            // Any incomplete row makes the whole read UNKNOWN. Settling the rest
            // would let a partial view decide which exposures exist.
            if(!r[0]||!r[1]||!r[6]||!r[7]||!r[8]||!r[9]||!r[10]||!r[11])return {};
            const double qty=numeric(r[2]),entry=numeric(r[3]),cost=numeric(r[4]),time=numeric(r[5]);
            const double strike=numeric(r[9]),lot=numeric(r[10]);
            if(qty<=0||qty!=std::floor(qty)||qty>std::numeric_limits<int>::max())return {};
            if(entry<=0||cost<0||time<=0||!std::isfinite(strike)||strike<=0)return {};
            if(lot<=0||lot!=std::floor(lot)||lot>std::numeric_limits<int>::max())return {};
            const std::string provider_key=r[11];
            native_trading::PaperPosition p;
            p.id=r[0];p.instrument=r[1];p.provider=exchange_of(provider_key);p.provider_key=provider_key;
            p.expiry=r[7];p.option_type=r[8];p.strike=strike;p.lot_size=static_cast<int>(lot);
            p.quantity=static_cast<int>(qty);p.entry_price=entry;p.entry_cost=cost;
            const std::string context=r[6];
            p.entry_ms=static_cast<uint64_t>(time);p.context_key=context;
            p.underlying=context.substr(0,context.find('~'));
            p.exit_reserve=instrument_fees(p.instrument).order(entry,p.quantity,false);
            if(p.provider.empty()||p.underlying.empty()||p.expiry.size()!=10)return {};
            out.push_back(std::move(p));
        }
    }catch(...){return {};}
    known=true;return out;
}

bool RoadmapDbClient::native_settle_long_option(const native_trading::PaperPosition& p,
        const native_trading::SettlementAssessment& a,uint64_t asof_ms,std::string& reason){
    reason="SETTLEMENT_INVALID";
    if(p.id.empty()||!a.ready||!std::isfinite(a.net)||!std::isfinite(a.charges)||
       !std::isfinite(a.payoff)||!std::isfinite(a.gross)||!std::isfinite(a.released_commitment)||
       a.payoff<0||a.charges<0||a.released_commitment<=0||!asof_ms)return false;
    ConnectionLease lease(pool_);if(!lease.conn){reason="ACCOUNT_STATE_UNKNOWN";return false;}
    NativeTransaction tx(lease.conn);if(!tx.started){reason="TRANSACTION_UNAVAILABLE";return false;}
    const auto acct=account_rows(lease.conn,portfolios_table(),trade_reports_table(),true);
    if(!acct.known||acct.mode!="PAPER"){reason="ACCOUNT_STATE_UNKNOWN";return false;}
    auto rows=select_rows(lease.conn,"SELECT quantity,entryPrice,cost,instrument FROM "+trade_reports_table()+
        " WHERE id="+quoted(lease.conn,p.id)+" AND status='OPEN' AND side='BUY' AND executionMode='PAPER'"
        " AND algoSource LIKE 'NativeAdaptivePaper:v1:%' FOR UPDATE");
    if(!rows){reason="POSITION_READ_FAILED";return false;}
    MYSQL_ROW r=mysql_fetch_row(rows.get());
    if(!r){reason="POSITION_NOT_OPEN";return false;}
    double q,entry,cost;
    try{q=numeric(r[0]);entry=numeric(r[1]);cost=numeric(r[2]);}catch(...){reason="POSITION_INVALID";return false;}
    rows.reset();
    // The assessment was produced from a specific row. If the stored row changed,
    // this settlement no longer describes it and must be recomputed.
    if(q!=p.quantity||std::abs(entry-p.entry_price)>1e-9||std::abs(cost-p.entry_cost)>1e-9){
        reason="POSITION_CHANGED";return false;
    }
    // Idempotence: the status predicate makes a second settlement a no-op.
    const auto sql="UPDATE "+trade_reports_table()+" SET exitPrice="+number(a.payoff)+
        ",grossPnl="+number(a.gross)+",cost="+number(a.charges)+",netPnl="+number(a.net)+
        ",status='CLOSED',closedAt="+quoted(lease.conn,second_stamp(asof_ms))+" WHERE id="+quoted(lease.conn,p.id)+
        " AND status='OPEN'";
    if(mysql_query(lease.conn,sql.c_str())){reason="SETTLEMENT_WRITE_FAILED";return false;}
    if(mysql_affected_rows(lease.conn)!=1){reason="ALREADY_SETTLED";return false;}
    if(!std::isfinite(acct.committed-a.released_commitment)){reason="RESERVATION_MISMATCH";return false;}
    if(acct.committed+1e-7<a.released_commitment){reason="RESERVATION_MISMATCH";return false;}
    if(mysql_query(lease.conn,("UPDATE "+portfolios_table()+" SET netPnl=netPnl+"+number(a.net)+
        ",deployed="+number(std::max(0.0,acct.committed-a.released_commitment))+
        " WHERE id='cpp-portfolio-v1'").c_str())){reason="SETTLEMENT_WRITE_FAILED";return false;}
    if(!tx.commit()){reason="COMMIT_UNCONFIRMED";return false;}
    reason="PAPER_SETTLED";return true;
}
