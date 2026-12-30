#pragma once
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dcomp.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>
#include <functional>
#include "calendar.hpp"

namespace pulse {
using Microsoft::WRL::ComPtr;
using namespace D2D1;
using Color=D2D1_COLOR_F;
using Rect=D2D1_RECT_F;
constexpr float W=792, H=382, ringY=99, fireX=587, pad=26, gridY=211;
constexpr unsigned WM_DATA=WM_APP+10, WM_TRAY=WM_APP+11;
constexpr int preset[]={0x70b6ff,0xa498ff,0x52d9b0,0xffad6c,0xf788b4};
constexpr int paper=0xf5f8ff, muted=0xb3bdd1, amber=0xff9946;
inline void check(HRESULT hr) { if(FAILED(hr))throw hr; }
inline Color col(int rgb,float a=1) { return ColorF(UINT32(rgb),a); }
inline float mix(float a,float b,float t){return a+(b-a)*t;}
inline Color blend(Color a,Color b,float t){
    return {mix(a.r,b.r,t),mix(a.g,b.g,t),mix(a.b,b.b,t),mix(a.a,b.a,t)};
}
inline bool inside(Rect r,float x,float y){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
inline int64_t unixTime(){return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();}
inline int localDate(){
    SYSTEMTIME t;GetLocalTime(&t);
    return t.wYear*10000+t.wMonth*100+t.wDay;
}

struct Fonts {
    ComPtr<IDWriteFactory> factory;
    std::map<int,ComPtr<IDWriteTextFormat>> cache;
    IDWriteTextFormat* get(float size, int weight, int alignment){
        if(!factory)check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(factory.GetAddressOf())));
        auto& f=cache[int(size*2)*10000+10*weight+alignment];
        if(!f){
            check(factory->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT(weight),
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"en-US",&f));
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT(alignment));
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return f.Get();
    }
};

enum Align {Left=0,Right=1,Center=2};
struct Paint {
    ID2D1RenderTarget* rt;
    Fonts& fonts;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1StrokeStyle> round;
    Paint(ID2D1RenderTarget* target,Fonts& font):rt(target),fonts(font){
        rt->GetFactory(&factory);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        check(rt->CreateSolidColorBrush(col(paper),&brush));
        auto props=StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
                            D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND);
        check(factory->CreateStrokeStyle(props,nullptr,0,&round));
    }
    ID2D1SolidColorBrush* ink(Color c){brush->SetColor(c);return brush.Get();}
    void box(Rect r,float radius,Color bg,Color edge=ColorF(0,0.f),float width=1){
        auto shape=RoundedRect(r,radius,radius);
        if(bg.a>0)rt->FillRoundedRectangle(shape,ink(bg));
        if(edge.a>0)rt->DrawRoundedRectangle(shape,ink(edge),width);
    }
    void circle(float x,float y,float radius,Color c,float width=0){
        auto q=Ellipse(Point2F(x,y),radius,radius);
        if(width)rt->DrawEllipse(q,ink(c),width);
        else rt->FillEllipse(q,ink(c));
    }
    void line(float x,float y,float a,float b,Color c,float w=1.5f){
        rt->DrawLine(Point2F(x,y),Point2F(a,b),ink(c),w,round.Get());
    }
    void text(const wstring& s,float x,float y,float width,float size,Color c,int weight=400,int align=Left){
        Rect r=RectF(x,y-size,x+width,y+size);
        rt->DrawText(s.data(),UINT32(s.size()),fonts.get(size,weight,align),r,ink(c),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void centered(const wstring& s,float x,float y,float width,float size,Color c,int weight=400){
        text(s,x-width/2,y,width,size,c,weight,Center);
    }
    ComPtr<ID2D1PathGeometry> path(std::function<void(ID2D1GeometrySink*)> draw){
        ComPtr<ID2D1PathGeometry> p;
        ComPtr<ID2D1GeometrySink> sink;
        check(factory->CreatePathGeometry(&p));check(p->Open(&sink));
        draw(sink.Get());check(sink->Close());return p;
    }
    void arc(float x,float y,float radius,float progress,Color color,float width){
        if(progress<=0)return;
        if(progress>=1){circle(x,y,radius,color,width);return;}
        auto p=path([&](auto s){
            float a=progress*6.2831853f;
            s->BeginFigure(Point2F(x,y-radius),D2D1_FIGURE_BEGIN_HOLLOW);
            s->AddArc(ArcSegment(Point2F(x+radius*std::sin(a),y-radius*std::cos(a)),SizeF(radius,radius),
                0,D2D1_SWEEP_DIRECTION_CLOCKWISE,progress>.5?D2D1_ARC_SIZE_LARGE:D2D1_ARC_SIZE_SMALL));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        rt->DrawGeometry(p.Get(),ink(color),width,round.Get());
    }
    ComPtr<ID2D1LinearGradientBrush> gradient(float x,float y,float a,float b,Color top,Color bottom){
        D2D1_GRADIENT_STOP stops[]={{0,top},{1,bottom}};
        ComPtr<ID2D1GradientStopCollection> colors;
        ComPtr<ID2D1LinearGradientBrush> fill;
        check(rt->CreateGradientStopCollection(stops,2,&colors));
        check(rt->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(x,y),Point2F(a,b)),colors.Get(),&fill));
        return fill;
    }
    void flame(float x,float y,bool on) {
        auto body=path([&](auto s){
            s->BeginFigure(Point2F(x-1,y-20),D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(BezierSegment(Point2F(x+1,y-11),Point2F(x-9,y-9),Point2F(x-7,y+1)));
            s->AddBezier(BezierSegment(Point2F(x-10,y),Point2F(x-11,y-4),Point2F(x-11,y-6)));
            s->AddBezier(BezierSegment(Point2F(x-20,y+6),Point2F(x-12,y+18),Point2F(x,y+18)));
            s->AddBezier(BezierSegment(Point2F(x+14,y+18),Point2F(x+19,y+3),Point2F(x+10,y-7)));
            s->AddBezier(BezierSegment(Point2F(x+10,y-4),Point2F(x+9,y-2),Point2F(x+7,y-1)));
            s->AddBezier(BezierSegment(Point2F(x+8,y-10),Point2F(x+4,y-16),Point2F(x-1,y-20)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        auto g=gradient(x,y-20,x,y+18,on?col(0xffc054):col(0x9caabb),on?col(0xff6a16):col(0x657185));
        rt->FillGeometry(body.Get(),g.Get());
        auto hot=path([&](auto s){
            s->BeginFigure(Point2F(x+1,y-2),D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(BezierSegment(Point2F(x+2,y+4),Point2F(x-6,y+5),Point2F(x-6,y+11)));
            s->AddBezier(BezierSegment(Point2F(x-6,y+20),Point2F(x+7,y+20),Point2F(x+7,y+10)));
            s->AddBezier(BezierSegment(Point2F(x+7,y+6),Point2F(x+4,y+1),Point2F(x+1,y-2)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        rt->FillGeometry(hot.Get(),ink(on?col(0xffdf83):col(0x455164)));
    }
};
} // namespace pulse
