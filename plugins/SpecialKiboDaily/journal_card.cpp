// SPDX-License-Identifier: AGPL-3.0-only
// Local share and clipboard tools adapted from Stars426 (#382).
// Showcase layout, clipping, image fit, gradient, equipment cells and stat
// columns ported from Gumakulka/genshin-build-card @849a65ef54, src/js/ui/export-card.js.
// Report header, metric grid, palette and sections from YSER14/astrbot_plugin_miao
// @9617c739ea, worker/templates/wish-report.html. See journal_portable.hpp for
// the MIT notices included in both the plug-in and the offline document.
#include "journal_card.hpp"
#include "rank_sheet.hpp"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cwchar>
#include <combaseapi.h>
#include <sstream>
#include <stdexcept>
#include "cabbird/notify/base64.hpp"
#include <vector>
#include "journal_portable.hpp"

namespace skd_export {
std::wstring WideFromUtf8(std::string_view text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

namespace {
using namespace Gdiplus;
using Picture=std::shared_ptr<const Portrait>;

struct Sheet {
    std::size_t first{},end{};
    int height{};
    bool actor{};
};
struct Layout {
    unsigned width=720,height{},scale=2;
    std::vector<Sheet> sheets;
    bool Prepare(const Card& card){
        if(card.sheet){
            if(!card.ranking || !card.panel.empty() || !card.sheet->Fits())return false;
            const auto& mode=card.sheet->mode;
            const auto& layout=Templates().at(mode);
            scale=Templates().at("scale").get<unsigned>();
            if(layout.contains("page")){
                width=layout.at("page").at(0).get<unsigned>();
                height=layout.at("page").at(1).get<unsigned>()+card.sheet->Extension();
            }else{
                width=layout.at("width").get<unsigned>();
                const auto n=static_cast<unsigned>(card.sheet->entries.size());
                height=layout.at("topInset").get<unsigned>()+layout.at("bottomInset").get<unsigned>();
                if(mode=="B1"){
                    const auto cols=layout.at("columns").get<unsigned>();
                    height+=(n+cols-1)/cols*layout.at("step").at(1).get<unsigned>();
                }else height+=n*layout.at("step").get<unsigned>();
            }
            return width<=1200 && height<=(card.sheet->Detailed()?2880u:2000u) && scale==2;
        }
        if(card.additional.size()>3||(!card.ranking&&!card.additional.empty()))return false;
        if(card.panel.empty()){
            height=932+static_cast<unsigned>(card.additional.size())*78;
            return true;
        }
        if(card.ranking || card.panel.size()>12 || card.companionAt>=card.panel.size() ||
           (card.companionAt&&!card.actor))return false;
        for(const auto& s:card.panel)if(s.rows.empty() || s.rows.size()>128)return false;
        width=960;
        for(std::size_t i=0;i<card.panel.size();){
            const bool actor=card.actor && !i;
            const auto end=!i && card.companionAt?card.companionAt:card.panel.size();
            if(actor && (end<2 || card.panel[1].rows.size()!=6))return false;
            int mid=actor?117:52,slots=0;
            for(std::size_t j=i;j<end;++j){
                const auto& section=card.panel[j];
                if(actor && j==1)continue;
                const auto n=static_cast<int>(section.rows.size());
                if(section.paired||actor)mid+=36+n*(actor && j>1?36:27);
                else slots+=n;
            }
            const int h=(std::max)({actor?640:456,mid+40,slots*72+92});
            sheets.push_back({i,end,h,actor});
            height+=h;
            i=end;
        }
        // Limit both the allocation and the dimensions of an arbitrary card.
        return height<=3400;
    }
};

static bool Valid(const Picture& art){
    return art && art->width && art->height && art->width<=768 && art->height<=768 &&
        art->pixels.size()==std::size_t(art->width)*art->height;
}

class Artwork {
    Graphics& canvas;
public:
    explicit Artwork(Graphics& g):canvas(g){}
    void rounded(GraphicsPath& p,REAL x,REAL y,REAL w,REAL h,REAL radius){
        const REAL d=radius*2;
        p.AddArc(x,y,d,d,180,90);p.AddArc(x+w-d,y,d,d,270,90);
        p.AddArc(x+w-d,y+h-d,d,d,0,90);p.AddArc(x,y+h-d,d,d,90,90);
        p.CloseFigure();
    }
    bool image(const Picture& src,RectF r,bool cover=false,REAL opacity=1,REAL valign=.5f){
        if(!Valid(src))return false;
        const int w=int(src->width),h=int(src->height);
        Bitmap art(w,h,w*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(src->pixels.data())));
        const REAL sx=r.Width/w,sy=r.Height/h,k=cover?(std::max)(sx,sy):(std::min)(sx,sy);
        RectF to{r.X+(r.Width-w*k)/2,r.Y+(r.Height-h*k)*valign,w*k,h*k};
        ColorMatrix matrix{{{1,0,0,0,0},{0,1,0,0,0},{0,0,1,0,0},{0,0,0,opacity,0},{0,0,0,0,1}}};
        ImageAttributes attrs;
        attrs.SetWrapMode(WrapModeTileFlipXY);
        if(opacity<1)attrs.SetColorMatrix(&matrix);
        auto saved=canvas.Save();
        canvas.SetClip(r,CombineModeIntersect);
        const bool ok=canvas.DrawImage(&art,to,0.f,0.f,float(w),float(h),UnitPixel,&attrs)==Ok;
        canvas.Restore(saved);
        return ok;
    }
    bool label(std::string_view value,REAL x,REAL y,REAL w,REAL h,REAL size,
               Color color,bool bold=false,StringAlignment align=StringAlignmentNear){
        StringFormat format;
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap|StringFormatFlagsNoClip);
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

        // Preserve the complete name in both files when a translated
        // label or skill needs two lines. Test the whole layout first.
        const int count=static_cast<int>(text.size());
        for(int n=15;n>=10;--n){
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
    }
    bool showcase(const Card& card,const Sheet& sheet){
        const auto& pictures=card.images.slots;
        const bool secondary=sheet.first!=0;
        const auto& splash=secondary?pictures[Images::Partner]:card.portrait;
        const auto& first=card.panel[sheet.first];
        const Color fg(255,255,255),muted(215,255,255,255),accent(232,200,114);
        const auto h=float(sheet.height);
        const auto name=secondary?(card.partnerName.empty()?first.rows.front().second:card.partnerName):card.variants;
        const auto& level=secondary?(card.partnerLevel.empty()?first.heading:card.partnerLevel):card.battle;
        GraphicsPath frame;
        rounded(frame,16,16,928,h-32,18);
        auto saved=canvas.Save();
        canvas.SetClip(&frame,CombineModeIntersect);
        SolidBrush ground(Color(21,17,11)),shade(Color(107,0,0,0));
        canvas.FillPath(&ground,&frame);
        GraphicsPath ellipse;
        ellipse.AddEllipse(-340,-400,1240,1240);
        PathGradientBrush wash(&ellipse);
        wash.SetCenterPoint(PointF(40,20));
        wash.SetCenterColor(Color(71,232,200,114));
        Color rim(0,21,17,11);
        int count=1;
        wash.SetSurroundColors(&rim,&count);
        canvas.FillPath(&wash,&frame);
        if(Valid(pictures[Images::Background]))image(pictures[Images::Background],{16,16,928,h-32},true,.38f);
        canvas.FillPath(&shade,&frame);
        if(Valid(splash)){
            auto clipped=canvas.Save();
            canvas.SetClip(RectF{16,16,300,h-32},CombineModeIntersect);
            // Game cards have transparent edges. Keep a square portrait or
            // small fallback head entirely in frame instead of cropping it.
            const bool fill=sheet.actor && splash->height>400 && splash->height>splash->width;
            const float height=(std::min)(608.f,h-32);
            image(splash,{8,(h-height)/2,320,height},fill);
            LinearGradientBrush fade(PointF(180,0),PointF(316,0),Color(0,12,10,7),Color(235,12,10,7));
            fade.SetWrapMode(WrapModeTileFlipX);
            canvas.FillRectangle(&fade,180.f,16.f,136.f,h-32);
            canvas.Restore(clipped);
        }
        canvas.Restore(saved);
        Pen outline(accent,2);
        canvas.DrawPath(&outline,&frame);
        if(!label(name,36,24,258,44,28,fg,true) || !label(level,36,68,265,30,15,muted,true) ||
           !label(card.title,36,h-106,267,27,15,fg,true) ||
           !label(card.date,36,h-80,267,22,14,accent,true) ||
           !label(card.note,36,h-58,267,32,12,muted))return false;

        float y=36;
        const auto gearLabel=[&](const auto& pair,const Picture& pic,float x,float top,float w,float rowH){
            const auto& [what,value]=pair;
            const auto at=value.find("  Lv.");
            const bool metadata=at!=value.npos;
            const bool icon=image(pic,{x,top+(rowH-48)/2,48,48});
            if(icon){x+=56;w-=56;}
            if(!label(what,x,top,w,20,13,accent,true))return false;
            if(!label(value.substr(0,at),x,top+20,w,rowH-(metadata?42:20),17,fg,true))return false;
            return !metadata||label(value.substr(at+2),x,top+rowH-22,w,22,14,muted,true);
        };
        if(sheet.actor){
            const auto& items=card.panel[1];
            if(!label(items.heading,322,27,214,22,14,accent,true)||
               !gearLabel(items.rows[0],pictures[Images::Gear],322,51,214,67))return false;
            y=127;
        }
        float sideY=36;
        for(std::size_t j=sheet.first;j<sheet.end;++j){
            const auto& fields=card.panel[j];
            const bool equipment=sheet.actor && j==1;
            if(equipment || (!sheet.actor && !fields.paired)){
                if(!equipment){
                    if(!label(fields.heading,556,sideY,370,28,16,accent,true))return false;
                    sideY+=32;
                }
                for(std::size_t k=equipment?1:0;k<fields.rows.size();++k){
                    const float rowH=equipment?104.f:64.f;
                    GraphicsPath shape;
                    rounded(shape,556,sideY,372,rowH,12);
                    SolidBrush tile(Color(97,0,0,0));
                    Pen edge(Color(26,255,255,255));
                    canvas.FillPath(&tile,&shape);
                    canvas.DrawPath(&edge,&shape);
                    if(equipment){
                        if(!gearLabel(fields.rows[k],pictures[Images::Gear+k],566,sideY+10,352,84))return false;
                    }else{
                        const auto& [what,value]=fields.rows[k];
                        if(!label(what,570,sideY+3,343,22,13,muted)||
                           !label(value,570,sideY+24,343,36,17,fg,true))return false;
                    }
                    sideY+=rowH+8;
                }
                continue;
            }
            if(!label(fields.heading,322,y,214,32,16,accent,true))return false;
            y+=36;
            const bool skills=sheet.actor && j>1;
            for(std::size_t k=0;k<fields.rows.size();++k){
                const auto& [what,value]=fields.rows[k];
                const bool icon=skills && k<6 && image(pictures[Images::Skill+k],{322,y+4,28,28});
                const float x=icon?355.f:322.f;
                const float line=skills?36.f:27.f;
                if(!label(what,x,y,455-x,line,14,muted)||
                   !label(value,456,y,80,line,15,fg,true,StringAlignmentFar))return false;
                y+=line;
            }
        }
        return y<=h-22 && sideY<=h-21;
    }
    // Single-column version of the wish report. Its two metric groups map
    // to the daily totals and defeat counts, or to rank and sample context.
    bool report(const Card& card,const Layout& page){
        const float h=float(page.height);
        GraphicsPath header,main,footer;
        rounded(header,18,18,684,246,18);
        rounded(main,18,282,684,h-485,14);
        rounded(footer,18,h-187,684,169,14);
        const Color ink(34,29,49),violet(101,76,120),white(252,245,236),gold(226,201,152);
        LinearGradientBrush top(RectF(18,18,684,246),Color(33,24,49),Color(58,47,80),115.f);
        SolidBrush paper(Color(255,253,249));
        Pen edge(Color(222,213,227)),rule(Color(231,223,236),2),light(Color(53,255,255,255));
        canvas.FillPath(&top,&header);
        canvas.FillPath(&paper,&main);
        canvas.FillPath(&paper,&footer);
        canvas.DrawPath(&edge,&main);
        canvas.DrawPath(&edge,&footer);
        canvas.DrawLine(&light,48,118,672,118);
        const bool art=image(card.portrait,{564,20,110,95});
        if(!label(card.title,46,31,art?490.f:620.f,52,36,white,true)||
           !label(card.date,48,81,460,30,18,gold)||
           !label(card.note,48,212,624,40,16,Color(231,217,236)))return false;
        for(int i=0;i<3;++i){
            const float x=46.f+211*i;
            if(!label(card.stats[i],x,127,202,50,34,white,true)||
               !label(card.labels[i],x,176,202,31,18,white)||
               !label(card.stats[i+3],x,h-119,202,49,30,ink,true)||
               !label(card.labels[i+3],x,h-71,202,33,18,violet))return false;
        }
        if(!label(card.variants,44,290,626,45,24,ink,true)||
           !label(card.battle,44,h-178,626,46,22,ink,true))return false;
        canvas.DrawLine(&rule,44,341,676,341);
        canvas.DrawLine(&rule,44.f,h-130,676.f,h-130);
        const auto rows=5+static_cast<int>(card.additional.size());
        const float step=(h-568)/rows;
        for(int i=0;i<rows;++i){
            const auto& name=i<5?card.names[i]:card.additional[i-5].first;
            const auto& value=i<5?card.amounts[i]:card.additional[i-5].second;
            const float y=351+step*i;
            if(!label(name,44,y,249,step-2,20,ink)||
               !label(value,298,y,376,step-2,25,violet,true,StringAlignmentFar))return false;
            if(i+1<rows)canvas.DrawLine(&edge,44.f,y+step,676.f,y+step);
        }
        return true;
    }
};
#include "rank_painter.hpp"
} // namespace

static bool WritePng(IStream*,Gdiplus::Bitmap&);
static bool Render(IStream* target,const Card& card,const Layout& layout) {
    using namespace Gdiplus;
    Bitmap bitmap(INT(layout.width*layout.scale),INT(layout.height*layout.scale),PixelFormat32bppARGB);
    if(bitmap.GetLastStatus()!=Ok)return false;
    {
        Graphics canvas(&bitmap);
        if(canvas.ScaleTransform(float(layout.scale),float(layout.scale))!=Ok)return false;
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        canvas.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        canvas.Clear(layout.sheets.empty()?Color(240,237,242):Color(12,10,7));
        Artwork draw(canvas);
        if(card.sheet)ScorePainter(canvas,card,layout).paint();
        else if(layout.sheets.empty()){
            if(!draw.report(card,layout))return false;
        }else for(const auto& section:layout.sheets){
            if(!draw.showcase(card,section))return false;
            if(canvas.TranslateTransform(0,float(section.height))!=Ok)return false;
        }
    }
    return WritePng(target,bitmap);
}

static bool WritePng(IStream* target,Gdiplus::Bitmap& bitmap) {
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

struct Stream {
    IStream* data{};
    Stream(){if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&data)))data=nullptr;}
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
    ~Stream(){if(data)data->Release();}
    bool Read(std::string& png) const {
        if(!data)return false;
        STATSTG info{};
        if(FAILED(data->Stat(&info,STATFLAG_NONAME)) || !info.cbSize.QuadPart ||
           info.cbSize.QuadPart>16*1024*1024 || FAILED(data->Seek({},STREAM_SEEK_SET,nullptr)))return false;
        png.resize(info.cbSize.LowPart);
        ULONG n{};
        return SUCCEEDED(data->Read(png.data(),info.cbSize.LowPart,&n)) && n==png.size();
    }
};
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

// Only the selected, already-resolved textures are encoded. The HTML
// remains readable at phone widths without a network connection or JS.
static void Inline(std::ostringstream& html,const char* css,const Picture& photo){
    if(!Valid(photo))return;
    const auto w=int(photo->width),h=int(photo->height);
    Gdiplus::Bitmap bitmap(w,h,w*4,PixelFormat32bppARGB,
        reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(photo->pixels.data())));
    Stream stream;
    std::string png;
    if(!stream.data||!WritePng(stream.data,bitmap)||!stream.Read(png))throw std::runtime_error("PNG");
    html<<"<img alt=\"\" class=\""<<css<<"\" src=\"data:image/png;base64,"<<skd_encoding::Base64(png)<<"\">";
}

static void Gallery(std::ostringstream& html,const Card& card,const Sheet& sheet){
    const auto& pictures=card.images.slots;
    const bool partner=sheet.first!=0;
    const auto& first=card.panel[sheet.first];
    const auto& name=partner?(card.partnerName.empty()?first.rows.front().second:card.partnerName):card.variants;
    const auto& level=partner?(card.partnerLevel.empty()?first.heading:card.partnerLevel):card.battle;
    html<<"<article data-build-card><div class='sc sc-build'><div class='sc-bg'>";
    if(!partner)Inline(html,"sc-bg-img",pictures[Images::Background]);
    html<<"</div><div class='sc-left'><div class='sc-splash'>";
    Inline(html,"sc-splash-img",partner?pictures[Images::Partner]:card.portrait);
    html<<"</div><div class='sc-head'><h1 class='sc-name'>"<<Escape(name)
        <<"</h1><div class='sc-level'>"<<Escape(level)
        <<"</div></div><div class='sc-bottom'><div><div class='sc-title'>"<<Escape(card.title)
        <<"</div><div class='sc-level'>"<<Escape(card.date)<<"</div><div class='sc-player'>"
        <<Escape(card.note)<<"</div></div></div></div><div class='sc-mid'>";
    if(sheet.actor){
        const auto& [label,weapon]=card.panel[1].rows.front();
        html<<"<div class='sc-weapon'>";
        Inline(html,"sc-weapon-icon",pictures[Images::Gear]);
        html<<"<div><div class='sc-title'>"<<Escape(label)<<"</div><div class='sc-weapon-name'>"
            <<Escape(weapon)<<"</div></div></div>";
    }
    for(auto i=sheet.first;i<sheet.end;++i){
        const auto& fields=card.panel[i];
        if(!fields.paired)continue;
        html<<"<div><div class='sc-title'>"<<Escape(fields.heading)<<"</div><dl class='sc-stats'>";
        for(std::size_t j=0;j<fields.rows.size();++j){
            const auto& [what,value]=fields.rows[j];
            const bool hasIcon=sheet.actor && i>1 && j<6 && Valid(pictures[Images::Skill+j]);
            html<<"<div class='sc-stat'><dt class='sc-stat-name"<<(hasIcon?" sc-chips":"")<<"'>";
            if(hasIcon){
                html<<"<span class='sc-const'>";
                Inline(html,"",pictures[Images::Skill+j]);html<<"</span>";
            }
            html<<Escape(what)<<"</dt><dd class='sc-stat-value'>"<<Escape(value)<<"</dd></div>";
        }
        html<<"</dl></div>";
    }
    html<<"</div><div class='sc-arts'>";
    for(auto i=sheet.first;i<sheet.end;++i){
        const auto& fields=card.panel[i];
        if(fields.paired)continue;
        html<<"<div class='sc-title'>"<<Escape(fields.heading)<<"</div>";
        for(std::size_t j=sheet.actor?1:0;j<fields.rows.size();++j){
            const auto& [what,value]=fields.rows[j];
            html<<"<div class='sc-art'><div class='sc-art-left'>";
            if(sheet.actor && i==1 && j<6 && Valid(pictures[Images::Gear+j])){
                html<<"<div class='sc-art-icon'>";
                Inline(html,"sc-art-img",pictures[Images::Gear+j]);
                html<<"</div>";
            }
            html<<"<div class='sc-main-label'>"<<Escape(what)<<"</div></div>"
                  "<div class='sc-main-value'>"<<Escape(value)<<"</div></div>";
        }
    }
    html<<"</div></div></article>";
}

static void Report(std::ostringstream& html,const Card& card){
    const auto metrics=[&](int from){
        html<<"<div class='metrics'>";
        for(int i=from;i<from+3;++i)
            html<<"<div class='metric'><b>"<<Escape(card.stats[i])<<"</b><span>"<<Escape(card.labels[i])<<"</span></div>";
        html<<"</div>";
    };
    html<<"<article class='miao-report'><header><div class='heading'><div><h1 class='miao-title'>"
        <<Escape(card.title)<<"</h1><p class='account'>"<<Escape(card.date)<<"</p></div>";
    if(Valid(card.portrait)){
        html<<"<div class='sc-weapon'>";
        Inline(html,"sc-weapon-icon",card.portrait);
        html<<"</div>";
    }
    html<<"</div>";
    metrics(0);
    html<<"<p class='notes'>"<<Escape(card.note)
        <<"</p></header><div class='pool-main single'><section><div class='pool-heading'>"
          "<h2 class='miao-subtitle'>"<<Escape(card.variants)<<"</h2></div><div class='du-list'>";
    auto row=[&](const auto& label,const auto& value){
        html<<"<div class='du-list-row'><span>"<<Escape(label)<<"</span><strong>"<<Escape(value)<<"</strong></div>";
    };
    for(std::size_t i=0;i<card.names.size();++i)row(card.names[i],card.amounts[i]);
    for(const auto& [name,value]:card.additional)row(name,value);
    html<<"</div></section><section><div class='pool-heading'><h2 class='miao-subtitle'>"
        <<Escape(card.battle)<<"</h2></div>";
    metrics(3);
    html<<"</section></div></article>";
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
        Layout layout;
        Stream stream;
        std::string png;
        if(!stream.data || !layout.Prepare(card) || !Render(stream.data,card,layout) || !stream.Read(png))return false;
        std::ostringstream html;
        if(card.sheet){
            html<<"<!doctype html><html><head><meta charset=utf-8>"
                  "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src data:; base-uri 'none'; form-action 'none'\">"
                  "<meta name=viewport content=\"width=device-width, initial-scale=1\"><title>"
                <<Escape(card.title)<<"</title></head><body><img src=\"data:image/png;base64,"
                <<skd_encoding::Base64(png)<<"\" alt=\""<<Escape(card.sheet->Caption())
                <<"\" width=\"100%\"></body></html>";
        }else{
        html<<"<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
              "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none';img-src data:;base-uri 'none';form-action 'none';style-src 'unsafe-inline'\">"
              "<title>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</title>"
              "<style>*{box-sizing:border-box}main{overflow-wrap:anywhere}details{margin:1em}"
              "summary{cursor:pointer}details img{display:block;width:100%;height:auto}"
              "pre{white-space:pre-wrap;overflow-wrap:anywhere;font:inherit}"
            <<(card.panel.empty()?portable::Report:portable::Gallery)<<"</style>"<<portable::Credits<<"<main>";
        if(layout.sheets.empty())Report(html,card);
        else for(const auto& sheet:layout.sheets)Gallery(html,card,sheet);
        html<<"<details><summary>PNG · "<<Escape(card.title)<<" · "<<Escape(card.date)<<"</summary>"
              "<img width="<<layout.width*layout.scale<<" height="<<layout.height*layout.scale
            <<" src=\"data:image/png;base64,"<<skd_encoding::Base64(png)<<"\" alt=\""<<Escape(card.title+" "+card.date)
            <<"\"></details><details><summary>"<<Escape(card.title)<<" · "<<Escape(card.date)<<"</summary><pre>"
            <<Escape(body)<<"</pre></details></main>";
        }
        if (!html) return false;
        NewFile image(path),document(page);
        if (image.handle==INVALID_HANDLE_VALUE || document.handle==INVALID_HANDLE_VALUE ||
            !image.Write(png) || !document.Write(html.str())) return false;
        image.keep=document.keep=true;
        return true;
    } catch (...) { return false; }
}
} // namespace skd_export
