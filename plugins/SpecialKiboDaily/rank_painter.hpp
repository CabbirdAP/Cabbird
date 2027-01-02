// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// GDI+ adapter for the same four reference layouts used in share-canvas.mjs.
// Included only in the file writer's private namespace, after Artwork.
// Template constants are compiled in, never taken from a server response.
class ScorePainter {
    struct Zone {
        REAL x{},y{},w{},h{},size{};
        int align{};
        RectF bounds() const {return {x,y,w,h};}
    };
    Graphics& g;
    const Card& card;
    const ScorePage& page;
    const ScoreEntry& first;
    const nlohmann::json& preset;
    Artwork draw;
    const REAL width,height;
    const std::string ink,faint,accent,top,end,pane,edge;
    std::string paintToken(const char* name,std::size_t index) const {
        if(page.Detailed()){
            const auto& tones=Templates().at("tones");
            auto i=static_cast<std::size_t>(first.profile->tone);
            return tones.at(i<tones.size()?i:0).at(index).get<std::string>();
        }
        return preset.at(name).get<std::string>();
    }
    static Color color(const std::string& hex){
        const auto v=std::stoul(hex,nullptr,16);
        const auto rgb=hex.size()==8?v>>8:v;
        return Color(BYTE(hex.size()==8?v:255),BYTE(rgb>>16),BYTE(rgb>>8),BYTE(rgb));
    }
    REAL number(const char* key)const{return preset.at(key).get<REAL>();}
    Zone zone(const char* key) const {
        const auto& a=preset.at(key);
        Zone z{a.at(0).get<REAL>(),a.at(1).get<REAL>(),a.at(2).get<REAL>(),a.at(3).get<REAL>()};
        if(a.size()>4)z.size=a.at(4).get<REAL>();
        if(a.size()>5)z.align=a.at(5).get<int>();
        return z;
    }
    static std::string tone(std::size_t i){
        const auto& palette=Templates().at("accents");
        return palette.at(i%palette.size()).get<std::string>();
    }
    void gradient(Zone z,const std::string& a,const std::string& b,bool vertical=false){
        PointF from(z.x,z.y),to(z.x+(vertical?0:z.w),z.y+(vertical?z.h:0));
        LinearGradientBrush brush(from,to,color(a),color(b));
        g.FillRectangle(&brush,z.bounds());
    }
    void fill(Zone z,const std::string& tint){
        SolidBrush brush(color(tint));
        g.FillRectangle(&brush,z.bounds());
    }
    void tile(Zone z,const std::string& tint,const std::string& line={},REAL radius=7,bool clip=false){
        GraphicsPath p;
        draw.rounded(p,z.x,z.y,z.w,z.h,radius);
        SolidBrush brush(color(tint));
        g.FillPath(&brush,&p);
        if(!line.empty()){
            Pen pen(color(line),1.5f);
            g.DrawPath(&pen,&p);
        }
        if(clip)g.SetClip(&p,CombineModeIntersect);
    }
    const Picture* imageFor(int id)const{
        if(!id)return nullptr;
        const auto i=std::find(page.ids.begin(),page.ids.end(),id);
        if(i==page.ids.end())return nullptr;
        const auto index=static_cast<std::size_t>(i-page.ids.begin());
        const auto& image=index?card.images.slots.at(index-1):card.portrait;
        return Valid(image)?&image:nullptr;
    }
    int subject(const ScoreEntry& e)const{return e.art?e.art:e.cover;}
    bool picture(int id,Zone z,bool crop=false,REAL alpha=1){
        const auto* img=imageFor(id);
        return img && draw.image(*img,z.bounds(),crop,alpha,crop?.2f:.5f);
    }
    void text(const std::string& value,Zone z,const std::string& tint={},bool bold=true){
        if(value.empty())return;
        const auto content=WideFromUtf8(value);
        if(content.empty())return;
        const auto weight=bold?FontStyleBold:FontStyleRegular;
        StringFormat fmt(StringFormat::GenericTypographic());
        fmt.SetFormatFlags(StringFormatFlagsNoWrap|StringFormatFlagsNoClip|StringFormatFlagsMeasureTrailingSpaces);
        fmt.SetAlignment(z.align==1?StringAlignmentCenter:z.align==2?StringAlignmentFar:StringAlignmentNear);
        fmt.SetLineAlignment(StringAlignmentCenter);
        SolidBrush brush(color(tint.empty()?ink:tint));
        for(REAL size=z.size;;size-=1){
            const bool numeral=page.Detailed() && content.find_first_not_of(L"0123456789Lv. /+#,%×★–—-")==content.npos;
            Font font(numeral?L"Segoe UI":L"Microsoft YaHei UI",size,weight,UnitPixel);
            RectF m;
            if(font.GetLastStatus()!=Ok || g.MeasureString(content.c_str(),-1,&font,PointF(0,0),&fmt,&m)!=Ok)
                throw std::runtime_error("score font");
            if(size>12 && m.Width>z.w-4)continue;
            // Canvas fillText(maxWidth) squeezes a long localized label at the
            // minimum size. Match that behavior without losing its last glyph.
            auto state=g.Save();
            const REAL scale=m.Width>z.w-2?(z.w-2)/m.Width:1;
            // Canvas uses the alphabetic middle, GDI+ uses a full line.
            // Match YaHei's two baselines at the selected size.
            const bool cjk=std::any_of(content.begin(),content.end(),[](wchar_t ch){return ch>=0x2e80;});
            g.TranslateTransform(z.x+1,z.y-size*(cjk?.115f:.155f));
            g.ScaleTransform(scale,1);
            const auto status=g.DrawString(content.c_str(),-1,&font,RectF(0,0,(z.w-2)/scale,z.h),&fmt,&brush);
            g.Restore(state);
            if(status!=Ok)throw std::runtime_error("score text");
            return;
        }
    }
    void footer(){
        auto band=preset.contains("footer")?zone("footer"):
            Zone{25,height-number("bottomInset")+2,width-50,number("bottomInset")-5,17,1};
        text(first.stamp+(first.meta.empty()?"":"    /    "+first.meta),band,faint,false);
    }
    void collection(){
        text(first.header.substr(0,first.header.find("  ·  ")),zone("brand"),accent);
        text(first.meta,zone("pageLabel"),faint,false);
        const auto cols=(std::min)(page.entries.size(),preset.at("columns").get<std::size_t>());
        const auto cell=zone("tile");
        const auto dx=preset.at("step").at(0).get<REAL>(),dy=preset.at("step").at(1).get<REAL>();
        const auto span=float(cols)*dx-(dx-cell.w);
        for(std::size_t i=0;i<page.entries.size();++i){
            const auto& e=page.entries[i];
            auto state=g.Save();
            g.TranslateTransform((width-span)/2+float(i%cols)*dx,number("topInset")+float(i/cols)*dy);
            const Zone box{0,0,cell.w,cell.h};
            tile(box,pane,{},7,true);
            picture(subject(e),zone("splash"),true,.95f);
            gradient(box,pane+"ff",pane+"00");
            gradient({0,0,230,cell.h},pane+"ef",pane+"00");
            const auto tint=tone(i);
            fill({0,0,cell.w,4},tint);
            text(e.title,zone("title"));text(e.sub,zone("sub"),faint,false);
            text(e.score.empty()?e.tag:e.score,zone("score"),tint);text(e.place,zone("place"));
            if(!e.badge.empty()){
                tile(zone("chip"),top+"db",tint,5);
                text(e.badge,zone("badgeText"),tint,false);
            }
            const int badge=e.strip.empty()?0:e.strip.front().id;
            if(badge && badge!=e.art && imageFor(badge)){
                tile(zone("badge"),top+"ee",tint);picture(badge,zone("badge"));
            }
            g.Restore(state);
        }
    }
    void report(){
        picture(subject(first),{430,-30,330,316},true,.48f);
        gradient({373,0,387,280},top+"f0",top+"00");
        text(first.header,zone("brand"),faint);text(first.title,zone("title"),accent);
        text(first.score,zone("score"),accent);text(first.place,zone("place"));
        text(first.sub,zone("sub"),faint,false);text(first.legend,zone("note"),accent,false);
        const auto cell=zone("tile");
        for(std::size_t i=0;i<page.entries.size();++i){
            const auto& e=page.entries[i];
            auto state=g.Save();
            g.TranslateTransform(cell.x,number("topInset")+float(i)*number("step"));
            tile({0,0,cell.w,cell.h},pane+"de",edge);
            text(e.pool,zone("pool"));text(e.record,zone("status"),faint,false);
            text(e.detail.empty()?e.sub:e.detail,zone("values"),accent);
            auto z=zone("prize");
            std::string awards;
            for(const auto& prize:e.prizes){
                tile(z,"5d3c32",edge,4);
                if(!picture(prize.id,{z.x+1,z.y+1,z.w-2,z.h-31},true))
                    text(prize.label,{z.x+2,z.y,z.w-4,z.h-32,15,1});
                fill({z.x,z.y+z.h-30,z.w,30},"f7e9d6");
                text(prize.value,{z.x+1,z.y+z.h-30,z.w-2,30,18,1},"38231c");
                if(!awards.empty())awards+="  ·  ";
                awards+=prize.label;
                z.x+=z.w+number("gap");
            }
            if(e.prizes.empty()){
                text(e.caption,{20,121,394,41,20},faint,false);
                text(e.score,{20,159,393,55,33},accent);text(e.place,{416,144,277,73,30,2});
            }else if(e.prizes.size()<=3){
                text(e.score+"   "+e.place,zone("result"),accent);text(awards,zone("resultName"),faint,false);
            }
            g.Restore(state);
        }
    }
    // Lucian #154: four regular rings, ordinal grades or peer percentiles. Do not
    // interpolate missing grades or turn unrelated quantities into a radar.
    void radar(){
        const auto z=zone("radar");
        const auto k=(std::min)(z.w/300,z.h/224);
        const auto cx=z.x+z.w/2,cy=z.y+z.h/2;
        constexpr REAL pi=3.141592654f;
        const int count=static_cast<int>(first.axes.size());
        if(count<3 || count>6)return;
        const auto angle=[count](int i){return -pi/2+float(i)*2*pi/count;};
        const auto polygon=[&](REAL scale,bool solid){
            PointF points[6];
            for(int i=0;i<count;++i){
                const REAL a=angle(i),r=87*k*(solid?float(first.axes[i].id)/10000:scale);
                points[i]=PointF(cx+std::cos(a)*r,cy+std::sin(a)*r);
            }
            Pen pen(color(accent+(solid?"ff":"66")),solid?2.f:1.f);
            if(solid){SolidBrush brush(color(accent+"41"));g.FillPolygon(&brush,points,count);}
            g.DrawPolygon(&pen,points,count);
        };
        for(const auto& r:Templates().at("rings"))polygon(r.get<REAL>(),false);
        polygon(1,true);
        for(int i=0;i<count;++i){
            const auto& e=first.axes[i];
            text(e.label+" "+e.value,{cx+std::cos(angle(i))*105*k-42*k,cy+std::sin(angle(i))*97*k-13*k,84*k,26*k,15*k,1});
        }
    }
    #include "profile_painter.hpp"
    void single(){
        const auto splash=zone("splash"),band=zone("strip"),veil=zone("veil");
        const int id=subject(first);
        if(imageFor(id)){
            picture(id,{0,0,width,band.y+40},true,.07f);
            picture(id,splash,false,.99f);
            gradient({veil.x,0,veil.w/2,height},top+"00",top+"98");
            gradient({veil.x+veil.w/2,0,veil.w/2,height},top+"98",top+"00");
            gradient({0,0,width,207},top+"ff",top+"00",true);
            gradient({0,0,splash.w*.75f,height},top+"a5",top+"00");
            gradient({0,band.y-126,width,height-band.y+126},end+"00",end+"ff",true);
        }
        text(first.header,zone("brand"),accent);text(first.title,zone("title"));
        text(first.sub,zone("sub"),ink,false);if(first.art)text(first.name,zone("caption"));
        text(first.caption,zone("scoreLabel"),faint,false);
        text(first.score.empty()?first.tag:first.score,zone("score"),accent);
        const auto grid=zone("fields");
        const REAL size=number("size"),span=number("row");
        REAL y=grid.y;
        for(const auto& v:first.rows){
            text(v.label,{grid.x,y,grid.w*.47f,span,size-1},faint,false);
            text(v.value,{grid.x+grid.w*.48f,y,grid.w*.52f,span,size,2});
            fill({grid.x,y+span-1,grid.w,.85f},edge+"70");
            y+=span;
        }
        if(first.axes.size()>=3){
            radar();
            if(!first.mark.empty())text(first.note,zone("tied"),accent,false);
        }else if(!first.mark.empty()){
            text(first.legend,zone("poster"),faint);
            text(first.mark,zone("percent"),accent);
            text(first.note,zone("ratio"),ink,false);
        }
        text(first.tag,zone("rankTag"),faint,false);text(first.place,zone("place"));
        const auto n=first.strip.size();
        if(!n)return;
        const auto w=(band.w-10*float(n-1))/float(n),h=band.h;
        for(std::size_t i=0;i<n;++i){
            const auto& entry=first.strip[i];
            const auto x=band.x+float(i)*(w+10);
            const auto tint=tone(i);
            tile({x,band.y,w,h},pane+"ed",tint,9);
            if(picture(entry.id,{x+6,band.y+3,w-12,h*.57f})){
                text(entry.label,{x+5,band.y+h*.57f,w-10,h*.19f,17,1},faint,false);
                text(entry.value,{x+5,band.y+h*.76f,w-10,h*.20f,21,1},tint);
            }else{
                text(entry.label,{x+6,band.y+h*.11f,w-12,h*.3f,20,1},faint,false);
                text(entry.value,{x+6,band.y+h*.4f,w-12,h*.45f,36,1},tint);
            }
        }
    }
public:
    ScorePainter(Graphics& canvas,const Card& source,const Layout& layout):
        g(canvas),card(source),page(*source.sheet),first(page.entries.at(0)),
        preset(Templates().at(page.Detailed()?(page.mode=="B2"?"P2":"P4"):page.mode)),draw(g),width(float(layout.width)),height(float(layout.height)),
        ink(paintToken("ink",7)),faint(paintToken("faint",6)),accent(paintToken("accent",5)),
        top(paintToken("top",1)),end(paintToken("end",2)),pane(paintToken("pane",3)),edge(paintToken("edge",4)){}
    void paint(){
        gradient({0,0,width,height},top,end,true);
        if(page.Detailed()){profile();return;}
        if(page.mode=="B1")collection();
        else if(page.mode=="B3")report();
        else single();
        footer();
    }
};
