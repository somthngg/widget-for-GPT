#pragma once
#include "bridge.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <string>

namespace pulse {
using std::wstring;
using std::to_wstring;
using namespace std::chrono;
constexpr const wchar_t* months[] = {L"Jan",L"Feb",L"Mar",L"Apr",L"May",L"Jun",
                                     L"Jul",L"Aug",L"Sep",L"Oct",L"Nov",L"Dec"};

inline int key(sys_days day) {
    auto d = year_month_day(day);
    return int(d.year())*10000 + unsigned(d.month())*100 + unsigned(d.day());
}

inline wstring label(int date) {
    return wstring(months[date/100%100 - 1]) + L" " + to_wstring(date%100);
}

inline wstring exact(int64_t value) {
    if (value < 0) return L"—";
    auto s = to_wstring(value);
    for (int i = int(s.size())-3; i>0; i-=3) s.insert(i,L",");
    return s;
}

inline wstring compact(int64_t value) {
    if (value < 10000) return exact(value);
    const wchar_t* names[] = {L"", L" thousand", L" million", L" billion", L" trillion", L" quadrillion", L" quintillion"};
    int unit = 0;
    double v = double(value);
    while (v >= 999.995 && unit < 6) { v /= 1000; ++unit; }
    wchar_t text[64];
    std::swprintf(text,64,L"%.2f",v);
    wstring number(text);
    while (number.back() == L'0') number.pop_back();
    if (number.back() == L'.') number.pop_back();
    return number + names[unit];
}

inline wstring durationText(int64_t secondsLeft) {
    if (secondsLeft <= 0) return L"Awaiting sync";
    int64_t m = (secondsLeft+59)/60;
    if (m>=1440) return to_wstring(m/1440)+L"d "+to_wstring((m/60)%24)+L"h";
    if (m>=60) return to_wstring(m/60)+L"h "+to_wstring(m%60)+L"m";
    return to_wstring(m)+L"m";
}

inline wstring quotaTitle(int minutes, int index, bool placeholder) {
    if (placeholder) return index ? L"Weekly limit" : L"5-hour limit";
    if (minutes==10080) return L"Weekly limit";
    if (minutes==1440) return L"Daily limit";
    if (minutes<=0) return index ? L"Other limit" : L"Usage limit";
    if (minutes%1440==0) return to_wstring(minutes/1440)+L"-day limit";
    if (minutes%60==0) return to_wstring(minutes/60)+L"-hour limit";
    return to_wstring(minutes)+L"-min limit";
}

// A leap year beginning on Sunday intersects 54 Monday-based weeks.
struct Calendar {
    struct Cell { int date=0; int64_t tokens=-1, running=-1; };
    struct Week { int first=0,last=0,known=0; int64_t sum=0; };
    std::array<Cell,378> cells{};
    std::array<Week,54> weeks{};
    std::array<int,12> monthCols{};
    int offset=0, columns=0, yearNumber=0, known=0, lastIndex=-1, todayIndex=-1;
    int64_t peak=0, peakWeek=0, sum=0;
    static int64_t add(int64_t a,int64_t b){
        return a+std::min(b,std::numeric_limits<int64_t>::max()-a);
    }
    void build(const PulseData& data,int y,int today) {
        *this = Calendar{};
        yearNumber = y;
        const sys_days start = year{y}/January/1;
        const sys_days end = year{y+1}/January/1;
        offset = weekday{start}.iso_encoding()-1;
        columns = (offset+int((end-start).count())+6)/7;
        int j = 0;
        for (auto date=start;date<end;date+=days{1}) {
            int i = offset + int((date-start).count());
            auto& cell=cells[i];
            auto& week=weeks[i/7];
            int d=key(date);
            cell.date=d;
            if(d%100==1) monthCols[d/100%100-1]=i/7;
            if(d==today) todayIndex=i;
            if(d>today) continue;
            if(!week.first)week.first=d;
            week.last=d;
            lastIndex=i;
            while(j<data.count && data.days[j].date<d)++j;
            if(j>=data.count || data.days[j].date!=d || data.days[j].tokens<0)continue;
            cell.tokens=data.days[j].tokens;
            sum=add(sum,cell.tokens);
            cell.running=sum;
            peak=std::max(peak,cell.tokens);
            ++known; ++week.known;
            week.sum=add(week.sum,cell.tokens);
            peakWeek=std::max(peakWeek,week.sum);
        }
    }
};

inline PulseData empty(int state) {
    PulseData p{};
    p.streak=-1;
    p.lifetime=-1;
    p.state=state;
    return p;
}

// Only selected explicitly. The active data source never receives this object.
inline PulseData preview(int today, int64_t now) {
    auto p=empty(Live);
    p.quotaCount=2;
    p.quotas[0]={300,32,now+8040};
    p.quotas[1]={10080,46,now+288000};
    p.streak=14;
    p.lifetime=1248329000;
    p.updated=p.activityUpdated=now;
    sys_days end=year{today/10000}/month{unsigned(today/100%100)}/day{unsigned(today%100)};
    uint32_t seed=2087;
    for (int i=729;i>=0;--i) {
        seed=1664525u*seed+1013904223u;
        int chance=std::clamp(72-i/5,20,78);
        const auto d=end-days{i};
        if(weekday{d}.iso_encoding()>5)chance-=16;
        bool active=(i<14)||(i>14&&int(seed%100)<chance);
        int64_t n=active?int64_t(1500+std::pow((seed>>9)/8388608.,3)*18500000):0;
        p.days[p.count++]={key(d),n};
    }
    return p;
}
} // namespace pulse
