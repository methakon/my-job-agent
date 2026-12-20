#include "engine/paper_account.hpp"
#include <iostream>
#include <limits>
#include <cmath>

static int checks=0, failures=0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::cerr << "FAIL " << __LINE__ << ": " #x "\n"; } } while(0)
int main() {
    using namespace native_trading;
    PaperAccount a{true,true,"PAPER",10000,500,2500};
    CHECK(paper_funds(a).available == 8000);
    a.realised_net=-1000; CHECK(paper_funds(a).available == 6500);
    a.known=false; CHECK(!paper_funds(a).known);
    a.known=true; a.mode="LIVE"; CHECK(!paper_funds(a).known);
    a.mode="PAPER"; a.enabled=false; CHECK(!paper_funds(a).known);
    a.enabled=true; a.deposit=std::numeric_limits<double>::infinity(); CHECK(!paper_funds(a).known);
    a.deposit=10000; a.committed=-1; CHECK(!paper_funds(a).known);
    a.committed=20000; CHECK(paper_funds(a).known && paper_funds(a).available==0);
    PaperFees fees;
    CHECK(fees.order(100,25,true)>0);
    CHECK(fees.order(100,25,false)>fees.order(100,25,true));
    CHECK(std::abs(fees.order(100,25,true)-(fees.fixed()+2500*fees.unit_rate(true)))<1e-10);
    CHECK(std::isnan(fees.order(0,25,true)));
    CHECK(std::isnan(fees.order(100,0,true)));
    fees.exchange_rate=-0.00001; CHECK(std::isnan(fees.order(100,25,true)));
    fees.exchange_rate=0.000355; fees.brokerage=-1; CHECK(std::isnan(fees.order(100,25,false)));
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
