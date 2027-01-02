// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Inside ScorePainter. Canvas and GDI+ share the P2/P4 positions and HCT
// swatches, but resolve each picture independently on the current device.
static std::string combine(std::initializer_list<std::string> entries,const std::string& separator){
    std::string result;
    for(const auto& x:entries)if(!x.empty()){
        if(!result.empty())result+=separator;
        result+=x;
    }
    return result;
}
void medallion(int id,REAL x,REAL y,REAL diameter,bool active=true){
    const auto state=g.Save();
    tile({x,y,diameter,diameter},pane+"d9",active?edge:edge+"66",diameter/2,true);
    if(id)picture(id,{x+1,y+1,diameter-2,diameter-2},false,active?1.f:.42f);
    g.Restore(state);
}
void portraitPanel(const SheetModel& m,bool wide){
    const auto scene=zone("scene"),arm=zone("name"),lv=zone("level");
    const float base=zone("deck").y;
    if(m.hero)picture(m.back,{0,0,width,wide?620.f:960.f},true,.215f);
    else picture(m.art,{-width*.07f,-height*.35f,width*1.25f,height*1.6f},true,.10f);
    gradient({0,0,width,base},top+"08",top+"66");
    gradient(scene,accent+"38",top+"00");
    picture(m.art,m.hero?zone("portrait"):Zone{47,wide?55.f:110.f,scene.w-70,wide?272.f:334.f});
    gradient({scene.w-88,0,107,base},top+"00",top+"bf");
    gradient({scene.w+19,0,75,base},top+"bf",top+"00");
    gradient({0,0,scene.w,100},top+"df",top+"00",true);
    gradient({0,0,136,base},top+"95",top+"00");
    gradient({0,base-120,scene.w+20,120},top+"00",top+"f1",true);
    float dx=0;
    for(const auto& glyph:m.type){
        const auto x=arm.x+dx,y=arm.y+arm.h/2-15;
        if(!picture(glyph.id,{x,y,31,31}))text(glyph.label,{x,y,30,30,18,1},accent);
        dx+=32;
    }
    text(m.unit,{arm.x+dx+3,arm.y,arm.w-dx-3,arm.h,arm.size});
    text(m.level,lv);text(m.kind,zone("kind"),accent);
    text(m.note,zone("identity"),faint,false);
    if(m.hero&&!m.steps.empty()){
        const auto z=zone("tuning");
        picture(m.emblem,zone("medal"));
        constexpr const char* symbols[]{"I","II","III","IV","V","VI"};
        for(std::size_t i=0;i<m.steps.size() && i<6;++i){
            const bool active=int(i)<m.stage;
            const auto y=z.y+float(i)*number("tuneGap");
            medallion(0,z.x,y,z.w,active);
            text(symbols[i],{z.x,y,z.w,z.w,16,1},active?accent:faint+"94",active);
        }
    }
    const auto z=zone("skills");
    const float step=(std::min)(number("abilityGap"),(lv.y-z.y-7)/(std::max)(1.f,float(m.skills.size())));
    const float side=(std::min)(z.w,step-8);
    for(std::size_t i=0;i<m.skills.size();++i){
        const auto& a=m.skills[i];
        const auto y=z.y+step*float(i);
        medallion(a.id,z.x,y,side);
        if(!a.id)text(a.label,{z.x+3,y,side-6,side,13,1});
        tile({z.x+side-19,y+side-15,48,21},pane+"f2",edge,10.5f);
        text(a.value,{z.x+side-17,y+side-15,44,21,14,1});
    }
}
void primaryPanel(const SheetModel& m,bool wide){
    const auto z=zone("arm");
    const auto& main=m.weapon;
    if(!main.name.empty()){
        const float dx=main.id?z.h+4:0,w=z.w-dx;
        if(main.id)picture(main.id,{z.x,z.y,z.h,z.h});
        text(main.name,{z.x+dx,z.y,w*.55f,33,24});
        text(main.detail,{z.x+dx+w*.55f,z.y,w*.45f,33,16,2},accent);
        if(main.rows.empty())text(m.subtitle,{z.x+dx,z.y+37,w,35,19},faint);
        const auto& rows=main.rows;
        const auto firstSkill=std::find_if(rows.begin(),rows.end(),[](const auto& v){return v.value.starts_with("Lv.");});
        const auto divide=firstSkill>rows.begin()&&firstSkill!=rows.end()?std::size_t(firstSkill-rows.begin()):3;
        const bool two=rows.size()>divide;
        std::string lines[2];
        for(std::size_t i=0;i<rows.size();++i){
            auto& line=lines[i<divide?0:1];
            if(!line.empty())line+="    ";
            line+=rows[i].label+" "+rows[i].value;
        }
        text(lines[0],{z.x+dx,z.y+33,w,25,two?16.f:18.f});
        text(lines[1],{z.x+dx,z.y+58,w,25,16},faint,false);
    }else{
        text(m.hero?m.kind:m.subtitle,{z.x+4,z.y+7,z.w-8,36,22});
        text(m.hero?m.subtitle:m.extra,{z.x+4,z.y+43,z.w-8,38,23},accent);
    }
    const auto stats=zone("metrics");
    const std::size_t columns=(m.stats.size()>8||(!wide&&m.hero&&m.stats.size()>=5&&!m.skills.empty()))?2:1,rows=(m.stats.size()+columns-1)/columns;
    const auto col=stats.w/float(columns);
    const auto h=(std::min)(stats.h/(std::max)(1.f,float(rows)),wide?43.f:41.f);
    for(std::size_t i=0;i<m.stats.size();++i){
        const auto& a=m.stats[i];
        const auto x=stats.x+float(i/rows)*col,y=stats.y+float(i%rows)*h,w=col-(columns==1?0.f:11.f);
        const bool focus=a.label==first.caption;
        if(i%rows%2==0)tile({x,y,w,h-1},top+"49",{},3);
        const auto size=(std::min)(h-5,columns==1?25.f:19.f);
        const auto inset=picture(a.id,{x+8,y+(h-size)/2,size,size})?size+15:9;
        const auto split=w*(columns==1?.50f:.59f);
        text(a.label,{x+inset,y,split-inset,h,columns==1?19.f:wide?15.f:17.f},focus?accent:faint,focus);
        text(a.value,{x+split,y,w-split-8,h,columns==1?23.f:wide?18.f:20.f,2},focus?accent:ink);
    }
    if(m.hero&&!wide&&m.stats.size()>=5&&m.stats.size()<=8&&first.axes.size()>=3){
        const auto start=stats.y+h*float(rows)+5;
        const auto dy=(stats.h-h*float(rows)-6)/(std::max)(1.f,float((m.skills.size()+1)/2));
        for(std::size_t i=0;i<m.skills.size();++i){
            const auto& a=m.skills[i];
            const auto x=stats.x+float(i%2)*stats.w/2,y=start+float(i/2)*dy,d=(std::min)(dy-3,35.f);
            const auto dx=picture(a.id,{x+7,y+(dy-d)/2,d,d})?d+14:9;
            text(a.label,{x+dx,y,stats.w/2-dx-70,dy,17},faint,false);
            text(a.value,{x+stats.w/2-70,y,52,dy,18,2},accent);
        }
    }
    if(m.stats.empty()&&!m.skills.empty()){
        const auto dy=(std::min)(44.f,stats.h/float(m.skills.size()));
        for(std::size_t i=0;i<m.skills.size();++i){
            const auto y=stats.y+float(i)*dy;
            text(m.skills[i].label,{stats.x,y,stats.w*.68f,dy,19});
            text(m.skills[i].value,{stats.x+stats.w*.68f,y,stats.w*.32f,dy,22,2},accent);
        }
    }
}
void comparisonPanel(const SheetModel& m){
    if(first.axes.size()>=3)radar();
    else{
        const auto z=zone("radar");
        const auto n=std::count_if(m.skills.begin(),m.skills.end(),[](const auto& v){return v.id>0;});
        if(n){
            const float dy=(std::min)(49.f,(z.h-8)/float(n));
            auto y=z.y+4;
            for(const auto& a:m.skills)if(a.id){
                picture(a.id,{z.x+14,y,dy-3,dy-3});
                text(a.label,{z.x+dy+16,y,z.w-dy-88,dy,16});
                text(a.value,{z.x+z.w-72,y,62,dy,17,2},accent);
                y+=dy;
            }
        }else picture(m.emblem?m.emblem:m.art,{z.x+26,z.y+15,z.w-52,z.h-30});
    }
    const auto z=zone("record");
    const std::string upper=!m.partner.label.empty()?m.partner.label+"  "+m.partner.value:
        m.hero?m.subtitle:!m.weapon.name.empty()?m.extra:"";
    const auto partnerGap=m.partner.id?z.h*.26f:0.f;
    if(m.partner.id)picture(m.partner.id,{z.x+8,z.y-3,partnerGap,partnerGap});
    text(upper,{z.x+15+partnerGap,z.y,z.w-30-partnerGap,z.h*.23f,17,1},accent);
    text(first.title,{z.x+6,z.y+z.h*.26f,z.w-12,z.h*.21f,15,1},faint,false);
    text(combine({m.hero?first.caption:"",first.score,first.place},"    "),
        {z.x+8,z.y+z.h*.47f,z.w-16,z.h*.27f,19,1});
    text(combine({first.tag,first.axes.size()>=3&&m.hero?first.note:first.mark},"  ·  "),
        {z.x+6,z.y+z.h*.76f,z.w-12,z.h*.2f,14,1},faint,false);
}
void itemPanel(const SheetModel& m,bool wide){
    const auto z=zone("deck");
    const auto n=m.gear.size();
    const auto w=(z.w-8*(float(n)-1))/(std::max)(1.f,float(n));
    const bool thin=!m.hero&&!m.effects.empty()&&std::none_of(m.gear.begin(),m.gear.end(),
        [](const auto& f){return !f.rows.empty();});
    const float h=thin?z.h*(wide?.53f:.55f):z.h;
    for(std::size_t i=0;i<n;++i){
        const auto& a=m.gear[i];
        const auto x=z.x+(w+8)*float(i);
        const float side=wide?55.f:82.f;
        tile({x,z.y,w,h},pane+"cf",edge+"da",8);
        if(!m.hero){
            const auto stat=a.rows.empty()?h:h*(a.rows.size()>2?.40f:.52f);
            text(a.name,{x+4,z.y+1,w-8,stat*.38f,wide?16.f:18.f,1},faint,false);
            text(a.detail,{x+5,z.y+stat*.35f,w-10,stat*.59f,wide?30.f:38.f,1},accent);
            for(std::size_t j=0;j<a.rows.size();++j){
                const auto step=(h-stat-5)/float(a.rows.size());
                const auto yy=z.y+stat+float(j)*step;
                text(a.rows[j].label,{x+8,yy,w*.42f,step,15},faint,false);
                text(a.rows[j].value,{x+w*.45f,yy,w*.55f-9,step,16,2});
            }
            continue;
        }
        const auto dx=wide?side+10:6.f,y=z.y+(wide?4.f:side+2);
        picture(a.id,{wide?x+4:x+(w-side)/2,z.y+2,side,side});
        text(a.name,{x+dx,y,w-dx-6,wide?26.f:25.f,wide?18.f:17.f,wide?0:1});
        text(a.detail,{x+dx,y+25,w-dx-6,wide?23.f:24.f,15,wide?0:1},accent);
        const float start=wide?59.f:137.f;
        const float dh=(std::min)(wide?22.f:25.f,(h-start-6)/(std::max)(1.f,float(a.rows.size())));
        for(std::size_t j=0;j<a.rows.size();++j){
            const auto yy=z.y+start+float(j)*dh;
            text(a.rows[j].label,{x+9,yy,w*.62f-10,dh,15},faint,false);
            text(a.rows[j].value,{x+w*.62f,yy,w*.38f-9,dh,16,2});
        }
    }
    auto lines=zone("effects");
    lines.h+=float(page.Extension());
    if(thin||m.gear.empty()){
        const auto from=z.y+(m.gear.empty()?0.f:h+5);
        lines.h+=lines.y-from;lines.y=from;
    }
    const float dy=(std::min)(wide?25.f:36.f,lines.h/(std::max)(1.f,float(m.effects.size())));
    const float label=wide?183.f:178.f;
    for(std::size_t i=0;i<m.effects.size();++i){
        const auto y=lines.y+float(i)*dy;
        text(m.effects[i].label,{lines.x+6,y,label-8,dy,wide?15.f:17.f},accent);
        text(m.effects[i].value,{lines.x+label,y,lines.w-label-6,dy,wide?16.f:18.f},ink,false);
    }
}
void profile(){
    const auto& m=*first.profile;
    const bool wide=page.mode=="B2";
    portraitPanel(m,wide);primaryPanel(m,wide);comparisonPanel(m);itemPanel(m,wide);
    auto credits=zone("footer");credits.y+=float(page.Extension());
    text(combine({first.header,m.base,first.meta},"    /    "),credits,faint,false);
}
