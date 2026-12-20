#include "roadmap/consolidated_history_queries.hpp"
#include <iostream>
#include <string>

int main() {
    int checks=0,failures=0;
    const auto check=[&](bool condition,const char* label) {
        ++checks;
        if(!condition){++failures;std::cerr<<"FAIL: "<<label<<'\n';}
    };
    using namespace consolidated_history;
    check(!enabled(""),"off by default");
    check(!enabled("0"),"explicit off");
    check(!enabled("true"),"strict opt-in");
    check(!enabled("1;DROP TABLE x"),"configuration cannot inject SQL");
    check(enabled("1"),"explicit on");
    check(option_relation(false)=="upstox_live_paper_option_quotes","legacy relation unchanged");
    const std::string sql=option_relation(true);
    check(sql.find("FROM fnf_market_snapshots_history h")!=std::string::npos,"canonical target read");
    check(sql.find("h.underlying AS underlying, h.providerTradingSymbol AS contractSymbol")!=std::string::npos,"underlying immediately before contractSymbol");
    check(sql.find("h.price AS ltp")!=std::string::npos,"price alias");
    check(sql.find("h.changeOi AS oiChange")!=std::string::npos,"OI alias");
    check(sql.find("h.providerTradingSymbol AS contractSymbol")!=std::string::npos,"legacy contractSymbol uses provider symbol");
    check(sql.find("h.contractSymbol AS contractSymbol")==std::string::npos,"suffix not substituted for legacy provider symbol");
    check(sql.find("identityStatus")==std::string::npos,"unresolved rows not filtered by identity status");
    check(sql.find("IS NOT NULL")==std::string::npos,"unmatched identity rows retained");
    check(sql.find("h.instrumentToken AS instrumentToken")!=std::string::npos,"provider identity");
    check(sql.find("l.source_id AS id")!=std::string::npos,"original ID ordering");
    check(sql.find("l.target_id=h.id")!=std::string::npos,"lineage target linkage");
    check(sql.find("NOT EXISTS (SELECT 1 FROM tick_consolidation_lineage earlier")!=std::string::npos,"one canonical observation per source family");
    check(sql.find("earlier.target_id=l.target_id AND earlier.source_table=l.source_table")!=std::string::npos,"dedup retains source family");
    check(sql.find("earlier.source_id<l.source_id")!=std::string::npos,"deterministic original ID representative");
    check(sql.find("l.source_table='upstox_live_paper_option_quotes'")!=std::string::npos,"same original source universe");
    check(sql.find("h.recordKind='OPTION'")!=std::string::npos,"no underlying snapshots as options");
    check(sql.find("COALESCE")==std::string::npos,"no new missing-to-zero coercion");
    check(sql.find("INSERT")==std::string::npos && sql.find("UPDATE")==std::string::npos,"read-only relation");
    check(sql.find("fnf_market_snapshots ")==std::string::npos,"protected live table not substituted");
    const auto total=total_count_expression(true);
    check(total.find("LIKE")==std::string::npos,"do not count retained source storage twice");
    check(total.find("'fnf_market_snapshots','fnf_market_snapshots_history'")!=std::string::npos,"cutover storage census");
    check(total_count_expression(false).find("LIKE '%option_quotes%'")!=std::string::npos,"legacy counter preserved");
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
