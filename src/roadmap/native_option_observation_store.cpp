#include "db_client.hpp"
#include "engine/option_observation.hpp"
#include "engine/decision_context.hpp"
#include <iomanip>
#include <sstream>
#include <locale>
#include <stdexcept>

bool RoadmapDbClient::save_native_option_observation(
    const native_trading::OptionObservation& observation, std::string& reason) {
    using namespace native_trading;
    // Repeat the pure provenance gate at the DB boundary. Its as-of is capture
    // validation time, not the later persistence time or a replacement source clock.
    Contract c;
    c.provider=observation.provider;c.provider_key=observation.instrument_key;
    c.symbol=observation.provider_trading_symbol;c.underlying=observation.underlying;
    c.expiry=observation.expiry;c.option_type=observation.option_type;
    c.strike=observation.strike;c.lot_size=observation.lot_size;
    c.catalog_asof_ms=observation.catalog_asof_ms;c.instrument_type="OPTION";
    CanonicalOptionTick tick;
    tick.instrument_key=observation.instrument_key;tick.ltp=observation.ltp;
    tick.timestamp_ms=observation.source_ms;tick.received_timestamp_ms=observation.received_ms;
    tick.provenance=observation.provider=="upstox"?"UPSTOX_WS":"FYERS_WS";
    tick.is_real_data=true;
    if(observation.book_available) {
        tick.bid_price=observation.bid;tick.ask_price=observation.ask;
        tick.bid_qty=observation.bid_qty;tick.ask_qty=observation.ask_qty;
    }
    OptionObservation checked;
    if(!resolve_option_observation(tick,&c,observation.validated_asof_ms,checked,reason))return false;
    if(checked.contract_symbol!=observation.contract_symbol || checked.identity_status!=observation.identity_status){reason="IDENTITY_STATE_INVALID";return false;}
    if(checked.book_available!=observation.book_available){reason="BOOK_STATE_INVALID";return false;}
    if(c.provider_key.size()>256 || c.symbol.size()>256 || c.underlying.size()>32){reason="IDENTITY_TOO_LONG";return false;}
    const auto stamp=utc_datetime(observation.source_ms);
    if(stamp.empty()){reason="SOURCE_TIME_INVALID";return false;}
    MYSQL* conn=pool_->acquire();
    if(!conn){reason="OPTION_CAPTURE_DB_UNAVAILABLE";return false;}
    struct Lease {MySQLConnectionPool* pool;MYSQL* conn;~Lease(){pool->release(conn);}} lease{pool_.get(),conn};
    const auto quoted=[&](const std::string& value){
        std::string escaped(value.size()*2+1,'\0');
        const auto length=mysql_real_escape_string(conn,escaped.data(),value.data(),value.size());
        if(length==static_cast<unsigned long>(-1) || length>=escaped.size())
            throw std::runtime_error("Option capture SQL escaping failed");
        escaped.resize(length);return "'"+escaped+"'";
    };
    std::ostringstream sql;sql.imbue(std::locale::classic());sql<<std::setprecision(17);
    sql<<"INSERT INTO "<<(is_test_isolation_?"cpp_option_quote_observations_test":"cpp_option_quote_observations")
       <<" (id,provider,instrumentKey,providerTradingSymbol,underlying,contractSymbol,identityStatus,expiry,strike,optionType,lotSize,ltp,"
         "bid,ask,bidQty,askQty,bookAvailable,sourceTimestampMs,receivedTimestampMs,validatedAsOfMs,catalogAsOfMs,ts,createdAt) VALUES (UUID(),"
       <<quoted(c.provider)<<","<<quoted(c.provider_key)<<","<<quoted(c.symbol)<<","<<quoted(c.underlying)<<","
       <<(checked.contract_symbol.empty()?"NULL":quoted(checked.contract_symbol))<<","<<quoted(checked.identity_status)<<","
       <<quoted(c.expiry)<<","<<c.strike<<","<<quoted(c.option_type)<<","<<c.lot_size<<","<<checked.ltp<<",";
    if(checked.book_available)sql<<checked.bid<<","<<checked.ask<<","<<checked.bid_qty<<","<<checked.ask_qty;
    else sql<<"NULL,NULL,NULL,NULL";
    sql<<","<<(checked.book_available?1:0)<<","<<observation.source_ms<<","<<observation.received_ms<<","
       <<observation.validated_asof_ms<<","<<observation.catalog_asof_ms<<","<<quoted(stamp)<<",UTC_TIMESTAMP(6))";
    if(mysql_query(conn,sql.str().c_str())!=0){reason="OPTION_CAPTURE_WRITE_FAILED";return false;}
    reason="OPTION_CAPTURE_STORED";return true;
}
