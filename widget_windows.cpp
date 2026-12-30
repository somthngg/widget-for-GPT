#include "renderer.hpp"
#include <cstring>
#include <memory>

namespace pulse {
constexpr wchar_t windowClass[]=L"Pulse.LocalUsage.Window";
constexpr wchar_t settingsKey[]=L"Software\\PulseWidget";
constexpr UINT_PTR ClockTimer=1, EntryTimer=2, RetryGraphics=3, BusyTimer=4;
std::atomic<HWND> destination{};
std::mutex inbox;
PulseData pending;
uint64_t generation=0;
uint32_t epoch=0;
bool clearBeforeDelivery=false;
void activate(int settings){
    // Invalidate queued snapshots before switching endpoints or hiding.
    uint32_t current;
    {
        std::lock_guard lock(inbox);
        current=++epoch;
        pending=empty(Connecting);
        clearBeforeDelivery=false;
    }
    goActivate(settings,current);
}

// No usage or account fields are persisted.
int readSetting(const wchar_t* name,int fallback) {
    DWORD n=0,size=sizeof(n);
    if(RegGetValueW(HKEY_CURRENT_USER,settingsKey,name,RRF_RT_REG_DWORD,nullptr,&n,&size)!=ERROR_SUCCESS)
        return fallback;
    return int(n);
}
void writeSetting(const wchar_t* name,int value) {
    DWORD v=DWORD(value);
    RegSetKeyValueW(HKEY_CURRENT_USER,settingsKey,name,REG_DWORD,&v,sizeof(v));
}

static bool codexVisible(){
    HANDLE list=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(list==INVALID_HANDLE_VALUE)return false;
    PROCESSENTRY32W e{sizeof(e)};
    bool found=false;
    for(BOOL ok=Process32FirstW(list,&e);ok;ok=Process32NextW(list,&e)){
        if(!_wcsicmp(e.szExeFile,L"Codex.exe")||!_wcsicmp(e.szExeFile,L"ChatGPT.exe")){
            found=true;break;
        }
    }
    CloseHandle(list);
    return found;
}

static HICON pulseIcon(){
    BITMAPV5HEADER h{};
    h.bV5Size=sizeof(h);h.bV5Width=32;h.bV5Height=-32;h.bV5Planes=1;
    h.bV5BitCount=32;h.bV5Compression=BI_BITFIELDS;
    h.bV5RedMask=0xff0000;h.bV5GreenMask=0xff00;h.bV5BlueMask=0xff;h.bV5AlphaMask=0xff000000;
    void* bits=nullptr;
    auto bmp=CreateDIBSection(nullptr,(BITMAPINFO*)&h,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bmp)return nullptr;
    auto px=static_cast<uint32_t*>(bits);
    int heights[]={4,9,13,7,3};
    for(int y=0;y<32;y++)for(int x=0;x<32;x++){
        int dx=std::max(0,std::abs(2*x-31)-13),dy=std::max(0,std::abs(2*y-31)-13);
        uint32_t c=dx*dx+dy*dy<=310?0xff15243b:0;
        for(int i=0;i<5;i++){
            int u=x-(6+5*i),v=std::max(0,std::abs(y-16)-heights[i]+2);
            if(u*u+v*v<=2)c=0xff73baff;
        }
        px[y*32+x]=c;
    }
    BYTE mask[128]{};
    ICONINFO icon{TRUE,0,0,CreateBitmap(32,32,1,1,mask),bmp};
    HICON result=CreateIconIndirect(&icon);
    DeleteObject(bmp);DeleteObject(icon.hbmMask);
    return result;
}

struct App {
    HWND wnd=nullptr;
    Renderer r;
    Panel ui;
    float scale=1;
    bool running=false,locked=false,screenOn=true,sleeping=false,trayAdded=false;
    bool track=false,closing=false,taskbarFallback=false;
    UINT taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    HPOWERNOTIFY display=nullptr;
    HICON icon=nullptr;
    int config=-1,renderErrors=0;
    ULONGLONG animationStart=0;
    int lastLitDay=0;
    uint64_t lastGeneration=0;
    POINT position{};

    void load(){
        Options& o=ui.options;
        o.accent=std::clamp(readSetting(L"Accent",0),0,5);
        o.opacity=std::clamp(readSetting(L"Opacity",83),60,100);
        o.motion=readSetting(L"Motion",1)!=0;
        o.keep=readSetting(L"KeepLast",1)!=0;
        o.port=std::clamp(readSetting(L"Port",0),0,65535);
        o.pin=readSetting(L"Topmost",0)!=0;
        RECT desk{};SystemParametersInfoW(SPI_GETWORKAREA,0,&desk,0);
        scale=GetDpiForSystem()/96.f;
        position.x=readSetting(L"Left",int(desk.right-24-W*scale));
        position.y=readSetting(L"Top",desk.top+24);
        ui.clock();
    }
    void save(){
        auto& o=ui.options;
        writeSetting(L"Accent",o.accent);writeSetting(L"Opacity",o.opacity);
        writeSetting(L"Motion",o.motion);writeSetting(L"KeepLast",o.keep);
        writeSetting(L"Port",o.port);writeSetting(L"Topmost",o.pin);
    }
    void system(){
        SYSTEM_POWER_STATUS power{};
        ui.savingPower=GetSystemPowerStatus(&power)&&(power.ACLineStatus==0||power.SystemStatusFlag==1);
        BOOL enabled=true; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
        ui.reduce=!enabled;
        HIGHCONTRASTW hc{sizeof(hc)};
        ui.highContrast=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
        DWORD color=0;BOOL opaque=0;
        ui.autoColor=preset[0];
        if(SUCCEEDED(DwmGetColorizationColor(&color,&opaque))){
            int a=(color>>16)&255,b=(color>>8)&255,c=color&255;
            int lo=std::min({a,b,c}),hi=std::max({a,b,c});
            if(hi-lo>=15){
                auto channel=[&](int n){return 105+(n-lo)*148/(hi-lo);};
                ui.autoColor=channel(a)<<16|channel(b)<<8|channel(c);
            }
        }
    }
    void place(){
        MONITORINFO m{sizeof(m)};
        GetMonitorInfoW(MonitorFromPoint(position,MONITOR_DEFAULTTONEAREST),&m);
        RECT desk=m.rcWork;
        scale=std::min({GetDpiForWindow(wnd)/96.f,(desk.right-desk.left)/W,(desk.bottom-desk.top)/H});
        int w=int(std::ceil(scale*W)),h=int(std::ceil(scale*H));
        position.x=std::clamp(position.x,desk.left,std::max(desk.left,desk.right-w));
        position.y=std::clamp(position.y,desk.top,std::max(desk.top,desk.bottom-h));
        SetWindowPos(wnd,ui.options.pin?HWND_TOPMOST:HWND_NOTOPMOST,position.x,position.y,w,h,
                     SWP_NOACTIVATE|SWP_NOOWNERZORDER);
        r.glass.position(wnd);
    }
    void tray(bool add){
        NOTIFYICONDATAW t{sizeof(t)};
        t.hWnd=wnd;t.uID=1;t.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;
        t.hIcon=icon;t.uCallbackMessage=WM_TRAY;
        wcscpy_s(t.szTip,128,L"Pulse  ·  Token activity");
        trayAdded=Shell_NotifyIconW(add?NIM_ADD:NIM_DELETE,&t)&&add;
    }
    void redraw(bool fade=false,bool ignite=false){
        if(!running||closing)return;
        try{
            if(!r.device)r.open(wnd,scale);
            r.render(ui,fade,ignite);
            renderErrors=0;
            KillTimer(wnd,RetryGraphics);
        }catch(HRESULT){
            r.close();
            if(++renderErrors<=3)SetTimer(wnd,RetryGraphics,700*renderErrors,nullptr);
            else{
                MessageBoxW(wnd,L"Windows could not create the composition surface. Restart Pulse after checking your graphics configuration.",L"Pulse",MB_OK|MB_ICONERROR);
                PostMessageW(wnd,WM_CLOSE,0,0);
            }
        }
    }
    void hover(int next){
        int prev=ui.hover;
        if(prev==next)return;
        ui.hover=next;
        if(ui.pinned&&(prev==None||prev>=Cell)&&(next==None||next>=Cell))return;
        if(running&&r.device&&ui.page==Panel::Home&&ui.mode==Daily&&
           (prev==None||prev>=Cell)&&(next==None||next>=Cell)){
            try{r.updateDays(ui,prev);return;}catch(HRESULT){r.close();}
        }
        redraw();
    }
    void schedule(){
        auto ms=duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
        SetTimer(wnd,ClockTimer,UINT(60005-ms%60000),nullptr);
    }
    void power(){
        bool enabled=!locked&&screenOn&&!sleeping&&IsWindowVisible(wnd)&&!IsIconic(wnd);
        int next=enabled?ui.options.port+(ui.savingPower?65536:0):-1;
        if(next!=config){
            config=next;
            activate(next);
        }
        if(enabled==running)return;
        running=enabled;
        if(!enabled){
            for(auto timer:{ClockTimer,EntryTimer,BusyTimer,RetryGraphics})KillTimer(wnd,timer);
            ui.hover=ui.pressed=None;
            ui.refreshing=false;ui.entry=1;track=false;
            r.pause();
            if(ui.source.updated)ui.accept(empty(Disconnected));
            if(!IsWindowVisible(wnd)||IsIconic(wnd))r.close();
        }else{
            ui.clock();system();schedule();redraw(true);
        }
    }
    void restore(){
        if(IsIconic(wnd)||!IsWindowVisible(wnd))ShowWindow(wnd,SW_RESTORE);
        SetForegroundWindow(wnd);
        power();
    }
    void menu(){
        HMENU m=CreatePopupMenu();
        if(!m)return;
        AppendMenuW(m,MF_STRING,1,IsWindowVisible(wnd)?L"Hide widget":L"Show widget");
        AppendMenuW(m,MF_STRING,2,L"Refresh");
        AppendMenuW(m,MF_STRING,3,L"Settings");
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        AppendMenuW(m,MF_STRING,4,L"Quit Pulse");
        POINT pt;GetCursorPos(&pt);SetForegroundWindow(wnd);
        int n=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,wnd,nullptr);
        DestroyMenu(m);PostMessageW(wnd,WM_NULL,0,0);
        switch(n){
        case 1:if(IsWindowVisible(wnd))action(Hide);else restore();break;
        case 2:restore();action(Refresh);break;
        case 3:restore();action(Preferences);break;
        case 4:action(Quit);break;
        }
    }
    void enter(){
        if(!ui.animate()||ui.page!=Panel::Home||!ui.snapshot())return;
        animationStart=GetTickCount64();
        ui.entry=0;
        SetTimer(wnd,EntryTimer,25,nullptr);
    }
    void action(int id){
        auto& o=ui.options;
        bool ignite=false;
        if(id>=Cell)return;
        if(id!=Refresh&&id!=Retry)ui.pinned=None;
        switch(id){
        case Refresh:case Retry:
            if(!ui.refreshing){
                ui.refreshing=true;goRefresh();
                SetTimer(wnd,BusyTimer,15000,nullptr);
            }
            break;
        case Preferences:case Back:ui.page=Panel::Settings;break;
        case ToggleSample:
            ui.page=Panel::Home;ui.toggleSample();ignite=ui.sample;
            enter();break;
        case Done:ui.page=Panel::Home;break;
        case Hide:
            if(!trayAdded)tray(true);
            if(trayAdded)ShowWindow(wnd,SW_HIDE);
            else{
                // Explorer may be unavailable, or tray icons disabled by policy.
                // Keep a taskbar button so this window can always be restored.
                if(!taskbarFallback){
                    taskbarFallback=true;
                    ShowWindow(wnd,SW_HIDE);
                    LONG_PTR styles=GetWindowLongPtrW(wnd,GWL_EXSTYLE);
                    SetWindowLongPtrW(wnd,GWL_EXSTYLE,(styles&~WS_EX_TOOLWINDOW)|WS_EX_APPWINDOW);
                }
                ShowWindow(wnd,SW_SHOWMINNOACTIVE);
            }
            power();
            return;
        case Quit:PostMessageW(wnd,WM_CLOSE,0,0);return;
        case PreviousYear:case NextYear:
            ui.year+=id==PreviousYear?-1:1;ui.rebuild();break;
        case Daily:case Weekly:case Total:ui.mode=id;break;
        case Connection:
            ui.page=Panel::Connect;ui.portText=o.port?to_wstring(o.port):L"";
            ui.portFocus=false;break;
        case PortField:ui.portFocus=true;break;
        case AutoPort:case ApplyPort:{
            int port=id==AutoPort?0:ui.portValue();
            if(id==ApplyPort&&!port)return;
            bool same=port==o.port;
            if(ui.sample)ui.toggleSample();
            ui.page=Panel::Home;ui.portFocus=false;
            o.port=port;
            if(!same){
                ui.accept(empty(Connecting));power();
            }else goRefresh();
            save();break;
        }
        case Pin:
            o.pin=!o.pin;SetWindowPos(wnd,o.pin?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,
               SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);save();break;
        case Motion:o.motion=!o.motion;save();break;
        case KeepLast:o.keep=!o.keep;if(!o.keep)ui.forget();save();break;
        case Opacity:save();break;
        default:
            if(id>=Accent&&id<Accent+6){o.accent=id-Accent;save();}
            else return;
        }
        ui.hover=None;
        redraw(id==Preferences||id==ToggleSample||id==Done||id==Connection||
               id==Back||id==Daily||id==Weekly||id==Total||id==PreviousYear||id==NextYear,ignite);
    }
    void opacity(float x){
        int next=std::clamp(int(std::round((x-51.f)*40.f/310.f))+60,60,100);
        if(next!=ui.options.opacity){ui.options.opacity=next;redraw();}
    }
    void keyDown(WPARAM key){
        if(key==VK_ESCAPE){
            if(ui.page==Panel::Connect&&ui.portFocus){ui.portFocus=false;ui.portText=ui.options.port?to_wstring(ui.options.port):L"";redraw();}
            else if(ui.page!=Panel::Home)action(Done);
            else if(ui.pinned){ui.pinCell(0);redraw();}
            else if(ui.sample)action(ToggleSample);
            else action(Hide);
        }else if(key==VK_F5)action(Refresh);
        else if(ui.page==Panel::Connect&&(ui.portFocus||key==VK_TAB)){
            if(key==VK_TAB)ui.portFocus=true;
            if(key==VK_BACK&&!ui.portText.empty())ui.portText.pop_back();
            if(key==VK_RETURN&&ui.portValue())action(ApplyPort);
            redraw();
        }else if(key==VK_LEFT&&ui.page==Panel::Home)action(ui.mode==Daily?Total:ui.mode-1);
        else if(key==VK_RIGHT&&ui.page==Panel::Home)action(ui.mode==Total?Daily:ui.mode+1);
        else if(key==VK_OEM_COMMA&&(GetKeyState(VK_CONTROL)&0x8000))action(Preferences);
    }
    void incoming(){
        PulseData update;bool clear;
        {
            std::lock_guard lock(inbox);
            if(lastGeneration==generation||!running)return;
            lastGeneration=generation;update=pending;
            clear=clearBeforeDelivery;clearBeforeDelivery=false;
        }
        if(clear)ui.accept(empty(Connecting));
        KillTimer(wnd,BusyTimer);
        auto before=ui.source.state;
        bool first=!ui.snapshot();
        bool previouslyOpen=ui.appOpen;
        if(update.state==Waiting)ui.appOpen=codexVisible();
        if(!clear&&before==update.state&&!update.updated&&!ui.refreshing&&ui.appOpen==previouslyOpen)return;
        ui.clock();
        ui.accept(update);
        if(ui.sample&&ui.page==Panel::Home)return;
        bool lit=ui.fireOn()&&!ui.stale()&&ui.source.count>0&&
                 ui.source.days[ui.source.count-1].date==ui.today&&lastLitDay!=ui.today;
        if(lit)lastLitDay=ui.today;
        if(first&&ui.snapshot())enter();
        redraw(before!=update.state,lit);
    }
    void tick(UINT_PTR timer){
        if(!running)return;
        switch(timer){
        case ClockTimer:ui.clock();schedule();redraw();break;
        case EntryTimer:{
            float t=std::min(1.f,(GetTickCount64()-animationStart)/425.f);
            if(!ui.animate())t=1;
            ui.entry=1-(1-t)*(1-t)*(1-t);
            if(t>=1)KillTimer(wnd,EntryTimer);
            if(ui.page==Panel::Home&&r.device){
                try{r.updateCounters(ui);}catch(HRESULT){r.close();redraw();}
            }
            break;
        }
        case BusyTimer:
            KillTimer(wnd,BusyTimer);ui.refreshing=false;redraw();break;
        case RetryGraphics:
            KillTimer(wnd,RetryGraphics);redraw();break;
        }
    }
    LRESULT dispatch(UINT msg,WPARAM wp,LPARAM lp){
        float x=GET_X_LPARAM(lp)/scale,y=GET_Y_LPARAM(lp)/scale;
        if(msg==taskbarCreated&&msg){
            tray(true);
            if(!trayAdded&&!IsWindowVisible(wnd))restore();
            return 0;
        }
        switch(msg){
        case WM_DATA:incoming();return 0;
        case WM_SIZE:
            if(!closing&&destination.load()&&taskbarFallback)power();
            return 0;
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(wnd,&ps);EndPaint(wnd,&ps);return 0;}
        case WM_KEYDOWN:keyDown(wp);return 0;
        case WM_CHAR:
            if(ui.page==Panel::Connect&&ui.portFocus&&wp>=L'0'&&wp<=L'9'&&ui.portText.size()<5){
                ui.portText+=wchar_t(wp);redraw();
            }
            return 0;
        case WM_SETCURSOR:
            if(LOWORD(lp)==HTCLIENT){
                auto cur=ui.hover==PortField?IDC_IBEAM:ui.hover==Opacity?IDC_SIZEWE:
                         ui.hover?IDC_HAND:IDC_ARROW;
                SetCursor(LoadCursorW(nullptr,cur));return TRUE;
            }
            break;
        case WM_MOUSEMOVE:{
            if(!track){
                TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,wnd,0};track=TrackMouseEvent(&t);
            }
            if(ui.pressed==Opacity){opacity(x);return 0;}
            int next=ui.pick(x,y);
            hover(next);
            return 0;
        }
        case WM_MOUSELEAVE:
            track=false;hover(None);return 0;
        case WM_LBUTTONDOWN:{
            int h=ui.pick(x,y);
            if(h>=Cell){
                ui.pinCell(h);redraw();return 0;
            }
            if(!h&&ui.pinned){ui.pinCell(0);redraw();}
            if(!h&&y<55){
                ReleaseCapture();SendMessageW(wnd,WM_NCLBUTTONDOWN,HTCAPTION,0);return 0;
            }
            if(h==None&&ui.portFocus){ui.portFocus=false;redraw();}
            if(h&&h<Cell){
                SetCapture(wnd);ui.pressed=h;
                if(h==Opacity)opacity(x);
                redraw();
            }
            return 0;
        }
        case WM_LBUTTONUP:{
            int h=ui.pressed;
            ui.pressed=None;
            if(GetCapture()==wnd)ReleaseCapture();
            if(h&&(h==Opacity||h==ui.pick(x,y)))action(h);
            else if(h)redraw();
            return 0;
        }
        case WM_CAPTURECHANGED:ui.pressed=None;return 0;
        case WM_CONTEXTMENU:menu();return 0;
        case WM_TRAY:
            if(lp==WM_LBUTTONUP)restore();
            if(lp==WM_RBUTTONUP)menu();
            return 0;
        case WM_TIMER:tick(wp);return 0;
        case WM_EXITSIZEMOVE:{
            RECT bounds{};GetWindowRect(wnd,&bounds);
            position={bounds.left,bounds.top};
            writeSetting(L"Left",position.x);writeSetting(L"Top",position.y);
            r.glass.position(wnd);redraw();return 0;
        }
        case WM_DPICHANGED:{
            auto rc=reinterpret_cast<RECT*>(lp);position={rc->left,rc->top};
            place();r.close();redraw();return 0;
        }
        case WM_DISPLAYCHANGE:place();r.close();redraw();return 0;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SETTINGCHANGE:
            system();
            if(wp==SPI_SETDESKWALLPAPER)r.glass.load(wnd);
            redraw();return 0;
        case WM_TIMECHANGE:ui.clock();if(running)schedule();redraw();return 0;
        case WM_WTSSESSION_CHANGE:
            if(wp==WTS_SESSION_LOCK)locked=true;
            if(wp==WTS_SESSION_UNLOCK)locked=false;
            power();return 0;
        case WM_POWERBROADCAST:
            if(wp==PBT_APMSUSPEND)sleeping=true;
            if(wp==PBT_APMRESUMEAUTOMATIC||wp==PBT_APMRESUMESUSPEND)sleeping=false;
            if(wp==PBT_POWERSETTINGCHANGE&&lp){
                auto change=reinterpret_cast<POWERBROADCAST_SETTING*>(lp);
                if(change->PowerSetting==GUID_CONSOLE_DISPLAY_STATE&&change->DataLength>=4)
                    screenOn=change->Data[0]!=0;
            }
            system();power();redraw();return TRUE;
        case WM_CLOSE:DestroyWindow(wnd);return 0;
        case WM_DESTROY:
            closing=true;destination.store(nullptr);activate(-1);
            if(display)UnregisterPowerSettingNotification(display);
            WTSUnRegisterSessionNotification(wnd);
            r.close();if(trayAdded)tray(false);
            if(icon)DestroyIcon(icon);
            PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(wnd,msg,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
        App* self=reinterpret_cast<App*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            self=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
            self->wnd=h;
        }
        if(!self)return DefWindowProcW(h,msg,wp,lp);
        if(msg==WM_APP+12){self->restore();return 0;}
        return self->dispatch(msg,wp,lp);
    }
    int run(){
        if(HWND other=FindWindowW(windowClass,nullptr)){
            PostMessageW(other,WM_APP+12,0,0);return 0;
        }
        load();system();
        WNDCLASSW cls{};
        cls.lpfnWndProc=proc;cls.hInstance=GetModuleHandleW(nullptr);
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.lpszClassName=windowClass;
        if(!RegisterClassW(&cls))return 1;
        if(!CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,windowClass,L"Pulse",
             WS_POPUP,position.x,position.y,int(W*scale),int(H*scale),
             nullptr,nullptr,cls.hInstance,this))return 1;
        place();
        display=RegisterPowerSettingNotification(wnd,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
        WTSRegisterSessionNotification(wnd,NOTIFY_FOR_THIS_SESSION);
        icon=pulseIcon();tray(true);
        destination.store(wnd);
        ShowWindow(wnd,SW_SHOWNOACTIVATE);
        power();
        // Delay wallpaper decoding until the first frame is already committed.
        r.glass.load(wnd);if(!r.glass.photo.data.empty())redraw();
        MSG m{};
        while(GetMessageW(&m,nullptr,0,0)>0){
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        return int(m.wParam);
    }
};
} // namespace pulse

extern "C" void pulsePublish(PulseData *data,uint32_t requestEpoch){
    using namespace pulse;
    std::lock_guard lock(inbox);
    if(requestEpoch!=epoch)return;
    if(data->state==SignedOut||data->state==WrongLogin||data->state==Connecting)
        clearBeforeDelivery=true;
    pending=*data;
    ++generation;
    if(HWND w=destination.load())PostMessageW(w,WM_DATA,0,0);
}

extern "C" int pulseRun(){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 1;
    auto app=std::make_unique<pulse::App>();
    int result=app->run();
    app.reset();CoUninitialize();
    return result;
}
