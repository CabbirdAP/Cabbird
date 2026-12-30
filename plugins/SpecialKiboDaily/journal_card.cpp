// SPDX-License-Identifier: AGPL-3.0-only
// Local share and clipboard tools adapted from Stars426 (#382).
#include "journal_card.hpp"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cwchar>
#include <fstream>
#include <vector>

namespace skd_export {
std::wstring WideFromUtf8(std::string_view text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

// A single immutable, account-free summary powers both files. Values are
// typeset individually so neither the locale's word order nor digit width
// changes the columns. Never clip a value to make it fit.
static bool Render(const std::filesystem::path& path, const Card& card) {
    using namespace Gdiplus;
    constexpr int width=720, height=1080;
    Bitmap bitmap(width,height,PixelFormat32bppARGB);
    if (bitmap.GetLastStatus()!=Ok) return false;
    {
        Graphics canvas(&bitmap);
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const Color ink(255,30,57,78), muted(255,76,104,119), sea(255,20,110,114);
        const Color paper(255,249,250,247), pale(255,209,235,231), sand(255,255,221,162);
        canvas.Clear(paper);
        LinearGradientBrush sky(Rect(0,0,width,326),Color(255,21,46,75),Color(255,30,111,122),24.f);
        canvas.FillRectangle(&sky,0,0,width,326);
        Pen fine(Color(255,218,226,225),1.f), tint(Color(82,197,245,236),1.3f);
        SolidBrush ivory(paper), glint(sand);
        GraphicsPath coast;
        coast.AddBezier(0,304,240,359,420,244,720,283);
        coast.AddLine(720,283,720,330);
        coast.AddLine(720,330,0,330);
        coast.CloseFigure();
        canvas.FillPath(&ivory,&coast);
        for(int n=1;n<=4;++n)
            canvas.DrawBezier(&tint,0,301-5*n,240,353-6*n,420,240-11*n,720,281-13*n);
        const auto star=[&](int x,int y,int r) {
            Point p[]{{x,y-r},{x+2,y-2},{x+r,y},{x+2,y+2},
                      {x,y+r},{x-2,y+2},{x-r,y},{x-2,y-2}};
            canvas.FillPolygon(&glint,p,8);
        };
        star(62,61,14); star(311,153,9); star(330,139,5);
        StringFormat format;
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap|StringFormatFlagsNoClip);
        const auto label=[&](std::string_view value, REAL x,REAL y,REAL w,REAL h,
                             REAL size,Color color,bool bold=false,StringAlignment align=StringAlignmentNear) {
            const auto text=WideFromUtf8(value);
            if (text.empty()) return false;
            format.SetAlignment(align);
            const auto style=bold ? FontStyleBold : FontStyleRegular;
            for (;size>=11.f;size-=1.f) {
                Font font(L"Microsoft YaHei UI",size,style,UnitPixel);
                if (font.GetLastStatus()!=Ok) return false;
                RectF metrics;
                if (canvas.MeasureString(text.c_str(),-1,&font,PointF(0,0),&format,&metrics)!=Ok ||
                    metrics.Width>w || metrics.Height>h) continue;
                SolidBrush paint(color);
                return canvas.DrawString(text.c_str(),-1,&font,RectF(x,y,w,h),&format,&paint)==Ok;
            }
            return false;
        };
        if (!label(card.title,84,30,330,60,31,paper,true) ||
            !label(card.date,420,30,250,60,26,pale,false,StringAlignmentFar) ||
            !label(card.stats[0],46,92,254,150,104,paper,true) ||
            !label(card.labels[0],52,228,340,42,24,sand,true)) return false;
        for (int i=1;i<3;++i) {
            const float y=102.f+(i-1)*65.f;
            if (!label(card.labels[i],404,y,166,57,21,pale) ||
                !label(card.stats[i],566,y,104,57,33,paper,true,StringAlignmentFar)) return false;
        }
        if (!label(card.variants,49,336,615,58,27,ink,true)) return false;
        const Color dots[]{Color(255,25,141,130),Color(255,194,132,36),Color(255,133,98,166),
                           Color(255,62,111,175),Color(255,186,85,112)};
        for (int i=0;i<5;++i) {
            const int y=406+i*76;
            SolidBrush mark(dots[i]);
            Point gem[]{{65,y+26},{73,y+36},{65,y+46},{57,y+36}};
            canvas.FillPolygon(&mark,gem,4);
            if (!label(card.names[i],89,float(y),356,72,23,ink) ||
                !label(card.amounts[i],447,float(y),224,72,30,card.amounts[i]=="0"?muted:sea,true,
                       StringAlignmentFar)) return false;
            canvas.DrawLine(&fine,54,y+73,666,y+73);
        }
        if (!label(card.battle,49,805,615,58,27,ink,true)) return false;
        for(int i=0;i<3;++i) {
            const float x=38.f+218.f*i;
            if (!label(card.stats[i+3],x,869,208,78,44,ink,true) ||
                !label(card.labels[i+3],x+6,942,203,55,22,muted)) return false;
        }
        canvas.DrawLine(&fine,54,1015,666,1015);
        if (!label(card.note,50,1022,620,46,17,muted)) return false;
    }
    CLSID png{};
    UINT count{}, bytes{};
    Gdiplus::GetImageEncodersSize(&count, &bytes);
    std::vector<BYTE> encoders(bytes);
    bool found{};
    if (bytes && Gdiplus::GetImageEncoders(count, bytes,
            reinterpret_cast<Gdiplus::ImageCodecInfo*>(encoders.data())) == Gdiplus::Ok) {
        auto* infos = reinterpret_cast<Gdiplus::ImageCodecInfo*>(encoders.data());
        for (UINT i = 0; i < count; ++i)
            if (std::wcscmp(infos[i].MimeType, L"image/png") == 0) {
                png = infos[i].Clsid;
                found = true;
                break;
            }
    }
    return found && bitmap.Save(path.c_str(), &png, nullptr)==Ok;
}

static std::string Escape(std::string_view text) {
    std::string out;
    for (const auto ch : text) {
        if (ch=='&') out+="&amp;";
        else if (ch=='<') out+="&lt;";
        else if (ch=='>') out+="&gt;";
        else if (ch=='"') out+="&quot;";
        else out+=ch;
    }
    return out;
}

bool SaveDailyCard(const std::filesystem::path& path, const Card& card, std::string_view body) noexcept {
    try {
        auto page=path;
        page.replace_extension(".html");
        if (std::filesystem::exists(path) || std::filesystem::exists(page)) return false;
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token{};
        if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return false;
        struct Shutdown { ULONG_PTR token; ~Shutdown(){Gdiplus::GdiplusShutdown(token);} } shutdown{token};
        if (!Render(path,card)) return false;
        std::ofstream html(page,std::ios::binary);
        html<<"<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
              "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none';img-src 'self' file:;style-src 'unsafe-inline'\">"
              "<title>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</title>"
              "<style>body{margin:0;background:#e9f0ef;color:#1e394e;font:18px/1.8 system-ui}"
              "main{max-width:min(720px,64vh);margin:2vh auto}img{display:block;width:100%;height:auto;"
              "box-shadow:0 14px 45px #1e394e18}details{margin:1em}summary{cursor:pointer}"
              "pre{white-space:pre-wrap;font:inherit}</style><main><img width=720 height=1080 src=\""
            <<Escape(path.filename().string())<<"\" alt=\""<<Escape(card.title+" "+card.date)
            <<"\"><details><summary>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</summary><pre>"
            <<Escape(body)<<"</pre></details></main>";
        html.close();
        return bool(html);
    } catch (...) { return false; }
}
} // namespace skd_export
