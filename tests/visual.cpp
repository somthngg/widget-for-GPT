#include "../renderer.hpp"
#include <cassert>
#include <cstdio>

using namespace pulse;

// Local, synthetic rendering. Run from build/ to keep fixtures out of source.
static void capture(Panel& ui,Renderer& renderer,const wchar_t* name){
    renderer.render(ui,true,true);
    check(renderer.device->WaitForCommitCompletion());
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> rt;
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&f)));
    const UINT w=UINT(W*1.5),h=UINT(H*1.5);
    check(f->CreateBitmap(w,h,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&bitmap));
    auto props=RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),144,144);
    check(renderer.factory->CreateWicBitmapRenderTarget(bitmap.Get(),props,&rt));
    Paint p(rt.Get(),renderer.fonts);
    rt->BeginDraw();rt->Clear(col(0x102138));
    renderer.glass.draw(p,ui);ui.draw(p);
    if(ui.page==Panel::Home)p.flame(fireX,ringY,ui.fireOn());
    check(rt->EndDraw());
    ComPtr<IWICStream> stream;ComPtr<IWICBitmapEncoder> enc;ComPtr<IWICBitmapFrameEncode> frame;
    check(f->CreateStream(&stream));check(stream->InitializeFromFilename(name,GENERIC_WRITE));
    check(f->CreateEncoder(GUID_ContainerFormatPng,nullptr,&enc));
    check(enc->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    check(enc->CreateNewFrame(&frame,nullptr));check(frame->Initialize(nullptr));
    check(frame->SetSize(w,h));
    WICPixelFormatGUID fmt=GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&fmt));check(frame->WriteSource(bitmap.Get(),nullptr));
    check(frame->Commit());check(enc->Commit());
}

static void smoke(){
    auto hw=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,
                            0,0,1584,764,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(hw);
    Panel ui;
    ui.today=20261230;ui.year=2026;ui.now=1798616400;ui.rebuild();
    Renderer r;
    for(float scale:{1.f,1.25f,2.f,1.5f}){
        r.open(hw,scale);
        r.render(ui,false,false);
        check(r.device->WaitForCommitCompletion());
    }
    ui.accept(empty(Waiting));
    capture(ui,r,L"waiting.png");
    assert(ui.pick(400,260)==ToggleSample);
    ui.toggleSample();
    capture(ui,r,L"preview.png");
    assert(ui.calendar.known==364 && ui.fireOn());
    for(int id : {Cell+18,Cell+105,Cell+106,Cell+325,0}){
        int old=ui.hover;ui.hover=id;
        r.updateDays(ui,old);
        r.updateCounters(ui);
    }
    check(r.device->WaitForCommitCompletion());
    ui.pinCell(Cell+25);ui.hover=0;
    assert(ui.selected()==Cell+25);
    ui.pinCell(Cell+25);assert(ui.selected()==0);
    ui.mode=Weekly;ui.hover=Cell+22;
    capture(ui,r,L"weekly.png");
    ui.mode=Total;
    capture(ui,r,L"total.png");
    ui.toggleSample();
    assert(!ui.snapshot() && ui.data().count==0);
    ui.accept(preview(ui.today,ui.now));
    ui.accept(empty(Disconnected));
    assert(ui.stale());
    ui.now+=3*3600;
    capture(ui,r,L"offline.png");
    ui.accept(empty(SignedOut));
    assert(!ui.stale() && ui.data().count==0);
    ui.page=Panel::Settings;
    capture(ui,r,L"settings.png");
    ui.page=Panel::Connect;
    capture(ui,r,L"connection.png");
    ui.portText=L"65536";
    assert(ui.portValue()==0);
    r.pause();r.close();DestroyWindow(hw);
}
int main(){
    try{
        check(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
        smoke(); CoUninitialize(); puts("Composition, calendar and state transitions OK");
    }catch(HRESULT hr){
        std::fprintf(stderr,"render HRESULT: %08lx\n",hr);return 1;
    }
}
