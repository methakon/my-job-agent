#pragma once

#include <string>
#include <string_view>

// SQL-only cutover support. Legacy readers remain the default until the target,
// lineage and continuing producer path have been reconciled by the operator.
namespace consolidated_history {
inline bool enabled(std::string_view value) { return value == "1"; }

inline std::string option_relation(bool use_consolidated) {
    if (!use_consolidated) return "upstox_live_paper_option_quotes";
    // Keep the old source membership and ID semantics: a symbol/price match is not
    // permission to substitute another broker's observation. Source identities
    // survive exact-payload deduplication in the lineage ledger.
    // Legacy readers expect the original provider symbol under contractSymbol,
    // never the new nullable suffix identity. Unmatched rows must survive.
    return "(SELECT l.source_id AS id, h.instrumentToken AS instrumentToken, "
           "h.underlying AS underlying, h.providerTradingSymbol AS contractSymbol, "
           "h.price AS ltp, h.bid AS bid, h.ask AS ask, h.changeOi AS oiChange, "
           "h.expiry AS expiry, h.ts AS ts "
           "FROM fnf_market_snapshots_history h "
           "JOIN tick_consolidation_lineage l ON l.target_id=h.id "
           "WHERE h.recordKind='OPTION' "
           "AND l.source_table='upstox_live_paper_option_quotes' "
           "AND NOT EXISTS (SELECT 1 FROM tick_consolidation_lineage earlier "
           "WHERE earlier.target_id=l.target_id AND earlier.source_table=l.source_table "
           "AND earlier.source_id<l.source_id)) consolidated_quotes";
}

inline std::string total_count_expression(bool use_consolidated) {
    // fnf_market_snapshots and its today's-count query are intentionally unchanged.
    // Do not double-count retained source tables after cutover.
    if (use_consolidated)
        return "(SELECT IFNULL(SUM(table_rows),0) FROM information_schema.tables "
               "WHERE table_schema=DATABASE() AND table_name IN "
               "('fnf_market_snapshots','fnf_market_snapshots_history'))";
    return "(SELECT IFNULL(SUM(table_rows), 0) FROM information_schema.tables "
           "WHERE table_schema = DATABASE() AND (table_name LIKE '%option_quotes%' "
           "OR table_name LIKE '%market_snapshots%'))";
}
} // namespace consolidated_history
