#pragma once
#include "engine/adaptive_policy.hpp"
#include "engine/decision_context.hpp"
#include "engine/paper_order.hpp"
#include "engine/position_path.hpp"
#include "market_data/contract_catalog.hpp"
#include <deque>
#include <map>

namespace native_trading {
// Store is injected: offline replay uses the same decision code with an isolated
// ledger; the production adapter is the ONLY place with a database dependency.
class PaperStore {
public:
    virtual ~PaperStore() = default;
    virtual PaperAccount account() = 0;
    virtual std::vector<PaperPosition> positions(bool& known) = 0;
    virtual std::vector<HistoricalReturn> history(const std::string& context, uint64_t asof, bool& known) = 0;
    // No runtime activation adapter exists until chronological held-out evidence is
    // reviewed. This default must not be replaced by `history.size() >= N` or env true.
    virtual bool empirical_model_active(const std::string&,uint64_t) {return false;}
    virtual bool journal(const std::string& id,const std::string& symbol,const std::string& action,
                         const std::string& reason,const std::string& snapshot,double commitment=0) = 0;
    virtual bool open(const PaperEntry& e,std::string& reason) = 0;
    virtual bool close(const std::string& id,double bid,uint64_t source,uint64_t now,double fees,std::string& reason) = 0;
};
struct SessionContext {
    uint64_t asof_ms = 0;
    bool session_open = false;
    bool feed_active = false;
    bool evaluate_entries = true;   // technical evaluation cadence, not a trade quota
    bool evaluate_positions = true;
};
struct ProcessResult {
    std::string reason;
    int entries = 0;
    int exits = 0;
};
class NativePaperEngine {
public:
    explicit NativePaperEngine(PaperStore& store) : store_(store) {}
    ProcessResult process(const CanonicalOptionTick& tick,const Contract* contract,const SessionContext& context);
    // Runs without incoming quotes too; missing/stale data never becomes a HOLD/fill.
    void supervise_unavailable(const SessionContext& context);
private:
    PaperStore& store_;

    std::map<std::string,CanonicalOptionTick> previous_;
    // Each observed increment keeps the path state it was observed in, so
    // continuation evidence can be conditioned on like-for-like market history.
    struct PathTaggedIncrement { OutcomeSample sample; PathState path; };
    std::map<std::string,std::deque<PathTaggedIncrement>> increments_;
    std::map<std::string,PathState> paths_;   // key: position id
    struct Regime {uint64_t source_ms=0;std::string direction;double previous=0,current=0;};
    std::map<std::string,Regime> regimes_;
    std::map<std::string,std::string> unavailable_;
    uint64_t sequence_ = 0;
};
}
