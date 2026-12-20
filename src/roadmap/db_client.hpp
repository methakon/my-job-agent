#ifndef ROADMAP_DB_CLIENT_HPP
#define ROADMAP_DB_CLIENT_HPP

#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <map>
#include <tuple>
#include <unordered_set>
#include <unordered_map>
#include <mysql/mysql.h>

struct CanonicalOptionTick;

namespace analytics {
    struct AnalyticsEvent;
    struct GeoLocationResult;
}

namespace hermes {
    struct PositionExitEvaluation;
}

namespace native_trading {
    struct PaperAccount;
    struct PaperPosition;
    struct HistoricalReturn;
    struct PaperEntry;
    struct SettlementAssessment;
    struct OptionObservation;
}

struct ChecklistItem {
    int id;
    int item_order;
    std::string grp;
    std::string goal;
    std::string item;
    std::string status;
    std::string note;
    std::string instr;
    std::string doneWhen;
};

struct CppRoadmapItem {
    int id;
    int phase_order;
    std::string phase_name;
    std::string item_title;
    std::string status;
    std::string source_guide;
    std::string done_when;
    std::string evidence_note;
};

struct HermesCppStage {
    std::string stage_id;
    std::string stage_label;
    std::string goal;
    int order_index = 0;
    int total_items = 0;
    int done_items = 0;
    int blocked_items = 0;
    int in_progress_items = 0;
    double pct_complete = 0.0;
};

struct HermesCppItem {
    std::string item_id;
    std::string stage_id;
    std::string description;
    std::string instruction;
    std::string done_when;
    std::string status;
    std::string note;
};

struct HermesCppClarification {
    long long clarification_id = 0;
    std::string item_id;
    std::string stage_label;
    std::string question;
    std::string answer;
    std::string status;
    std::string created_at;
    std::string answered_at;
};

struct RoadmapOverview {
    int total = 0;
    int done = 0;
    int in_progress = 0;
    int pending = 0;
    int blocked = 0;
    int pct = 0;
};

struct UserProfile {
    std::string id;
    std::string email;
    std::string name;
    std::string role;
};

struct UserPortfolioData {
    std::string portfolioId;
    std::string userId;
    double capital = 0.0;
    double deployed = 0.0;
    double grossPnl = 0.0;
    double totalCharges = 0.0;
    double netPnl = 0.0;
    double unrealisedPnl = 0.0;
    int autoTradeEnabled = 0;
    int openPositionCount = 0;
    // A portfolio MTM is a COMPLETE valuation only when every open position has a quote.
    // Priced-at-entry was the old substitute, and it forced an unpriced position's
    // contribution to exactly 0.00 - so a partial book rendered as a flat one.
    int pricedPositionCount = 0;
    int unpricedPositionCount = 0;
    bool mtmComplete = true;   // false => unrealisedPnl is a PARTIAL valuation
    std::string executionProvider;
    std::string executionMode;
};

// A daily-loss reading that can say "I do not know".
//
// The previous form returned a bare double whose failure value was 0.0, so a failed
// connection, a SQL error and an empty result were indistinguishable from "no losses
// today" - and all three authorized new entries. A risk input that fails open is worse
// than a missing one, because nothing downstream can tell the difference.
struct SessionDrawdownReading {
    bool known = false;              // false => the reading could not be established
    double realized_loss_inr = 0.0;  // meaningful ONLY when known is true
    std::string failure_reason;      // why it is unknown; for the log and the journal
};

struct UserTradeData {
    std::string id;
    std::string instrument;
    std::string side;
    int quantity = 0;
    double entryPrice = 0.0;
    double currentLtp = 0.0;
    // True ONLY when currentLtp came from an actual quote. False means "no live quote", and
    // the panel must render it as such rather than showing entryPrice as if it were current:
    // substituting entry price forces unrealizedPnl to exactly 0.00, so a deeply underwater
    // position renders identically to a flat one.
    bool hasLiveQuote = false;
    double exitPrice = 0.0;
    double grossPnl = 0.0;
    double cost = 0.0;
    double netPnl = 0.0;
    double unrealizedPnl = 0.0;
    std::string status;
    std::string orderedAt;
    std::string signal_timestamp;
    std::string closedAt;
    std::string executionProvider = "UPSTOX_PAPER";
    std::string executionMode = "PAPER";
    int onRealData = 1;
    std::string algoSource = "GapFadeP0Strategy";
};

struct MarketSnapshotData {
    std::string instrument;
    double price{0.0};
    double changePct{0.0};
    double volume{0.0};
    double open{0.0};
    double high{0.0};
    double low{0.0};
    double close{0.0};
    std::string ts;
};

struct LiveSessionStatusTelemetry {
    std::string session_phase_str{"CLOSED"};
    std::string paper_trading_state{"IDLE_OFF_HOURS"};
    std::string phase_badge_text{"STANDBY / CLOSED"};
    std::string phase_badge_css{"dim"}; // ok, warn, bad, accent, dim
    std::string market_read_one_liner{"Market closed — engine idle in off-hours standby"};
    std::string trigger_rule{"OFF_HOURS_STANDBY"};
    double ltp{0.0};
    double prev_close{0.0};
    double change_pct{0.0};
    double open_price{0.0};
    double vwap{0.0};
    double vwap_delta{0.0};
    double orb_high{0.0};
    double orb_low{0.0};
    double ofi{0.0};
    double atr_14{0.0};
    double baseline_vol_20d{0.0};
    double intraday_range{0.0};
    double sigma_multiple{0.0};
    std::string evaluated_at_ist;
};

struct DecayCalibrationData {
    int weekday{0};
    double decayRate{0.04};
    double windowStartHour{9.5};
    double windowEndHour{15.25};
    int samples{0};
    std::string lastRectifiedAt;
};

struct LearningSummaryData {
    int totalClosed{0};
    int winners{0};
    double winRate{0.0};
    double netPnl{0.0};
    std::map<std::string, std::tuple<int, double, double>> byAlgo; // algo -> <count, winRate, netPnl>
};

struct SandboxLogData {
    std::string id;
    std::string instrument;
    std::string side;
    int quantity{0};
    double entryPrice{0.0};
    double exitPrice{0.0};
    double netPnl{0.0};
    std::string status;
    std::string orderedAt;
    std::string closedAt;
    std::string executionProvider;
};

class MySQLConnectionPool {
public:
    // Capacity contract:
    //   * pool_size       connections are opened eagerly and kept warm.
    //   * max_connections is a HARD ceiling on connections that exist at once (0 => 4 x pool_size).
    //                     acquire() never opens more than this; it used to create a new connection
    //                     whenever the idle queue was empty, so a burst of N threads opened N
    //                     connections and could exhaust the server's max_connections.
    //   * acquire()       waits up to the acquire timeout for a connection to be released and
    //                     returns nullptr on timeout, which every caller already treats as "no
    //                     database". It never blocks forever.
    MySQLConnectionPool(std::string host, int port, std::string user, std::string password, std::string db_name,
                        size_t pool_size = 5, size_t max_connections = 0);
    ~MySQLConnectionPool();

    MYSQL* acquire();
    void release(MYSQL* conn);

    // True when this pool opened `conn` and still owns it.
    bool owns(MYSQL* conn);

    // Connections currently open (idle + checked out). For tests and diagnostics.
    size_t open_connections();
    size_t max_connections() const { return max_connections_; }

    // TLS policy. Pure functions so the decision is testable without a server.
    enum class TlsPolicy { DISABLED, PREFERRED, REQUIRED, VERIFY_CA, VERIFY_IDENTITY };
    // `setting` is the MYSQL_SSL_MODE value ("" when unset). An explicit, recognised value wins.
    // Unset: a loopback host (the SSH tunnel / local socket path, where the bytes never cross a
    // network) keeps PREFERRED, and ANY other host is REQUIRED, so credentials and trade data are
    // never silently downgraded to plaintext on a real network path. An unrecognised value is
    // treated as REQUIRED rather than weakened.
    static TlsPolicy resolve_tls_policy(const std::string& host, const std::string& setting);
    static bool is_loopback_host(const std::string& host);
    // Hard ceiling for a requested size: 0 => 4 x pool_size, never below pool_size, never zero.
    static size_t effective_max_connections(size_t pool_size, size_t requested_max);

private:
    MYSQL* create_connection();

    // Applies MYSQL_SESSION_TIME_ZONE to a freshly created connection. Returns false when the
    // value is malformed or the statement fails, so the caller can refuse the connection: a
    // connection whose clock is unknown is not usable for risk or accounting work.
    bool apply_session_time_zone(MYSQL* conn);

    std::string host_;
    int port_;
    std::string user_;
    std::string password_;
    std::string db_name_;
    size_t pool_size_;
    size_t max_connections_;
    unsigned int connect_timeout_s_;
    unsigned int read_timeout_s_;
    unsigned int write_timeout_s_;
    std::chrono::milliseconds acquire_timeout_;
    TlsPolicy tls_policy_;

    std::queue<MYSQL*> pool_;
    std::unordered_set<MYSQL*> all_created_connections_;
    size_t creating_ = 0;   // connections being opened outside the lock; counted against the ceiling
    std::mutex mutex_;
    std::condition_variable cv_;
};

class TransactionGuard {
public:
    explicit TransactionGuard(MYSQL* conn);
    ~TransactionGuard();

    bool commit();
    void rollback();

private:
    MYSQL* conn_;
    bool committed_;
};

struct UpstoxTokenInfo {
    std::string provider = "upstox";
    std::string client_id;
    std::string status = "EXPIRED";
    std::string expires_at;
    std::string issued_at;
    int64_t issued_at_epoch = 0;
    bool is_valid = false;
};

typedef UpstoxTokenInfo BrokerTokenInfo;

class RoadmapDbClient {
public:
    // Quote-presence semantics, exposed so they can be tested without a database:
    // returns true and fills out_ltp ONLY when a real quote exists for the instrument.
    // A caller that renders a price must be able to tell "no quote" apart from
    // "quote equal to the fallback" - returning a default cannot express that, which is
    // how entryPrice came to be displayed as a live price.
    static bool lookup_quote_from_map(const std::unordered_map<std::string, double>& quote_map,
                                      const std::string& inst, double& out_ltp);
    RoadmapDbClient(std::string host, int port, std::string user, std::string password, std::string db_name);
    RoadmapDbClient(std::string remote_host, int remote_port, std::string remote_user, std::string remote_pass, std::string remote_db,
                    std::string local_host, int local_port, std::string local_user, std::string local_pass, std::string local_db);
    ~RoadmapDbClient();

    bool test_connection();
    bool test_local_connection();
    std::string get_ssl_cipher_status();
    std::vector<ChecklistItem> fetch_all_items();
    RoadmapOverview compute_overview(const std::vector<ChecklistItem>& items);
    std::vector<CppRoadmapItem> fetch_cpp_roadmap_items();
    RoadmapOverview compute_cpp_overview(const std::vector<CppRoadmapItem>& items);
    bool update_item_status(int id, const std::string& status);
    bool update_item_note(int id, const std::string& note);

    UserProfile fetch_user_by_email_or_id(const std::string& identifier);
    bool verify_operator_password(const std::string& email, const std::string& candidate_password);
    UserPortfolioData fetch_user_portfolio(const std::string& user_id);
    std::vector<UserTradeData> fetch_user_trades(const std::string& user_id, int limit = 20, int offset = 0);
    int fetch_user_trade_count(const std::string& user_id);
    bool create_paper_trade(const UserTradeData& trade);
    bool close_paper_trade(const std::string& trade_id, double exit_price, double net_pnl, double cost = 40.0);
    bool delete_trade_report_by_id(const std::string& trade_id);
    std::map<std::string, int> fetch_trade_counts_by_algo_source();
    size_t count_open_trades_for_symbol(const std::string& instrument);
    // Returns known=false on every failure path. Callers that authorize trading must
    // treat unknown as BLOCKED, never as zero loss.
    SessionDrawdownReading fetch_today_session_drawdown();
    int settle_expired_positions();
    void update_external_case_study_ltps();

    UpstoxTokenInfo fetch_upstox_token_status();
    bool save_upstox_access_token(const std::string& token, const std::string& client_id, const std::string& expires_at);

    BrokerTokenInfo fetch_broker_token_status(const std::string& provider);
    std::string fetch_active_broker_token_raw(const std::string& provider);
    bool save_broker_access_token(const std::string& provider, const std::string& token, const std::string& client_id, const std::string& expires_at);
    bool save_canonical_market_snapshot(const CanonicalOptionTick& tick);
    std::pair<long long, long long> fetch_stored_tick_counts();

    // FNF Market Data, Decay, Learning, and Internal Sandbox Methods
    std::vector<MarketSnapshotData> fetch_market_snapshots();
    std::vector<DecayCalibrationData> fetch_decay_calibrations();
    LearningSummaryData fetch_learning_summary();
    std::vector<SandboxLogData> fetch_sandbox_logs(int limit = 10);
    LiveSessionStatusTelemetry compute_live_session_status_telemetry();

    // Hermes-CPP Zero-Progress Roadmap & Clarifications Methods
    std::vector<HermesCppStage> fetch_hermes_cpp_stages();
    std::vector<HermesCppItem> fetch_hermes_cpp_items();
    std::vector<HermesCppClarification> fetch_hermes_cpp_clarifications();
    bool update_hermes_cpp_item_status_and_note(const std::string& item_id, const std::string& status, const std::string& note);
    bool add_hermes_cpp_clarification(const std::string& item_id, const std::string& stage_label, const std::string& question);
    bool answer_hermes_cpp_clarification(long long id, const std::string& answer);

    // Gate 1: Decision Journal ACID Methods
    bool log_decision_journal_record(const std::string& uuid, const std::string& session_id, const std::string& git_sha, const std::string& version, const std::string& symbol, const std::string& action, double confidence, double margin, const std::string& reason, const std::string& snapshot_json);
    bool fetch_decision_journal_record(const std::string& uuid, std::string& out_session_id, std::string& out_git_sha, std::string& out_version, std::string& out_symbol, std::string& out_action, double& out_confidence, double& out_margin, std::string& out_reason, std::string& out_snapshot_json);

    // Gate 22: Cyclical / Seasonality Pattern Hypothesis Registry Methods
    bool save_seasonality_pattern_record(const std::string& id, const std::string& underlying, const std::string& time_bucket_15m, int dow, int dte, size_t ticks, size_t session_days, double vol, double persistence, double spread, double oi_buildup, int min_days, const std::string& status, double advisory_mod, const std::string& summary);
    std::vector<std::map<std::string, std::string>> fetch_archived_tick_samples(int limit_days = 30);
    std::vector<std::map<std::string, std::string>> fetch_seasonality_patterns();

    // Upstox Historical Data V3 API Ingestion & Prediction Context Methods
    bool save_upstox_historical_candles(const std::vector<struct UpstoxCandleRecord>& candles, size_t& out_inserted, size_t& out_duplicates);
    struct UpstoxBackfillReport backfill_upstox_historical_data(const std::string& symbol, const std::string& interval, const std::string& to_date, const std::string& from_date);
    std::vector<MarketSnapshotData> fetch_full_historical_context(const std::string& instrument, const std::string& decision_timestamp, const std::string& from_timestamp = "");
    std::vector<struct UpstoxCandleRecord> fetch_daily_candles_db(const std::string& symbol);
    std::vector<struct UpstoxCandleRecord> fetch_intraday_candles_db(const std::string& symbol);

    // Post-session analysis & End-of-day data lifecycle methods (Additive)
    struct SessionDecisionStats {
        uint64_t total_eval{0};
        uint64_t no_action{0};
        uint64_t actionable{0};
        uint64_t risk_vetoes{0};
        uint64_t margin_vetoes{0};
        double avg_confidence{0.0};
        double max_confidence{0.0};
        int near_miss_count{0};
    };
    SessionDecisionStats fetch_session_decision_stats(const std::string& session_date);
    bool save_post_session_analysis_record(const std::string& id, const std::string& session_date, const std::string& session_phase,
                                          uint64_t total_ticks, uint64_t evaluated_decisions, uint64_t no_action_cnt,
                                          uint64_t actionable_cnt, uint64_t risk_veto_cnt, int trades_executed,
                                          double realized_drawdown, double avg_ofi, double max_ofi, int near_miss_cnt,
                                          const std::string& recommendations_json);
    // Number of distinct sessions that have a post-session analysis record. Returns false (and
    // leaves out_count at 0) when the count could not be read: "no sessions" and "could not look"
    // are different answers and callers that gate on this must not conflate them.
    bool count_analysed_sessions(uint64_t& out_count);
    // Both return a row count, and a count alone cannot distinguish "nothing to do" from "the
    // statement failed" (each returns 0 / a partial count on error). Pass out_ok to learn which:
    // it is set true only when the operation completed (an intentional skip such as a holiday or
    // test isolation counts as completed), and false on a connection or SQL failure.
    uint64_t rollup_ticks_to_daily_candles(const std::string& session_date, bool* out_ok = nullptr);
    uint64_t archive_market_snapshots_before(const std::string& boundary_date, uint64_t& out_deleted, bool* out_ok = nullptr);

    // Test Isolation & Production Defense-in-Depth Guard
    void set_test_isolation(bool enable) { is_test_isolation_ = enable; }
    bool is_test_isolation() const { return is_test_isolation_; }

    // Routed table names, for callers that must build raw SQL (e.g. the standalone-UPDATE
    // trigger test). Keeps table-name knowledge in one place instead of hardcoding the
    // production name at the call site, which is how a test write reaches live policy.
    std::string strategy_config_table() const {
        return is_test_isolation_ ? "cpp_strategy_config_test" : "cpp_strategy_config";
    }
    std::string strategy_config_audit_table() const {
        return is_test_isolation_ ? "cpp_strategy_config_audit_test" : "cpp_strategy_config_audit";
    }
    // Trade rows are the audit trail of what the engine did: a test run that writes or
    // deletes here corrupts real history and can move real accounting. Same isolation as
    // the policy table, for the same reason.
    std::string trade_reports_table() const {
        return is_test_isolation_ ? "cpp_trade_reports_test" : "cpp_trade_reports";
    }
    std::string portfolios_table() const {
        return is_test_isolation_ ? "cpp_portfolios_test" : "cpp_portfolios";
    }
    bool ensure_test_schema();
    void cleanup_test_schema();

    // Strategy & Risk Configuration Management
    bool ensure_strategy_config_schema();
    std::map<std::string, std::string> fetch_strategy_config();
    bool update_strategy_config_param(const std::string& key, const std::string& new_value, const std::string& approved_by, const std::string& reason);
    std::vector<std::map<std::string, std::string>> fetch_strategy_config_audit(int limit = 20);
    bool execute_raw_sql(const std::string& sql);

    // Session Trades, PSA Record, and Readiness Queries
    std::vector<std::map<std::string, std::string>> fetch_closed_trades_for_date(const std::string& session_date);
    int fetch_open_positions_count();
    std::vector<hermes::PositionExitEvaluation> fetch_open_positions_with_exit_evaluation();
    double fetch_today_session_realized_pnl(const std::string& session_date = "");
    std::map<std::string, std::string> fetch_latest_post_session_record(const std::string& session_date = "");
    uint64_t count_historical_candles_for_date(const std::string& session_date);

    // Cookie-Less Privacy-Conscious Visitor Analytics Engine (v8 Master)
    bool record_analytics_event(const analytics::AnalyticsEvent& event, const analytics::GeoLocationResult& geo, const std::string& secret);
    // Test seam: a single transaction attempt. `retryable` reports whether a fresh attempt could succeed.
    bool record_analytics_event_attempt(const analytics::AnalyticsEvent& event, const analytics::GeoLocationResult& geo, const std::string& secret, bool& retryable);
    void run_analytics_retention_purge(int raw_ip_days, int pv_days, int sess_days, int loc_days);
    std::map<std::string, std::string> fetch_analytics_summary_stats();
    std::vector<std::map<std::string, std::string>> fetch_analytics_popular_pages(int limit = 10);
    std::vector<std::map<std::string, std::string>> fetch_analytics_countries(int limit = 10);
    std::vector<std::map<std::string, std::string>> fetch_analytics_browsers();
    std::vector<std::map<std::string, std::string>> fetch_analytics_os();
    std::vector<std::map<std::string, std::string>> fetch_analytics_devices();
    std::pair<int, std::vector<std::map<std::string, std::string>>> fetch_admin_visitors(int page, int limit, const std::string& search_ip, const std::string& country_filter, int bot_filter);
    std::map<std::string, std::string> fetch_admin_visitor_detail(const std::string& visitor_id);
    std::vector<std::map<std::string, std::string>> fetch_admin_visitor_page_history(const std::string& visitor_id, int limit = 50);
    std::vector<std::map<std::string, std::string>> fetch_admin_visitor_sessions(const std::string& visitor_id, int limit = 20);

    // Native Adaptive Paper Trading & Option Observation Store
    native_trading::PaperAccount native_paper_account();
    std::vector<native_trading::PaperPosition> native_open_positions(bool& known);
    std::vector<native_trading::HistoricalReturn> native_closed_returns(const std::string& context, uint64_t asof, bool& known);
    bool native_open_long_option(const native_trading::PaperEntry& e, std::string& reason);
    bool native_close_long_option(const std::string& id, double bid, uint64_t source, uint64_t asof, double exit_cost, std::string& reason);
    std::vector<native_trading::PaperPosition> native_settlement_candidates(uint64_t asof_ms, bool& known);
    bool native_settle_long_option(const native_trading::PaperPosition& p, const native_trading::SettlementAssessment& a, uint64_t asof_ms, std::string& reason);
    bool save_native_option_observation(const native_trading::OptionObservation& observation, std::string& reason);

private:
    std::shared_ptr<MySQLConnectionPool> pool_;        // Remote Server pool for common data & tokens
    std::shared_ptr<MySQLConnectionPool> pool_local_;  // Local DB pool for high-frequency ticks & historical candles
    bool is_test_isolation_{false};

    MYSQL* acquire_local();
    void release_local(MYSQL* conn);
};

#endif // ROADMAP_DB_CLIENT_HPP
