#pragma once
#include "panel.hpp"

namespace pulse {
// The tint is a small texture. It is generated only when the wallpaper,
// monitor placement or accent changes. No screen capture or network access.
struct Glass {
    static constexpr int width=198,height=96;
    std::array<uint32_t,width*height> pixels{};
    int color=-1;
    struct Photo { int w=0,h=0; std::vector<uint32_t> data; } photo;
    Rect crop{};

    void load(HWND hwnd) {
        color=-1;
        photo=Photo{};
        wchar_t path[MAX_PATH]{};
        if(!SystemParametersInfoW(SPI_GETDESKWALLPAPER,MAX_PATH,path,0)
           ||path[1]!=L':'||path[2]!=L'\\')return;
        wchar_t root[]={path[0],L':',L'\\',0};
        if(GetDriveTypeW(root)!=DRIVE_FIXED)return;
        DWORD attr=GetFileAttributesW(path);
        if(attr==INVALID_FILE_ATTRIBUTES||(attr&(FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_REPARSE_POINT)))return;
        // Never request a full desktop-sized pixel buffer.
        ComPtr<IWICImagingFactory> f;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scale;
        ComPtr<IWICFormatConverter> convert;
        UINT x=0,y=0;
        if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&f)))||
           FAILED(f->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder))||
           FAILED(decoder->GetFrame(0,&frame))||FAILED(frame->GetSize(&x,&y))||
           x==0||y==0||uint64_t(x)*y>48000000)return;
        double zoom=std::min(1.0,512./std::max(x,y));
        int w=std::max(1,int(x*zoom)),h=std::max(1,int(y*zoom));
        if(FAILED(f->CreateBitmapScaler(&scale))||
           FAILED(scale->Initialize(frame.Get(),w,h,WICBitmapInterpolationModeLinear))||
           FAILED(f->CreateFormatConverter(&convert))||
           FAILED(convert->Initialize(scale.Get(),GUID_WICPixelFormat32bppBGR,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return;
        std::vector<uint32_t> small(w*h);
        if(FAILED(convert->CopyPixels(nullptr,w*4,w*h*4,reinterpret_cast<BYTE*>(small.data()))))return;
        // Separable box passes on a thumbnail, never inside the animation loop.
        std::vector<uint32_t> temp(w*h);
        for(int pass=0;pass<6;pass++){
            int stride=pass%2?w:1, span=pass%2?h:w;
            int radius=std::max(2,w/64);
            for(int j=0;j<w*h/span;j++){
                int start=pass%2?j:j*w;
                auto pixel=[&](int i){return small[start+std::clamp(i,0,span-1)*stride];};
                int r=0,g=0,b=0;
                auto add=[&](uint32_t c,int sign){
                    r+=sign*int((c>>16)&255);g+=sign*int((c>>8)&255);b+=sign*int(c&255);
                };
                for(int i=-radius;i<=radius;i++)add(pixel(i),1);
                int n=radius*2+1;
                for(int i=0;i<span;i++){
                    temp[start+i*stride]=uint32_t(((r/n)<<16)|((g/n)<<8)|(b/n));
                    add(pixel(i-radius),-1);add(pixel(i+radius+1),1);
                }
            }
            small.swap(temp);
        }
        photo={w,h,std::move(small)};
        position(hwnd);
    }
    void position(HWND hwnd){
        color=-1;
        if(photo.data.empty())return;
        MONITORINFO m{sizeof(m)};RECT r{};
        if(!GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&m)||!GetWindowRect(hwnd,&r))return;
        auto& b=m.rcMonitor;
        float mw=float(b.right-b.left),mh=float(b.bottom-b.top);
        float scale=std::max(mw/photo.w,mh/photo.h);
        float dx=(photo.w-mw/scale)/2+(r.left-b.left)/scale;
        float dy=(photo.h-mh/scale)/2+(r.top-b.top)/scale;
        crop=RectF(dx,dy,dx+(r.right-r.left)/scale,dy+(r.bottom-r.top)/scale);
    }
    void generate(int tint){
        if(tint==color)return;
        color=tint;
        Color a=col(tint);
        uint32_t seed=101;
        for(int y=0;y<height;y++)for(int x=0;x<width;x++){
            float u=float(x)/width,v=float(y)/height;
            float glow=std::exp(-4*u*u-4*v*v);
            float rim=std::exp(-7*(1-u)*(1-u)-3*v*v);
            Color c=blend(col(0x121925),a,.012f+.123f*glow);
            c=blend(c,col(0x887699),rim*.13f);
            if(!photo.data.empty()){
                int sx=std::clamp(int(mix(crop.left,crop.right,u)),0,photo.w-1);
                int sy=std::clamp(int(mix(crop.top,crop.bottom,v)),0,photo.h-1);
                c=blend(c,col(int(photo.data[sy*photo.w+sx]&0xffffff)),.105f);
            }
            seed=1664525u*seed+1013904223u;
            float noise=float(seed>>24)/130.f-.95f;
            auto toByte=[&](float v){return uint32_t(std::clamp(255*v+noise,0.f,255.f));};
            pixels[y*width+x]=0xff000000u|(toByte(c.r)<<16)|(toByte(c.g)<<8)|toByte(c.b);
        }
    }
    void draw(Paint& p,const Panel& ui){
        auto shape=RoundedRect(RectF(.75f,.75f,W-.75f,H-.75f),27,27);
        if(ui.highContrast){
            p.box(shape.rect,27,col(0x000000),col(paper));return;
        }
        generate(ui.options.accent?preset[ui.options.accent-1]:ui.autoColor);
        ComPtr<ID2D1Bitmap> bitmap;
        ComPtr<ID2D1BitmapBrush> background;
        auto props=BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        check(p.rt->CreateBitmap(SizeU(width,height),pixels.data(),width*4,props,&bitmap));
        check(p.rt->CreateBitmapBrush(bitmap.Get(),&background));
        background->SetTransform(Matrix3x2F::Scale(W/width,H/height));
        background->SetOpacity(ui.options.opacity/100.f);
        p.rt->FillRoundedRectangle(shape,background.Get());
        auto outline=p.gradient(0,0,W*.42f,H,col(paper,.35f),col(paper,.135f));
        p.rt->DrawRoundedRectangle(shape,outline.Get(),1.15f);
        p.box(RectF(2,2,W-2,H-2),26,col(0,0),col(paper,.035f));
    }
};
} // namespace pulse
