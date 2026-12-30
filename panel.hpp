#pragma once
#include "paint.hpp"

namespace pulse {
enum Action {
    None, Refresh, Preferences, Hide, Done, ToggleSample, PreviousYear, NextYear,
    Daily, Weekly, Total, Connection, Opacity, Motion, Pin, KeepLast, Quit, Retry,
    AutoPort, ApplyPort, PortField, Back, Accent=40, Cell=100
};
struct Options {
    int accent=0, opacity=83, port=0;
    bool motion=true, pin=false, keep=true;
};
struct Area {int id; Rect r;};
struct Panel {
    enum Page {Home,Settings,Connect} page=Home;
    Options options;
    PulseData source=empty(Connecting),demo=empty(Live);
    Calendar calendar;
    std::vector<Area> areas;
    int hover=0,pressed=0,pinned=0,year=0,mode=Daily,today=0;
    int autoColor=preset[0];
    int64_t now=0;
    bool sample=false, appOpen=false, reduce=false, savingPower=false;
    bool refreshing=false,highContrast=false;
    wstring portText;
    bool portFocus=false;
    float entry=1;
    const PulseData& data()const{return sample?demo:source;}
    bool snapshot()const{return data().updated>0;}
    bool stale()const{return snapshot()&&data().state!=Live&&data().state!=Incomplete;}
    bool fireOn()const{
        auto& d=data();
        if(d.streak<=0)return false;
        return d.count==0||(d.days[d.count-1].date==today&&d.days[d.count-1].tokens>0);
    }
    bool animate()const{return options.motion&&!reduce&&!savingPower&&!highContrast;}
    Color accent(float alpha=1)const{
        if(highContrast)return col(0xffffff,alpha);
        return col(options.accent?preset[options.accent-1]:autoColor,alpha);
    }
    void clock(){
        now=unixTime();
        int date=localDate();
        if(date!=today){
            if(!year||year==today/10000)year=date/10000;
            today=date;
            if(sample)demo=preview(today,now);
            rebuild();
        }
    }
    void rebuild(){
        if(year!=calendar.yearNumber||!snapshot()){
            pinned=0;
            if(hover>=Cell)hover=0;
        }
        if(year>today/10000||!year)year=today/10000;
        calendar.build(data(),year,today);
    }
    void toggleSample(){
        sample=!sample;
        if(sample)demo=preview(today,now);
        year=today/10000;pinned=hover=pressed=0;mode=Daily;rebuild();
    }
    void accept(const PulseData& next){
        refreshing=false;
        bool lost=next.state==Waiting||next.state==Disconnected||next.state==Denied;
        if(lost&&options.keep&&source.updated>0)source.state=next.state;
        else{
            if(!sample&&(!next.updated||!source.updated))year=today/10000;
            source=next;
        }
        if(!sample)rebuild();
    }
    void forget(){
        if(source.state!=Live&&source.state!=Incomplete)source=empty(source.state);
        rebuild();
    }
    int selected()const{return pinned>=Cell?pinned:hover;}
    void pinCell(int id){
        if(id>=Cell&&id<Cell+calendar.columns*(mode==Weekly?1:7))
            pinned=pinned==id?0:id;
        else pinned=0;
    }
    void hit(int id,Rect r){areas.push_back({id,r});}
    int pick(float x,float y)const{
        for(auto it=areas.rbegin();it!=areas.rend();++it)if(inside(it->r,x,y))return it->id;
        return None;
    }
    void button(Paint& p,int id,Rect r,const wstring& text,bool primary=false){
        float a=pressed==id?.25f:hover==id?.16f:.075f;
        Color bg=primary?accent(pressed==id?.72f:hover==id?.88f:1):col(paper,a);
        p.box(r,(r.bottom-r.top)/2,bg,col(paper,primary?0.f:.08f));
        p.centered(text,(r.left+r.right)/2,(r.top+r.bottom)/2-1,r.right-r.left-4,12.5,
                   primary?col(0x101722):col(paper),600);
        hit(id,r);
    }
    void icon(Paint& p,int id,float x,float y,bool disabled=false){
        Color c=col(paper,disabled?.22f:hover==id?1.f:.8f);
        if(!disabled){
            if(hover==id)p.circle(x,y,14,col(paper,pressed==id?.18f:.09f));
            hit(id,RectF(x-15,y-15,x+15,y+15));
        }
        if(id==Hide)p.line(x-6,y,x+6,y,c,1.7);
        else if(id==Refresh){
            p.arc(x,y,6.4f,.79f,c,1.65f);
            p.line(x-9.4f,y+2.6f,x-6.4f,y-1.6f,c);
            p.line(x-6.4f,y-1.6f,x-2.6f,y+1.6f,c);
        }else if(id==Preferences){
            for(int i:{-1,1}){
                float a=x+3*i,b=y-3.5f*i;
                p.line(x-7,b,a-2.4f,b,c);
                p.circle(a,b,2.4f,c,1.5f);
                p.line(a+2.4f,b,x+7,b,c);
            }
        }else{
            float k=id==NextYear?1:-1;
            p.line(x-k*2,y-4,x+k*2,y,c);
            p.line(x+k*2,y,x-k*2,y+4,c);
        }
    }
    wstring status()const{
        if(sample)return L"Preview  ·  Sample data";
        if(refreshing)return L"Refreshing…";
        if(stale())return L"Offline  ·  Last known values";
        switch(source.state){
        case Live:return L"Live";
        case Connecting:return L"Connecting…";
        case SignedOut:return L"Sign in required";
        case WrongLogin:return L"ChatGPT sign-in required";
        case Incomplete:return L"Partial data";
        case Waiting:return appOpen?L"No local connection":L"Waiting for Codex";
        case Denied:return L"Connection blocked";
        case Unavailable:return L"Usage unavailable";
        default:return L"Disconnected";
        }
    }
    wstring message()const{
        if(sample)return L"Sample data only. Your connected account is unchanged.";
        if(source.state==Live)return options.port?L"Connected to Codex on this PC via the selected local port.":L"Connected to Codex on this PC via the local socket.";
        switch(source.state){
        case Waiting:return appOpen?L"Codex is open, but no local socket is available.":L"Waiting for a local Codex connection. Pulse will retry automatically.";
        case Connecting:return L"Checking the local Codex connection…";
        case WrongLogin:return L"Select a ChatGPT account in Codex to view plan usage.";
        case SignedOut:return L"Sign in to ChatGPT in Codex. Pulse will reconnect automatically.";
        case Unavailable:return L"Codex did not return usage. Check the client version and connection.";
        case Denied:return L"Windows denied the connection. Check the local endpoint.";
        case Incomplete:return L"Some usage details are unavailable. Missing values are shown as dashes.";
        case Disconnected:return L"Cannot reach the local Codex endpoint. Retrying automatically.";
        default:return L"No activity reported for this period.";
        }
    }
    void heading(Paint& p){
        float heights[]={4,8,11,6,3};
        for(int i=0;i<5;++i){
            float x=28+4.4f*i,h=heights[i];
            p.line(x,29-h,x,29+h,accent(.74f+.06f*i),2.85f);
        }
        p.text(L"Pulse",55,28,64,18,col(paper),600);
        p.line(116,22,116,36,col(paper,.17f),1);
        if(page!=Home){
            p.text(page==Settings?L"Settings":L"Connection",132,28,300,14,col(muted),500);
            button(p,Done,RectF(696,14,766,44),L"Done",true);
            return;
        }
        const auto& d=data();
        Color dot=sample?accent():refreshing||d.state==Connecting?col(muted):d.state==Live?col(0x59d9a1):
                  d.state==Waiting&&!appOpen?col(0x99a5b8):col(0xffbf72);
        p.circle(135,29,3.3f,dot);
        wstring s=status();
        if(d.state==Live&&!sample&&!refreshing){
            auto minutes=std::max<int64_t>(0,(now-d.updated)/60);
            s+=L"  ·  "+(minutes?to_wstring(minutes)+L" min ago":wstring(L"Just updated"));
        }
        p.text(s,146,28,370,12.5,col(muted),500);
        if(sample)button(p,ToggleSample,RectF(564,14,675,44),L"Exit preview");
        else icon(p,Refresh,680,29);
        icon(p,Preferences,716,29);
        icon(p,Hide,752,29);
    }
    void counters(Paint& p){
        const auto& d=data();
        float fade=stale()?.66f:1.f;
        for(int i=0;i<2;++i){
            float x=i?327:64;
            const auto& q=d.quotas[i];
            bool known=i<d.quotaCount;
            bool expired=known&&q.reset>0&&q.reset<=now;
            int value=known&&!expired?100-q.used:-1;
            Color a=accent(fade);
            p.circle(x,ringY,34,col(paper,.105f),5.7f);
            if(value>0)p.arc(x,ringY,34,entry*value/100.f,a,5.7f);
            auto text=value<0?wstring(L"—"):to_wstring(value)+L"%";
            p.centered(text,x,ringY-1,64,value==100?17:19,col(value<0?muted:paper,fade),600);
            p.text(!known&&d.quotaCount?L"No second limit":quotaTitle(q.minutes,i,!d.quotaCount),
                 x+51,87,161,16,col(paper,fade),600);
            wstring reset=L"Reset unavailable";
            if(known&&q.reset>0)reset=expired?L"Awaiting sync":L"Resets in "+durationText(q.reset-now);
            if(!known)reset=d.quotaCount?L"Not reported":L"Resets in —";
            p.text(reset,x+51,111,165,13.5,col(muted,fade),400);
        }
        for(float x:{268.f,530.f})p.line(x,73,x,125,col(paper,.115f),1);
        p.circle(fireX,ringY,34,col(paper,.105f),5.7f);
        if(fireOn()){
            p.circle(fireX,ringY,31,col(0xff9a32,.095f*fade));
            p.arc(fireX,ringY,34,entry,col(amber,fade),5.7f);
        }
        p.text(L"Current streak",638,86,136,15.5,col(paper,fade),600);
        wstring streak=d.streak<0?L"—":to_wstring(d.streak)+(d.streak==1?L" day":L" days");
        p.text(streak,638,111,138,20,col(d.streak<0?muted:paper,fade),600);
        p.line(26,153,W-26,153,col(paper,.115f),1);
    }
    Color tone(int64_t n,int64_t peak,bool future=false)const{
        if(future)return col(paper,.038f);
        if(n<0)return col(paper,.078f);
        if(n==0)return col(paper,.155f);
        float ratio=std::sqrt(float(n)/float(std::max<int64_t>(1,peak)));
        Color a=accent();
        auto c=blend(blend(col(0x0d1523),a,.31f),a,.08f+std::floor(4.99f*ratio)/4.4f);
        c.a=stale()?.67f:.99f;
        return c;
    }
    void day(Paint& p,int i,bool interactive) {
        const auto& d=calendar.cells[i];
        if(!d.date)return;
        float step=(W-pad*2)/calendar.columns;
        float x=pad+step*(i/7),y=gridY+13.9f*(i%7),sz=step-2.55f;
        bool focus=i==selected()-Cell;
        Color edge=i==calendar.todayIndex?accent(.86f):col(paper,0);
        if(focus)edge=col(paper);
        p.box(RectF(x,y,x+sz,y+sz),3.35f,tone(d.tokens,calendar.peak,d.date>today),edge,focus?1.7f:1.1f);
        if(interactive&&d.date<=today&&calendar.known)hit(Cell+i,RectF(x-1,y-1,x+sz+1,y+sz+1));
    }
    void activity(Paint& p){
        auto& cal=calendar;
        p.text(L"Token activity",pad,181,137,17,col(paper),600);
        if(data().lifetime>=0)
            p.text(compact(data().lifetime)+L" all time",157,182,239,13,col(muted),400);
        icon(p,PreviousYear,417,182,!data().count||data().days[0].date/10000>=year);
        p.centered(to_wstring(year),459,181,50,13.5,col(paper),600);
        icon(p,NextYear,501,182,year>=today/10000);
        p.box(RectF(536,165,766,199),17,col(0x050a12,.27f),col(paper,.08f));
        const wchar_t* labels[]={L"Daily",L"Weekly",L"Total"};
        for(int i=0;i<3;i++){
            int id=Daily+i;
            float x=539+75*i;
            Rect r=RectF(x,168,x+74,196);
            if(mode==id||hover==id)
                p.box(r,14,col(paper,mode==id?.145f:.064f),col(paper,mode==id?.08f:0.f));
            p.centered(labels[i],x+37,181,74,13,col(id==mode?paper:muted),id==mode?600:400);
            hit(id,r);
        }
        float step=(W-pad*2)/cal.columns;
        float sz=step-2.55f;
        constexpr float bottom=gridY+95;
        int selected=this->selected()-Cell;
        if(mode==Daily){
            for(int i=0;i<cal.columns*7;i++)day(p,i,true);
        }else if(mode==Weekly){
            for(int i=0;i<cal.columns;i++){
                auto& w=cal.weeks[i];
                float x=pad+i*step;
                float h=w.sum?float(w.sum)/cal.peakWeek*90+4:4;
                auto color=tone(w.known?w.sum:-1,cal.peakWeek,!w.first);
                p.box(RectF(x,bottom-h,x+sz,bottom),std::min(sz/2,h/2),color,col(paper,i==selected?.9f:0.f));
                if(w.first&&cal.known)hit(Cell+i,RectF(x-1,gridY,x+step-1,bottom+1));
            }
        }else{
            for(int i=0;i<4;i++)p.line(pad,gridY+3+i*30,W-pad,gridY+3+i*30,col(paper,.08f),1);
            float prevX=-1,prevY=0;
            float dx=step/7;
            for(int i=cal.offset;i<=cal.lastIndex;i++){
                auto& d=cal.cells[i];
                float x=pad+i*dx;
                if(cal.known)hit(Cell+i,RectF(x,gridY,x+dx,bottom+1));
                if(d.running<0){prevX=-1;continue;}
                float y=bottom-3-88*float(d.running)/std::max<int64_t>(1,cal.sum);
                p.line(x,bottom-2,x,y,accent(.10f),dx);
                if(prevX>0)p.line(prevX,prevY,x,y,accent(),2.3f);
                else p.circle(x,y,1.8f,accent());
                if(i==selected)p.circle(x,y,4.2f,col(paper));
                prevX=x;prevY=y;
            }
        }
        for(int i=0;i<12;i++)
            p.text(months[i],pad+step*cal.monthCols[i],321,42,12,col(muted));
        if(!cal.known&&!sample){
            if(!snapshot()){
                p.box(RectF(293,236,499,281),22,col(0x151f2f,.96f),col(paper,.15f));
                button(p,ToggleSample,RectF(299,241,493,276),L"Preview with sample data");
            }else{
                p.box(RectF(269,239,523,277),19,col(0x161e2d,.97f));
                p.centered(L"No daily data for "+to_wstring(year),W/2,257,242,13,col(muted));
            }
        }
    }
    void footer(Paint& p){
        const auto& c=calendar;
        int i=this->selected()-Cell;
        bool selected=i>=0&&i<c.columns*(mode==Weekly?1:7);
        wstring s;
        if(mode==Weekly&&selected){
            const auto& w=c.weeks[i];
            if(w.first&&w.last)s=label(w.first)+L" – "+label(w.last)+L"    ";
            s+=w.known?exact(w.sum)+L" tokens  ·  "+to_wstring(w.known)+L" days reported":L"No data";
        }else if(selected){
            const auto& d=c.cells[i];
            if(d.date){
                s=label(d.date)+L", "+to_wstring(year)+L"    ";
                int64_t n=mode==Total?d.running:d.tokens;
                s+=n<0?L"No data":exact(n)+(mode==Total?L" tokens year to date":L" tokens");
            }
        }else if(stale()){
            int64_t m=std::max<int64_t>(0,(now-source.updated)/60);
            s=L"Last sync  ·  "+(m<1?wstring(L"Less than a minute ago"):m<60?to_wstring(m)+L" min ago":
                  m<1440?to_wstring(m/60)+L" hr ago":to_wstring(m/1440)+L" days ago");
            s+=L"   ·   Waiting for Codex";
        }else if(!snapshot()||data().state==Incomplete)s=message();
        else if(c.known){
            if(mode==Total)s=compact(c.sum)+L" tokens  ·  "+to_wstring(year)+L" recorded total";
            else if(mode==Weekly)s=L"Peak week   "+compact(c.peakWeek)+L" tokens";
            else if(c.todayIndex>=0&&c.cells[c.todayIndex].tokens>=0)
                s=L"Today   "+compact(c.cells[c.todayIndex].tokens)+L" tokens";
            else s=to_wstring(c.known)+L" days reported";
        }else s=message();
        if(pinned>=Cell)s=L"Pinned   ·   "+s;
        p.text(s,26,354,553,12.5,col(muted));
        if(!sample&&source.state!=Live){
            button(p,Connection,RectF(591,340,694,371),L"Connection");
            button(p,Retry,RectF(703,340,766,371),L"Retry");
        }else if(mode==Daily){
            p.text(L"Less",601,354,33,12,col(muted));
            for(int n=0;n<6;n++){
                float x=635+n*15;
                p.box(RectF(x,349,x+11,360),3,tone(n*n,25));
            }
            p.text(L"More",732,354,38,12,col(muted));
        }else p.text(to_wstring(c.known)+L" days reported",590,354,175,12,col(muted),400,Right);
    }
    void toggle(Paint& p,int id,float y,const wchar_t* title,bool on) {
        p.text(title,422,y,242,14,col(paper),500);
        p.box(RectF(704,y-11,746,y+11),11,on?accent():col(paper,.145f),col(paper,hover==id?.6f:.09f));
        p.circle(on?735:715,y,8.5f,on?col(0x151d27):col(paper));
        hit(id,RectF(415,y-21,750,y+21));
    }
    void settings(Paint& p){
        p.box(RectF(25,62,388,265),17,col(paper,.044f),col(paper,.093f));
        p.box(RectF(404,62,767,265),17,col(paper,.044f),col(paper,.093f));
        p.text(L"Appearance",44,87,180,16,col(paper),600);
        p.text(L"Accent",44,123,110,14,col(muted));
        for(int i=0;i<6;i++){
            float x=173+36*i;
            Color a=col(i?preset[i-1]:autoColor);
            p.circle(x,124,11,a);
            if(i==0){
                p.circle(x,124,8,col(0x161e2d));
                p.centered(L"A",x,123,16,10,col(paper),600);
            }
            if(i==options.accent||hover==Accent+i)p.circle(x,124,14,col(paper,i==options.accent?.95f:.38f),1.5f);
            hit(Accent+i,RectF(x-16,108,x+16,140));
        }
        p.text(options.accent?L"Custom color":L"Automatic  ·  Windows accent",44,154,300,12,col(muted));
        p.line(44,175,368,175,col(paper,.085f),1);
        p.text(L"Opacity",44,201,125,14,col(paper),500);
        p.text(to_wstring(options.opacity)+L"%",260,201,105,14,col(muted),400,Right);
        float x=51+(options.opacity-60)*310.f/40;
        p.line(51,235,361,235,col(paper,.17f),5);
        p.line(51,235,x,235,accent(),5);
        p.circle(x,235,hover==Opacity?9:8,col(paper));
        hit(Opacity,RectF(39,217,373,251));
        p.text(L"Behavior",422,87,190,16,col(paper),600);
        toggle(p,Motion,126,L"Animations",options.motion);
        toggle(p,Pin,170,L"Always on top",options.pin);
        toggle(p,KeepLast,214,L"Keep last view offline",options.keep);
        p.text(L"Usage stays in memory until you quit.",422,243,330,12,col(muted));
        button(p,Connection,RectF(26,281,214,317),L"Connection settings");
        p.text(options.port?L"Local port  "+to_wstring(options.port):L"Automatic  ·  Local socket",230,298,290,13,col(muted));
        button(p,ToggleSample,RectF(551,281,672,317),sample?L"Exit preview":L"Preview");
        button(p,Quit,RectF(680,281,766,317),L"Quit");
        p.text(highContrast?L"Windows contrast mode is active.":reduce?L"Windows has disabled animations.":
                    savingPower?L"Continuous animations pause on battery.":L"Drag the header to move   ·   Esc to return   ·   Minimize to the system tray",
               27,352,735,12.5,col(muted));
    }
    int portValue()const{
        int v=0;
        for(auto c:portText)v=v*10+(c-L'0');
        return v>0&&v<=65535?v:0;
    }
    void connection(Paint& p){
        p.text(L"Connect to a running Codex app server",27,82,700,22,col(paper),600);
        p.text(L"Pulse only reads usage. It never starts Codex, sends prompts or asks for your password.",28,114,742,14,col(muted));
        p.box(RectF(26,140,766,215),15,col(paper,.052f),col(paper,.1f));
        p.text(L"Local socket",45,162,200,15,col(paper),600);
        p.text(L"Uses CODEX_HOME or your default Codex folder. No open network port is needed.",45,189,586,13,col(muted));
        button(p,AutoPort,RectF(642,161,748,195),!options.port?L"Selected":L"Use socket",!options.port);
        p.box(RectF(26,226,766,301),15,col(paper,.052f),col(paper,.1f));
        p.text(L"Local WebSocket",45,248,200,15,col(paper),600);
        p.text(L"Only for a trusted listener already running on 127.0.0.1.",45,275,408,13,col(muted));
        p.text(L"Port",456,262,36,13,col(muted));
        Rect field=RectF(495,246,612,282);
        p.box(field,10,col(0x070b11,.4f),portFocus?accent():col(paper,.17f));
        p.centered(portText.empty()&&!portFocus?L"1 – 65535":portText+(portFocus?L"│":L""),554,263,110,14,col(paper));
        hit(PortField,field);
        if(portValue())button(p,ApplyPort,RectF(626,246,748,282),L"Use port",true);
        else p.centered(L"Use port",688,263,116,13,col(muted,.66f));
        p.text(portFocus?L"Enter a port number, then press Enter. Esc cancels the edit.":message(),
            28,344,605,13,col(muted));
        button(p,Back,RectF(654,327,765,362),L"Settings");
    }
    void draw(Paint& p){
        areas.clear();
        heading(p);
        if(page==Settings)settings(p);
        else if(page==Connect)connection(p);
        else{counters(p);activity(p);footer(p);}
    }
};
} // namespace pulse
