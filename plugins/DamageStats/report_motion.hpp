// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "report_image.hpp"
#include <cmath>

namespace damage_stats::motion {
// Coordinates are shared by the host overlay and the APNG delta renderer.
// Colors are in the SDK's ABGR order. Never bake accents into the poster.
constexpr unsigned ice=0xffffdf72, gold=0xff73cfff, mint=0xffb6ee64;
constexpr float tau=6.283185307f;
inline unsigned Tint(unsigned ink,float alpha) {
    return (ink&0xffffffu)|(unsigned(255.f*std::clamp(alpha,0.f,1.f))<<24);
}
inline float Wrap(float t) { return t-std::floor(t); }
inline float Ease(float t) {
    t=std::clamp(t,0.f,1.f);
    return t*t*(3-2*t);
}

void Flare(auto& out,float x,float y,float radius,unsigned ink,float a) {
    out.Line(x-radius,y,x+radius,y,Tint(ink,.66f*a),1.4f);
    out.Line(x,y-radius*.65f,x,y+radius*.65f,Tint(0xffffff,.88f*a),1.2f);
}

void Beacon(auto& out,float x,float y,float r,unsigned ink,float strength=1.f) {
    out.Dot(x,y,2.3f*r,Tint(ink,.15f*strength));
    out.Dot(x,y,1.35f*r,Tint(ink,.42f*strength));
    out.Dot(x,y,.78f*r,Tint(0xffffff,strength));
}

// Light runs only over the painted span. A tapered tail and a brief pulse
// at the measured endpoint distinguish this from an indeterminate loader.
void Sweep(auto& out,float x,float end,float y,float phase,unsigned ink,float size=1.f) {
    if (end<=x+1) return;
    const float u=Ease(phase*1.3f);
    const float a=Ease(std::min(phase*9,(1-phase)*5));
    const float head=std::lerp(x,end,u);
    const float tail=std::min({head-x,92.f,(end-x)*(u-Ease((phase-.14f)*1.3f))});
    for (int i=0;i<4;++i) {
        const float f=i*.25f;
        out.Line(head-tail*(1-f),y,head-tail*(.75f-f),y,Tint(ink,(.17f+.65f*f)*a),(3+3*f)*size);
    }
    out.Line(head-tail*.54f,y,head,y,Tint(0xffffff,.88f*a),2.1f*size);
    Beacon(out,head,y,4.2f*size,ink,a);
    if (u>.95f) {
        const float p=Ease((phase-.66f)*3);
        out.Ring(end,y,(4+9*p)*size,Tint(ink,(1-p)*.87f),1.6f);
        Flare(out,end,y,size*(6+9*p),ink,a);
    }
}

// Decorative pass clipped to the last image, never to the game viewport.
// One small primitive batch; the character and scenery textures stay resident.
void Sky(auto& layer,float width,float high,float phase) {
    if (!layer.Available()) return;
    const auto shine=[&](float x,float y,float r,float strength) {
        const unsigned white=(unsigned(240*strength)<<24)|0x00ffffffu;
        layer.Dot(x,y,r*1.6f,(unsigned(42*strength)<<24)|0x0095dfff);
        layer.Dot(x,y,r*.72f,(unsigned(86*strength)<<24)|0x00a5edff);
        layer.Line(x-r,y,x+r,y,white,1.35f);
        layer.Line(x,y-r*1.35f,x,y+r*1.35f,white,1.35f);
        layer.Dot(x,y,r*.33f,white);
    };
    // The orbit stays in the open sky above the line-up.
    const float turn=tau*phase;
    for (int i=0;i<2;++i) {
        const float u=turn+i*tau*.5f;
        const float x=width*(.853f+.117f*std::cos(u));
        const float y=high*(.145f+.09f*std::sin(u));
        const float light=.55f+.4f*std::sin(u);
        for (int j=1;j<=6;++j) {
            const auto a=u-.075f*j;
            layer.Line(width*(.853f+.117f*std::cos(a)),high*(.145f+.09f*std::sin(a)),
                       width*(.853f+.117f*std::cos(a+.075f)),high*(.145f+.09f*std::sin(a+.075f)),
                       Tint(i?0xffffff:gold,(7-j)*light*.12f),1.65f);
        }
        shine(x,y,4+3*light,light);
    }
    // Two passing stars with a tapering tail, plus drifting dust at the
    // horizon. Nothing is painted over the numbers, labels or chart marks.
    for (int i=0;i<2;++i) {
        const float t=std::fmod(phase+i*.57f,1.f)*3.3f;
        if (t>=1) continue;
        const float x=width*(1.02f-t*(i?.24f:.32f)), y=high*(.09f+i*.17f+t*.60f);
        const float alpha=std::sin(t*3.14159265f);
        for (int j=0;j<10;++j) {
            const float k=j*.011f;
            layer.Line(x+k*width,y-k*high*1.7f,x+(k+.011f)*width,y-(k+.011f)*high*1.7f,
                       (unsigned(204*alpha*(1-j*.1f))<<24)|0x00ffffffu,2.2f-j*.15f);
        }
        shine(x,y,8,alpha);
    }
    for (int i=0;i<10;++i) {
        const float t=std::fmod(phase*2+i*.381966f,1.f);
        const float alpha=std::sin(t*3.14159265f);
        const float x=width*(.69f+.030f*i)+7*std::sin(6.2831853f*t);
        const float y=high*(.88f-.77f*t);
        if (i%3==0) shine(x,y,3+3*alpha,alpha);
        else layer.Dot(x,y,1+1.7f*alpha,(unsigned(222*alpha)<<24)|0x00f4ffffu);
    }
}

// Give even a very small slice a readable turn. The arc length is still
// proportional to actual damage, and all targets of that skill light together.
void SkillOrbit(auto& out,const ReportComposition& card,const ReportLayout& l,
                std::uint64_t damage,float phase) {
    if (!damage || !l.skills || card.slices.empty()) return;
    constexpr unsigned colors[]{ice,mint,0xff9484ff,gold,0xffffabdc};
    const float step=phase*card.slices.size();
    const auto slot=std::min(std::size_t(step),card.slices.size()-1);
    const float u=step-slot,bright=Ease(std::min(u*6,(1-u)*4));
    const auto ink=colors[slot];
    std::uint64_t previous{};
    for (std::size_t i=0;i<slot;++i) previous+=card.slices[i].damage;
    const float start=tau*float(double(previous)/damage);
    const float arc=tau*float(double(card.slices[slot].damage)/damage);
    const auto point=[&](float a) {
        return std::pair{868.f+l.ringX+83*std::sin(a),371.f+l.ringY-83*std::cos(a)};
    };
    auto [x,y]=point(start);
    const float sweep=arc*Ease(u*1.22f);
    const int n=1+int(sweep*7);
    for (int i=1;i<=n;++i) {
        const auto [nx,ny]=point(start+sweep*i/n);
        out.Line(x,y,nx,ny,Tint(ink,bright*(.38f+.62f*i/n)),3.f);
        x=nx; y=ny;
    }
    Beacon(out,x,y,5,ink,bright);
    Flare(out,x,y,12,ink,bright);
    const float pulse=Ease((u-.52f)*2);
    if (pulse>0) out.Ring(x,y,5+pulse*11,Tint(ink,bright*(1-pulse)),1.5f);
    const float row=l.ringY+card.LegendTop()+slot*card.LegendStep()+16.f;
    out.Line(977.f+l.ringX,row,1209.f+l.ringX,row,Tint(ink,.20f*bright),28);
    out.Ring(971.f+l.ringX,row,6+u*5,Tint(ink,bright),1.8f);
    const int pitch=(l.detailSize-68)/l.skills;
    for (int i=0;i<l.skills;++i) if (card.detailSlices[i]==slot) {
        const float cy=l.detailTop+59.f+pitch*(i+.5f);
        out.Ring(84,cy,25,Tint(ink,.9f*bright),2);
        out.Line(110,cy,1200.f+l.detailX,cy,Tint(ink,.12f*bright),44);
    }
}

void Totals(auto& out,const Encounter& e,const ReportLayout& l,float t) {
    if (!e.damage) return;
    for (int i=0;i<l.skills;++i) {
        const int pitch=(l.detailSize-68)/l.skills;
        const float y=l.detailTop+102.f+i*pitch+(pitch-64)/2;
        const float x=981.f+l.detailX;
        Sweep(out,x,x+int(229.*e.details[i].damage/e.damage),y,Wrap(t*2-i*.12f),ice,.83f);
    }
    const bool paired=!l.compact && l.players && l.skills;
    const float left=paired?786.f:66.f;
    const int span=(l.compact?706:paired?480:1200)-52;
    for (int i=0;i<l.players;++i) {
        const auto& p=e.players[i];
        const int pitch=(l.teamSize-68)/l.players;
        const float top=l.top+59.f+i*pitch;
        Sweep(out,left,left+int(span*double(p.damage)/e.damage),top+43,Wrap(t*2-i*.15f),mint);
        if (p.HasBreakdown() && pitch>=154)
            Sweep(out,left,left+span,top+(pitch>=230 && pitch<304 ? 171 : 143),Wrap(t*2-.24f),ice);
    }
    if (l.statusHeight) {
        const float at=t*4;
        const float x=40+int(at)*(l.StatusWidth()+12.f);
        Sweep(out,x+18,x+l.StatusWidth()-18,l.StatusTop()+62.f,Wrap(at),gold,.8f);
    }
}

void BuffScan(auto& out,const Encounter& e,const ReportLayout& l,float t) {
    const float left=float(l.BuffLeft()),right=float(l.BuffRight());
    const float x=std::lerp(left,right,t),y=l.BuffTop()+52.f;
    out.Line(x,y,x,l.Height()-34.f,0x1db5831d,10);
    out.Line(x,y,x,l.Height()-34.f,0xaab5831d,1.5f);
    out.Dot(x,y,3.5f,0xffbd8121);
    for (int i=0;i<l.buffRows;++i) {
        const auto& buff=e.buff_ranges[i];
        if (e.duration*t<buff.from || e.duration*t>buff.to) continue;
        const float cy=y+28+44*i;
        out.Line(62,cy,left-24,cy,0x175db18b,36);
        out.Line(48,cy-11,48,cy+11,0xb3968929,3);
        Beacon(out,x,cy,5,mint);
    }
}


void Duel(auto& out,const Sheet& s,float t) {
    if (!s.duel || !s.duel->peak) return;
    using D=DuelPanel;
    const float span=float(s.Width()-D::left-D::right);
    const float x=D::left+span*t;
    out.Line(x,D::top,x,D::baseline,0x50ffffff,7);
    out.Line(x,D::top,x,D::baseline,0xceffffff,1.5f);
    for (unsigned i=0;i<2;++i) {
        const auto& values=s.duel->sides[i].cumulative;
        if (values.empty()) continue;
        const auto y=[&](float u) {
            const float at=u*(values.size()-1);
            const auto l=std::size_t(at),r=std::min(l+1,values.size()-1);
            return std::lerp(s.duel->CurveY(values[l]),s.duel->CurveY(values[r]),at-l);
        };
        const auto ink=i?gold:ice;
        for (int j=0;j<7 && t>j*.01f;++j) {
            const float p=t-j*.01f,q=std::max(0.f,p-.01f);
            out.Line(D::left+span*p,y(p),D::left+span*q,y(q),Tint(ink,.84f-j*.11f),4.f);
        }
        Beacon(out,x,y(t),6,ink);
        out.Ring(x,y(t),8,ink,1.6f);
    }
}

void Row(auto& out,const Sheet& s,std::size_t i,float phase) {
    const auto& row=s.rows[i];
    const float t=Wrap(phase*2-.105f*i);
    const auto ink=row.companion || s.section==4 || s.section==5 ? mint : ice;
    const float top=float(s.RowTop(i));
    const float y=top+s.TrackY();
    const float left=float(s.TrackLeft());
    const auto at=[&](double f) {return std::lerp(left,float(s.TrackRight()),float(std::clamp(f,0.,1.)));};
    if (s.section==10) {
        const auto [a,b]=s.RosterTrack(i);
        if (row.first>0) Sweep(out,float(a),float(a+std::max(3,int((b-a)*row.first))),top+75.5f,t,ink,.8f);
    } else if (row.chart==SheetChart::Compare) {
        Sweep(out,left,at(row.first),y-14,t,ice);
        Sweep(out,left,at(row.second),y+14,t,gold);
    } else if (row.chart==SheetChart::Interval) {
        Sweep(out,at(row.first),at(row.second),y,t,ink);
    } else if (row.chart==SheetChart::Moment) {
        if (row.first>=0) out.Ring(at(row.first),y,8+10*t,Tint(0xd48b20,1-t),2);
    } else if (!s.UnitSheet()) {
        const auto f=row.chart==SheetChart::Split ? std::max(row.second,row.splitTotal) : row.first;
        Sweep(out,left,at(f),y,t,ink);
    }
    // A zero-damage companion still participates in the roster focus.
    // Illuminate the edge of the card, never fabricate a filled gauge.
    if (s.section==10 || (row.first<=0 && row.second<=0 && !s.duel && row.readouts.empty())) {
        const float x=s.section==10 ? s.RosterStart(i)+4.f : 20.f;
        const float cy=top+20+40*t, a=std::sin(t*tau*.5f);
        out.Line(x,cy-14,x,cy+14,Tint(0xbb8824,a*.76f),2.6f);
        Beacon(out,x,cy,3,ink,a);
    }
    // Trace the actual gauges.
    for (std::size_t j=0;j<row.readouts.size();++j) {
        const auto& cell=row.readouts[j];
        if (cell.fraction<=0) continue;
        const auto [x,cy]=s.ReadoutPos(i,j);
        Sweep(out,x,x+(s.ReadoutPitch()-28)*float(std::min(1.,cell.fraction)),top+cy,
              Wrap(t-j*.08f),j?ice:mint,.77f);
    }
    if (row.readouts.empty()) return;
    if (!row.groups.empty()) {
        // Long build sheets may contain fifty or more values. Follow a
        // chapter divider instead of flashing through individual cells.
        const float group=phase*row.groups.size();
        const auto start=row.groups[std::min(std::size_t(group),row.groups.size()-1)].first;
        if (start>=row.readouts.size()) return;
        const float dividerY=top+int(s.ReadoutPos(i,start).second)-48-Sheet::groupHeight+17;
        const float end=start<s.BesideCard(i) ? 30.f+2*s.ReadoutPitch() : s.Width()-42.f;
        const float p=Wrap(group);
        out.Ring(50,dividerY-1,6+8*p,Tint(0xbf8231,1-p),1.8f);
        Sweep(out,std::max(248.f,end*.45f),end,dividerY,p,ink);
        return;
    }
    const float atCell=phase*row.readouts.size();
    const auto j=std::min(std::size_t(atCell),row.readouts.size()-1);
    const auto [x,cy]=s.ReadoutPos(i,j);
    const float light=std::sin(Wrap(atCell)*tau*.5f);
    out.Line(x+16,top+cy-23,x+s.ReadoutPitch()-42,top+cy-23,Tint(ink,light*.17f),46);
    out.Line(x-7,top+cy-38,x-7,top+cy-9,Tint(0xbb8625,light*.88f),3);
}

void Journal(auto& out,const Sheet& s,float phase) {
    const float x=s.compact?103.f:125.f;
    const float cursor=phase*s.rows.size();
    const float u=Wrap(cursor),a=Ease(std::min(u*5,(1-u)*3));
    const float y=s.Top()+(std::floor(cursor)+.5f)*s.RowHeight();
    const float r=s.RowHeight()*.5f-9;
    const unsigned ink=s.section==6?gold:ice;
    out.Line(x+24+r,y,s.Width()-24-r,y,Tint(ink,.17f*a),r*2);
    out.Line(x+16,y-18*a,x+16,y+18*a,Tint(ink,a),3);
    // Carry the marker down the rail instead of blinking from row to row.
    const float next=std::floor(cursor)+1<s.rows.size() ? Ease((u-.57f)/.43f) : 0;
    const float cy=y+next*s.RowHeight();
    out.Ring(x,y,7+u*11,Tint(ink,a),2);
    if (next>0) out.Line(x,y,x,cy,Tint(ink,(1-next)*.84f),3);
    Beacon(out,x,cy,5,ink,std::max(a,4*next*(1-next)));
    Flare(out,x,cy,10,ink,a);
    Sweep(out,x+40,float(s.Width()-40),y+r+1,u,ink,.8f);
}

// The cursor is shared by every lane; the highlighted marks come from the
// grouped icons and intervals actually drawn, not a second guess at hit times.
void Playhead(auto& out,float x,float top,float bottom) {
    out.Line(x,top,x,bottom,0x1db57f16,10);
    out.Line(x,top,x,bottom,0xbbc08318,1.5f);
    out.Dot(x,top,4,0xffc28c31);
    Beacon(out,x,top,3.4f,ice);
}
void Hit(auto& out,float x,float y,float distance) {
    const float k=1.f-std::abs(distance)/37.f;
    if (k<=0) return;
    out.Ring(x,y,19+(1-k)*3,Tint(gold,k),2.8f);
    out.Ring(x,y,17,Tint(0xffffff,k),1.3f);
    Beacon(out,x,y-19,3.8f,gold,k);
}
} // namespace damage_stats::motion
