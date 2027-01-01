// SPDX-License-Identifier: AGPL-3.0-only
// Local share and clipboard tools adapted from Stars426 (#382).
#include "journal_card.hpp"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cwchar>
#include <combaseapi.h>
#include <sstream>
#include "cabbird/notify/base64.hpp"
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

// Keep ordinary and ranking cards at their established dimensions. A local
// equipment panel grows with the verified fields, including its optional pet.
static int CardHeight(const Card& card) {
    if (card.panel.empty()) return card.ranking ? (card.additional.empty()?960:1280) : 1080;
    if (card.panel.size()>12 || card.ranking || !card.additional.empty()) return 0;
    int height=334+84;
    for (const auto& section : card.panel) {
        if (section.rows.empty() || section.rows.size()>128) return 0;
        const auto count=static_cast<int>(section.rows.size());
        height+=71+54*(section.paired?(count+1)/2:count);
    }
    return height<=5400 ? height : 0;
}

// A single immutable, account-free summary powers both files. Values are
// typeset individually so neither the locale's word order nor digit width
// changes the columns. Never clip a value to make it fit.
static bool Render(IStream* target, const Card& card) {
    using namespace Gdiplus;
    if(card.additional.size()>3||(!card.ranking&&!card.additional.empty()))return false;
    constexpr int width=720;
    const bool panel=!card.panel.empty(), large=card.ranking||panel;
    const int height=CardHeight(card);
    if (!height) return false;
    const int slide=height-1080;
    Bitmap bitmap(large?1080:width,large?height*3/2:height,PixelFormat32bppARGB);
    if (bitmap.GetLastStatus()!=Ok) return false;
    {
        Graphics canvas(&bitmap);
        if(large&&canvas.ScaleTransform(1.5f,1.5f)!=Ok)return false;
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
        star(62,61,14);
        if(!panel){star(311,153,9);star(330,139,5);}
        StringFormat format;
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap|StringFormatFlagsNoClip);
        const auto label=[&](std::string_view value, REAL x,REAL y,REAL w,REAL h,
                             REAL size,Color color,bool bold=false,StringAlignment align=StringAlignmentNear,
                             bool wrap=false) {
            const auto text=WideFromUtf8(value);
            if (text.empty()) return false;
            format.SetAlignment(align);
            const auto style=bold ? FontStyleBold : FontStyleRegular;
            for (;size>=(panel?15.f:11.f);size-=1.f) {
                Font font(L"Microsoft YaHei UI",size,style,UnitPixel);
                if (font.GetLastStatus()!=Ok) return false;
                RectF metrics;
                if (canvas.MeasureString(text.c_str(),-1,&font,PointF(0,0),&format,&metrics)!=Ok ||
                    metrics.Width>w || metrics.Height>h) continue;
                SolidBrush paint(color);
                return canvas.DrawString(text.c_str(),-1,&font,RectF(x,y,w,h),&format,&paint)==Ok;
            }
            if(!panel&&!wrap)return false;
            // Preserve the complete name in both files when a translated
            // label or skill needs two lines. Test the whole layout first.
            const int count=static_cast<int>(text.size());
            for(int n=17;n>=11;--n){
                Font font(L"Microsoft YaHei UI",float(n),style,UnitPixel);
                StringFormat lines;
                lines.SetAlignment(align);
                lines.SetLineAlignment(StringAlignmentCenter);
                RectF bounds{x,y,w,h},needed;
                int read{},lineCount{};
                if(canvas.MeasureString(text.c_str(),count,&font,bounds,&lines,&needed,&read,&lineCount)!=Ok||
                   read!=count||needed.Height>bounds.Height||needed.Width>bounds.Width)continue;
                SolidBrush inkColor(color);
                return canvas.DrawString(text.c_str(),count,&font,bounds,&lines,&inkColor)==Ok;
            }
            return false;
        };
        bool pictured{};
        if(const auto& image=card.portrait;image&&image->width&&image->height&&image->width<=256&&image->height<=256&&
           image->pixels.size()==image->width*image->height){
            const int w=static_cast<int>(image->width),h=static_cast<int>(image->height);
            auto rgba=image->pixels;
            Bitmap face(w,h,4*w,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(rgba.data()));
            const auto factor=(panel?174.f:128.f)/(std::max)(w,h);
            pictured=face.GetLastStatus()==Ok&&canvas.DrawImage(&face,
                RectF((panel?581.f:326.f)-w*factor/2,(panel?176.f:159.f)-h*factor/2,w*factor,h*factor))==Ok;
        }
        if(panel){
            const float header=pictured?426.f:616.f;
            if (!label(card.title,86,30,351,60,25,pale,true) ||
                !label(card.date,438,30,229,60,23,pale,false,StringAlignmentFar) ||
                !label(card.variants,50,100,header,96,53,paper,true) ||
                !label(card.battle,52,201,header,60,23,sand,true)) return false;
            int top=334;
            for(const auto& section:card.panel){
                if(!label(section.heading,51,float(top),619,50,26,ink,true))return false;
                top+=56;
                const int columns=section.paired?2:1;
                for(std::size_t i=0;i<section.rows.size();++i) {
                    const auto& [title,value]=section.rows[i];
                    const REAL x=52.f+322.f*float(i%columns);
                    const REAL y=float(top+54*static_cast<int>(i/columns));
                    const REAL split=section.paired?187.f:176.f;
                    const REAL end=section.paired?294.f:616.f;
                    if(!label(title,x,y,split-6,50,19,muted) ||
                       !label(value,x+split,y,end-split,50,21,sea,true,StringAlignmentFar))return false;
                    canvas.DrawLine(&fine,x,y+51,x+end,y+51);
                }
                top+=15+54*((static_cast<int>(section.rows.size())+columns-1)/columns);
            }
            if(!label(card.note,52,float(top),616,60,18,muted))return false;
        } else {
        if (!label(card.title,84,30,330,60,31,paper,true) ||
            !label(card.date,420,30,250,60,26,pale,false,StringAlignmentFar) ||
            !label(card.stats[0],46,92,pictured?208.f:254.f,150,104,paper,true) ||
            !label(card.labels[0],52,228,340,42,24,sand,true)) return false;
        for (int i=1;i<3;++i) {
            const float y=102.f+(i-1)*65.f;
            if (!label(card.labels[i],404,y,166,57,21,pale) ||
                !label(card.stats[i],566,y,104,57,33,paper,true,StringAlignmentFar)) return false;
        }
        if (!label(card.variants,49,336,615,58,27,ink,true)) return false;
        const Color dots[]{Color(255,25,141,130),Color(255,194,132,36),Color(255,133,98,166),
                           Color(255,62,111,175),Color(255,186,85,112)};
        const int rows=5+static_cast<int>(card.additional.size());
        const int step=(380+slide)/rows;
        for (int i=0;i<rows;++i) {
            const auto& name=i<5?card.names[i]:card.additional[i-5].first;
            const auto& value=i<5?card.amounts[i]:card.additional[i-5].second;
            const int y=406+i*step,mid=y+(step-4)/2;
            SolidBrush mark(dots[i%5]);
            Point gem[]{{65,mid-10},{73,mid},{65,mid+10},{57,mid}};
            canvas.FillPolygon(&mark,gem,4);
            const auto cell=[&](std::string_view text,REAL x,REAL available,REAL size,Color color,bool bold){
                const auto align=bold?StringAlignmentFar:StringAlignmentNear;
                return label(text,x,float(y),available,float(step-4),size,color,bold,align,card.ranking);
            };
            if(!cell(name,89,card.ranking?232.f:356.f,23,ink,false)||
               !cell(value,card.ranking?332.f:447.f,card.ranking?339.f:224.f,30,
                     value=="0"?muted:sea,true))return false;
            canvas.DrawLine(&fine,54,y+step-3,666,y+step-3);
        }
        if(slide&&canvas.TranslateTransform(0,float(slide))!=Ok)return false;
        if (!label(card.battle,49,805,615,58,27,ink,true)) return false;
        for(int i=0;i<3;++i) {
            const float x=38.f+218.f*i;
            if (!label(card.stats[i+3],x,869,208,78,44,ink,true) ||
                !label(card.labels[i+3],x+6,942,203,55,22,muted)) return false;
        }
        canvas.DrawLine(&fine,54,1015,666,1015);
        if (!label(card.note,50,1022,620,46,17,muted)) return false;
        }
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
    return found && bitmap.Save(target, &png, nullptr)==Ok;
}

// Reserve both paths before writing. On failure only remove files reserved by
// this export, through their handles. Never unlink a pre-existing export.
struct NewFile {
    HANDLE handle;
    bool keep=false;
    explicit NewFile(const std::filesystem::path& path)
        : handle(CreateFileW(path.c_str(),GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL,nullptr)) {}
    NewFile(const NewFile&)=delete;
    NewFile& operator=(const NewFile&)=delete;
    ~NewFile() {
        if (handle==INVALID_HANDLE_VALUE) return;
        if (!keep) {
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(handle,FileDispositionInfo,&remove,sizeof(remove));
        }
        CloseHandle(handle);
    }
    bool Write(std::string_view bytes) const {
        DWORD n{};
        return handle!=INVALID_HANDLE_VALUE && bytes.size()<=MAXDWORD &&
               WriteFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) &&
               n==bytes.size() && FlushFileBuffers(handle);
    }
};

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
        struct Stream {
            IStream* data{};
            ~Stream(){ if (data) data->Release(); }
        } stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream.data)) || !Render(stream.data,card))
            return false;
        STATSTG info{};
        if (FAILED(stream.data->Stat(&info,STATFLAG_NONAME)) || !info.cbSize.QuadPart ||
            info.cbSize.QuadPart>16*1024*1024 || FAILED(stream.data->Seek({},STREAM_SEEK_SET,nullptr)))
            return false;
        std::string png(info.cbSize.LowPart,'\0');
        ULONG n{};
        if (FAILED(stream.data->Read(png.data(),info.cbSize.LowPart,&n)) || n!=png.size())
            return false;
        std::ostringstream html;
        html<<"<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
              "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none';img-src data:;base-uri 'none';form-action 'none';style-src 'unsafe-inline'\">"
              "<title>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</title>"
              "<style>body{margin:0;background:#e9f0ef;color:#1e394e;font:18px/1.8 system-ui}"
              "main{max-width:"<<(card.panel.empty()?"min(720px,64vh)":"720px")
            <<";margin:2vh auto}img{display:block;width:100%;height:auto;"
              "box-shadow:0 14px 45px #1e394e18}details{margin:1em}summary{cursor:pointer}"
              "pre{white-space:pre-wrap;overflow-wrap:anywhere;font:inherit}</style><main><img width="
            <<(card.ranking||!card.panel.empty()?1080:720)<<" height="
            <<(card.ranking||!card.panel.empty()?CardHeight(card)*3/2:1080)<<" src=\""
            <<"data:image/png;base64,"<<skd_encoding::Base64(png)<<"\" alt=\""<<Escape(card.title+" "+card.date)
            <<"\"><details><summary>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</summary><pre>"
            <<Escape(body)<<"</pre></details></main>";
        if (!html) return false;
        NewFile image(path),document(page);
        if (image.handle==INVALID_HANDLE_VALUE || document.handle==INVALID_HANDLE_VALUE ||
            !image.Write(png) || !document.Write(html.str())) return false;
        image.keep=document.keep=true;
        return true;
    } catch (...) { return false; }
}
} // namespace skd_export
