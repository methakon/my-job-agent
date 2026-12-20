#include "engine/adaptive_policy.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace native_trading;
int assertions=0;
void check(bool ok, const char* message) { ++assertions; if (!ok) throw std::runtime_error(message); }
PolicyInput base() {
    PolicyInput p; p.available_funds=1000; p.price=10; p.exit_price=10;
    p.lot_size=10; p.available_depth=1000; p.asof_ms=100;
    p.account_known=true; p.quote_valid=true;p.model_validated=true; // injected oracle state, not real validation evidence
    p.history={{10,2,true},{20,2,true}}; return p;
}
int main() {
    auto p=base(); auto a=allocate(p);
    check(a.approved && a.quantity==90 && a.lots==9,"positive evidence uses wallet capacity with positive full-loss wealth");
    check(a.commitment==900 && a.expected_net==180,"cash units and quantity scaling");
    p.available_depth=35; a=allocate(p);
    check(a.quantity==30 && a.commitment<=p.available_funds,"depth units and whole lots");
    p=base(); p.history={{10,-1,true},{20,-2,true}};
    check(!allocate(p).approved,"negative evidence abstains");
    p.history={{10,0,true},{20,0,true}};
    check(!allocate(p).approved,"zero edge abstains");
    p=base(); p.entry_fee_per_order=300;
    check(!allocate(p).approved,"fees eliminate edge");
    p=base(); p.history.clear(); p.exploration_allowed=true; a=allocate(p);
    check(a.approved && a.exploratory && a.quantity==10 && a.reason.find("EXPLORATORY_PAPER")!=std::string::npos,"explicit provisional one-lot exploration");
    p.history={{10,3,true}}; check(allocate(p).exploratory,"one record has no sample dispersion");
    p.available_funds=99; check(!allocate(p).approved,"exploration cannot override funds");
    p=base(); p.available_funds=1000000; p.available_depth=1000000;
    check(allocate(p).quantity==99990,"no fixed monetary or percent cap");
    p=base(); p.history={{10,10,true},{20,-10,true}};
    check(!allocate(p).approved,"zero mean risky log growth abstains");
    p.history={{10,30,true},{20,-10,true}}; a=allocate(p);
    check(a.approved && a.quantity==30,"empirical interior log optimum");
    check(std::abs(a.expected_net-300)<1e-9 && a.uncertainty>0,"empirical net and dispersion");
    p=base(); p.history.push_back({101,-10,true}); p.history.push_back({10,-100,false});
    check(allocate(p).quantity==90,"future and ineligible ignored");
    const double nan=std::numeric_limits<double>::quiet_NaN();
    const double inf=std::numeric_limits<double>::infinity();
    p=base(); p.history[0].net_return_per_unit=nan;
    check(!allocate(p).approved,"invalid eligible evidence fails closed");
    p=base(); p.price=inf; check(!allocate(p).approved,"infinite quote rejected");
    p=base(); p.available_funds=nan; check(!allocate(p).approved,"NaN wallet rejected");
    p=base(); p.asof_ms=0; check(!allocate(p).approved,"missing asof rejected");
    p=base(); p.history[0].observed_at_ms=0; check(!allocate(p).approved,"missing evidence availability rejected");
    p=base(); p.per_unit_entry_fee_rate=std::numeric_limits<double>::max();
    check(!allocate(p).approved,"fee arithmetic overflow rejected");
    p=base(); p.quote_valid=false; check(!allocate(p).approved,"current quote required");
    p=base(); p.account_known=false; check(!allocate(p).approved,"known account required");
    p=base(); p.lot_size=0; check(!allocate(p).approved,"zero lot rejected");
    p=base(); p.available_depth=-1; check(!allocate(p).approved,"negative depth rejected");
    p=base(); p.per_unit_exit_fee_rate=-1; check(!allocate(p).approved,"negative fees rejected");
    p=base(); p.history={{10,-11,true},{20,1,true}};
    check(!allocate(p).approved,"loss beyond bounded premium rejected");
    ContinuationInput c; c.immediate_exit_value=100; c.asof_ms=100;
    c.quote_valid=true; c.exposure_feasible=true; c.incremental_outcomes={{10,20,true},{20,-10,true}};
    auto d=assess_continuation(c);
    check(d.action==PositionAction::Hold && d.expected_incremental_net==5,"hold positive incremental net against liquidation");
    c.incremental_outcomes={{10,-1,true}};
    check(assess_continuation(c).action==PositionAction::Exit,"exit unfavorable continuation");
    c.incremental_outcomes={{10,0,true}};
    check(assess_continuation(c).action==PositionAction::Exit,"exit tie no benefit");
    c.incremental_outcomes={{101,20,true},{10,100,false}};
    check(assess_continuation(c).action==PositionAction::Unknown,"unknown absent asof outcomes");
    c.incremental_outcomes={{10,20,true}}; c.quote_valid=false;
    check(assess_continuation(c).action==PositionAction::Unknown,"unknown without executable quote");
    c.quote_valid=true; c.exposure_feasible=false;
    check(assess_continuation(c).action==PositionAction::Exit,"exit infeasible exposure");
    c.exposure_feasible=true; c.incremental_outcomes={{10,inf,true}};
    check(assess_continuation(c).action==PositionAction::Unknown,"unknown nonfinite continuation");
    c.incremental_outcomes={{10,20,true}}; c.immediate_exit_value=nan;
    check(assess_continuation(c).action==PositionAction::Unknown,"unknown invalid liquidation");
    c.immediate_exit_value=-20;c.incremental_outcomes={{10,-1,true}};
    check(assess_continuation(c).action==PositionAction::Exit,"fees above proceeds must not strand an impaired option");
    // Independent exhaustive objective oracle: fixed fees, per-unit fees,
    // mixed-loss scenarios and whole-lot constraints, including abstention.
    for (int gain=1;gain<=25;++gain) for (int fee=0;fee<=4;++fee) {
        p=base(); p.entry_fee_per_order=fee; p.exit_fee_per_order=fee;
        p.per_unit_entry_fee_rate=0.01; p.per_unit_exit_fee_rate=0.02;
        p.history={{10,static_cast<double>(gain),true},{20,-8,true},{30,1,true}};
        a=allocate(p);
        long double best=0;
        for (int q=10;q<=100;q+=10) {
            if (q*10.3L+2*fee>1000) continue;
            long double objective=0;
            bool feasible=true;
            for (double outcome:{static_cast<double>(gain),-8.0,1.0}) {
                const long double wealth=1000+q*(outcome-0.1L-(10+outcome)*0.02L)-2*fee;
                if (wealth<=0) { feasible=false; break; }
                objective+=std::log(wealth/1000)/3;
            }
            if (feasible && objective>best) best=objective;
        }
        long double actual=0;
        if (a.approved) for (double outcome:{static_cast<double>(gain),-8.0,1.0})
            actual+=std::log((1000+a.quantity*(outcome-0.1L-(10+outcome)*0.02L)-2*fee)/1000)/3;
        check(std::abs(actual-best)<1e-14L,"allocation matches exhaustive empirical objective");
        check(!a.approved || (a.quantity<=p.available_depth && a.commitment<=p.available_funds),"oracle grid wallet and depth bounds");
    }
    p=base(); p.available_funds=std::numeric_limits<double>::max();
    p.available_depth=std::numeric_limits<int>::max(); p.lot_size=1;
    check(allocate(p).quantity==std::numeric_limits<int>::max(),"integer capacity bounded without overflow");
    p=base(); p.history.clear(); p.exploration_allowed=true; p.available_funds=100;
    check(!allocate(p).approved,"exploration total-loss wealth must stay positive");
    p=base(); p.history.clear(); p.exploration_allowed=true; p.quote_valid=false;
    check(!allocate(p).approved,"exploration needs valid current quote");
    p=base(); p.history={{10,-1,true},{20,-2,true}}; p.exploration_allowed=true;
    check(!allocate(p).approved,"exploration cannot override mature negative edge");
    p=base();p.model_validated=false;
    check(!allocate(p).approved,"two outcomes cannot activate an unvalidated model");
    p.exploration_allowed=true;a=allocate(p);
    check(a.approved&&a.exploratory&&a.quantity==p.lot_size,"unvalidated evidence remains provisional exchange-lot exploration");
    // Cooldown re-exploration prevents permanent 2-loss lockout while preserving immediate denial.
    p=base(); p.model_validated=false; p.history={{10,-1,true},{20,-2,true}}; p.exploration_allowed=true; p.exploration_cooldown_ms=1000;
    p.asof_ms=100; check(!allocate(p).approved,"cooldown not elapsed still denies negative provisional evidence");
    p.asof_ms=1020; a=allocate(p);
    check(a.approved&&a.exploratory&&a.quantity==p.lot_size&&a.reason.find("cooldown")!=std::string::npos,
          "elapsed cooldown permits single-lot re-exploration probe");
    // Chronological walk-forward OOS validation.
    p=base(); p.history={{10,2,true},{20,2,true},{30,2,true},{40,2,true},{50,2,true}};
    check(!validate_empirical_model(p).activated,"insufficient samples cannot activate walk-forward model");
    p.history={{10,4,true},{20,4,true},{30,4,true},{40,4,true},{50,-9,true},{60,-9,true}};
    p.asof_ms=100;
    check(!validate_empirical_model(p).activated,"negative OOS suffix must not activate even with positive train prefix");
    p.history={{10,2,true},{20,3,true},{30,2,true},{40,3,true},{50,2,true},{60,3,true}};
    auto vs=validate_empirical_model(p);
    check(vs.activated && vs.oos_trades==2 && vs.mean_oos_log_growth>0,"positive chronological OOS activates model");
    std::cout << "PASS " << assertions << " assertions\n";
}
