#pragma once
#include "glass.hpp"

namespace pulse {
// The main surface changes on input or data updates. DWM animates the
// separate 48-DIP flame, so the message pump can sleep between events.
struct Renderer {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDCompositionDesktopDevice> device;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual2> root,fire;
    ComPtr<IDCompositionSurface> panelLayer,flameLayer;
    ComPtr<IDCompositionScaleTransform> zoom;
    ComPtr<IDCompositionEffectGroup> effect;
    Fonts fonts;
    Glass glass;
    float scale=1;
    int lastFire=-1;
    bool fireVisible=false;

    void close(){
        if(target&&device){
            target->SetRoot(nullptr);
            device->Commit();
        }
        fireVisible=false;lastFire=-1;
        panelLayer.Reset(); flameLayer.Reset();zoom.Reset();effect.Reset();
        fire.Reset();root.Reset();target.Reset();device.Reset();d3d.Reset();factory.Reset();
    }
    void open(HWND wnd,float density){
        close(); scale=density;
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()));
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
             nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr));
        ComPtr<IDXGIDevice> dx; check(d3d.As(&dx));
        check(DCompositionCreateDevice2(dx.Get(),IID_PPV_ARGS(&device)));
        check(device->CreateTargetForHwnd(wnd,TRUE,&target));
        check(device->CreateVisual(&root));
        check(device->CreateVisual(&fire));
        check(device->CreateSurface(UINT(std::ceil(W*scale)),UINT(std::ceil(H*scale)),DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&panelLayer));
        UINT size=UINT(std::ceil(48*scale));
        check(device->CreateSurface(size,size,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&flameLayer));
        check(root->SetContent(panelLayer.Get()));
        check(fire->SetContent(flameLayer.Get()));
        check(fire->SetOffsetX((fireX-24)*scale));
        check(fire->SetOffsetY((ringY-24)*scale));
        check(device->CreateScaleTransform(&zoom));
        check(zoom->SetCenterX(24*scale));check(zoom->SetCenterY(40*scale));
        check(fire->SetTransform(zoom.Get()));
        check(device->CreateEffectGroup(&effect));check(root->SetEffect(effect.Get()));
        check(target->SetRoot(root.Get()));
    }
    template<class Fn>
    void paint(IDCompositionSurface* surface,Rect bounds,Fn draw,bool partial=false) {
        RECT dirty{LONG(std::floor(scale*bounds.left)),LONG(std::floor(scale*bounds.top)),
                   LONG(std::ceil(scale*bounds.right)),LONG(std::ceil(scale*bounds.bottom))};
        POINT origin{};
        ComPtr<IDXGISurface> buf;
        check(surface->BeginDraw(partial?&dirty:nullptr,__uuidof(IDXGISurface),reinterpret_cast<void**>(buf.GetAddressOf()),&origin));
        try{
            ComPtr<ID2D1RenderTarget> rt;
            auto props=RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96*scale,96*scale);
            check(factory->CreateDxgiSurfaceRenderTarget(buf.Get(),&props,&rt));
            Paint p(rt.Get(),fonts);
            rt->BeginDraw();
            if(partial){
                origin.x-=dirty.left;origin.y-=dirty.top;
                bounds=RectF(dirty.left/scale,dirty.top/scale,dirty.right/scale,dirty.bottom/scale);
            }
            rt->SetTransform(Matrix3x2F::Translation(origin.x/scale,origin.y/scale));
            rt->PushAxisAlignedClip(bounds,D2D1_ANTIALIAS_MODE_ALIASED);
            rt->Clear(col(0,0));
            draw(p);
            rt->PopAxisAlignedClip();
            check(rt->EndDraw());
        }catch(...){surface->EndDraw();throw;}
        buf.Reset();
        check(surface->EndDraw());
    }
    // Redraw just the moving ring area or the selected dates and detail line.
    // A one-cell halo covers fractional DPI rounding at dirty-rectangle edges.
    void updateCounters(Panel& ui){
        paint(panelLayer.Get(),RectF(20,57,774,141),[&](Paint& p){
            glass.draw(p,ui);ui.counters(p);
        },true);
        check(device->Commit());
    }
    void updateDays(Panel& ui,int previous){
        int columns=ui.calendar.columns;
        float step=(W-2*pad)/columns;
        for(int id:{previous,ui.hover}){
            int index=id-Cell;
            if(index<0||index>=columns*7)continue;
            int x=index/7,y=index%7;
            float left=pad+x*step-1.25f,top=gridY+13.9f*y-1.25f;
            paint(panelLayer.Get(),RectF(left,top,left+step,top+13.9f),[&](Paint& p){
                glass.draw(p,ui);
                for(int a=std::max(0,x-1);a<=std::min(columns-1,x+1);a++)
                    for(int b=std::max(0,y-1);b<=std::min(6,y+1);b++)
                        ui.day(p,a*7+b,false);
            },true);
        }
        auto count=ui.areas.size();
        paint(panelLayer.Get(),RectF(22,337,583,373),[&](Paint& p){glass.draw(p,ui);ui.footer(p);},true);
        ui.areas.resize(count);
        check(device->Commit());
    }
    void transition(){
        ComPtr<IDCompositionAnimation> a;
        check(device->CreateAnimation(&a));
        check(a->AddCubic(0,.72f,4.f,-14.285714f,0));
        check(a->End(.14,1));
        check(effect->SetOpacity(a.Get()));
    }
    void render(Panel& ui,bool fade,bool ignite){
        paint(panelLayer.Get(),RectF(0,0,W,H),[&](Paint& p){glass.draw(p,ui);ui.draw(p);});
        const bool show=ui.page==Panel::Home;
        if(!show&&fireVisible){
            check(root->RemoveVisual(fire.Get()));fireVisible=false;lastFire=-1;
        }
        if(show){
            bool lit=ui.fireOn();
            bool move=lit&&ui.animate()&&!ui.stale();
            int state=int(lit)+2*int(move);
            if(lastFire!=state||ignite){
                paint(flameLayer.Get(),RectF(0,0,48,48),[&](Paint& p){p.flame(24,24,lit);});
                if(move){
                    ComPtr<IDCompositionAnimation> a;
                    check(device->CreateAnimation(&a));
                    if(ignite){
                        check(a->AddCubic(0,.08f,6.f,-9.f,0));
                        check(a->AddCubic(.32,1.0784f,0,-1.47f,2.45f));
                    }
                    check(a->AddSinusoidal(ignite?.72:0,1,.022f,.47f,0));
                    check(zoom->SetScaleY(a.Get()));
                }else check(zoom->SetScaleY(1.f));
                lastFire=state;
            }
            if(!fireVisible){check(root->AddVisual(fire.Get(),TRUE,nullptr));fireVisible=true;}
        }
        if(fade&&ui.animate())transition();
        if(!ui.animate())check(effect->SetOpacity(1.f));
        check(device->Commit());
    }
    void pause(){
        if(zoom&&device){zoom->SetScaleY(1.f);device->Commit();lastFire=-1;}
    }
};
} // namespace pulse
