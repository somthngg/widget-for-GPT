#include "../calendar.hpp"
#include <cassert>
using namespace pulse;

int main() {
    Calendar cal;
    auto p=empty(Live);
    cal.build(p,2012,20121231);
    assert(cal.columns==54 && cal.cells[371].date==20121231);
    assert(cal.known==0 && cal.cells[6].tokens==-1);
    p.days[0]={20240228,0};
    p.days[1]={20240229,130};
    p.days[2]={20240303,50};
    p.days[3]={20240304,10};
    p.count=4;
    cal.build(p,2024,20240303);
    assert(cal.cells[59].date==20240229 && cal.cells[59].tokens==130);
    assert(cal.cells[58].tokens==0 && cal.cells[60].tokens==-1);
    assert(cal.known==3 && cal.sum==180 && cal.peakWeek==180);
    assert(cal.cells[cal.todayIndex].running==180);
    for (int y=1990;y<=2400;++y) {
        cal.build(p,y,y*10000+1231);
        assert(cal.cells[cal.offset].date==y*10000+101);
        assert(cal.lastIndex==cal.todayIndex && cal.columns<=54);
        assert(cal.cells[cal.lastIndex].date==y*10000+1231);
    }
    assert(compact(12480000)==L"12.48 million");
    assert(compact(1000000000)==L"1 billion");
    assert(exact(0)==L"0" && exact(-1)==L"—");
    assert(durationText(0)==L"Awaiting sync");
    assert(durationText(1)==L"1m" && durationText(3600)==L"1h 0m");
    assert(quotaTitle(10080,0,false)==L"Weekly limit");
    auto demo=preview(20261230,100);
    assert(demo.streak==14 && demo.days[demo.count-15].tokens==0);
}
