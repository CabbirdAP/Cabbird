// SPDX-License-Identifier: AGPL-3.0-only
#include "report_image.hpp"
#include "report_motion.hpp"
#include "report_icons.hpp"
#include "live_meter.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <random>

namespace damage_stats {
namespace {
std::wstring Wide(const std::string& value) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    std::wstring text(length, L'\0');
    if (length) MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, text.data(), length);
    return text;
}
std::string Group(std::uint64_t value) {
    auto text = std::to_string(value);
    for (auto pos = text.size(); pos > 3; pos -= 3) text.insert(pos - 3, ",");
    return text;
}
std::string Decimal(double value) {
    char result[64]{};
    std::snprintf(result, sizeof(result), "%.1f", value);
    return result;
}
}

static bool HasIconContent(Gdiplus::Bitmap& image) {
    using namespace Gdiplus;
    Rect bounds(0, 0, int(image.GetWidth()), int(image.GetHeight()));
    BitmapData data{};
    if (image.LockBits(&bounds, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return false;
    const auto* pixels = static_cast<const BYTE*>(data.Scan0);
    // GDI+ can accept malformed filter bytes and return rows of flat stripes.
    bool varied = false;
    for (int y = 0; y < bounds.Height && !varied; ++y) {
        const auto* line = reinterpret_cast<const ARGB*>(pixels + y * data.Stride);
        varied = std::any_of(line + 1, line + bounds.Width, [first = line[0]](ARGB p) { return p != first; });
    }
    return image.UnlockBits(&data) == Ok && varied;
}

// Keep the source stream alive for as long as GDI+ uses the bitmap.
static auto IconStream(std::span<const std::uint8_t> bytes) {
    IStream* stream{};
    if (!bytes.empty() && SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) {
        if (FAILED(stream->Write(bytes.data(), static_cast<ULONG>(bytes.size()), nullptr)) ||
            FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) {
            stream->Release();
            stream = nullptr;
        }
    }
    return std::unique_ptr<IStream, void(*)(IStream*)>(stream, [](IStream* s) { s->Release(); });
}

// Decode the landscape once on load, never on the render thread or per frame.
void ReportIcons::LoadSky(const std::filesystem::path& path) {
    using namespace Gdiplus;
    GdiplusStartupInput startup;
    ULONG_PTR token{};
    if (GdiplusStartup(&token, &startup, nullptr)!=Ok) return;
    struct Shutdown { ULONG_PTR token; ~Shutdown(){GdiplusShutdown(token);} } shutdown{token};
    Bitmap original(path.c_str());
    if (original.GetLastStatus()!=Ok) return;
    std::vector<std::uint32_t> pixels(skyWidth*skyHeight);
    {
        Bitmap scaled(skyWidth,skyHeight,skyWidth*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
        Graphics g(&scaled);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        if (g.DrawImage(&original,0,0,skyWidth,skyHeight)!=Ok) return;
    }
    sky_=std::move(pixels);
}

void ReportIcons::LoadOverrides(const std::filesystem::path& directory, std::size_t remaining) {
    // Only validate external replacements here. The archive is checked before release.
    std::error_code ec;
    const std::filesystem::directory_iterator entries(directory, ec);
    if (ec || entries == std::filesystem::directory_iterator{}) return;
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &startup, nullptr) != Gdiplus::Ok) return;
    struct Shutdown { ULONG_PTR token; ~Shutdown() { Gdiplus::GdiplusShutdown(token); } } shutdown{token};
    for (const auto& entry : entries) {
        if (!entry.is_regular_file(ec) || entry.is_symlink(ec)) continue;
        const auto name = entry.path().filename().u8string();
        const std::string key(name.begin(), name.end());
        const auto size = entry.file_size(ec);
        if (!Named(key) || ec || size < 45 || size > 1024 * 1024) continue;
        const auto found = images_.find(key);
        const auto available = remaining + (found == images_.end() ? 0 : found->second.png.size());
        if (size > available) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) ||
            std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) ||
            std::memcmp(bytes.data() + size - 12, "\0\0\0\0IEND\xae\x42\x60\x82", 12)) continue;
        auto stream = IconStream(bytes);
        if (!stream) continue;
        Gdiplus::Bitmap image(stream.get());
        if (image.GetLastStatus() != Gdiplus::Ok || image.GetWidth() > 2048 || image.GetHeight() > 2048 ||
            !HasIconContent(image)) continue;
        remaining = available - bytes.size();
        images_[key].png = std::move(bytes);
        images_[key].viewport={};
        images_[key].custom=true;
    }
}

// Rasterize text, rulers and image cells at final output resolution.


static std::unique_ptr<Gdiplus::Bitmap> IconBitmap(std::span<const std::uint8_t> bytes, int size, bool portrait = false,
                                                     std::array<int,3> viewport = {}, const ReportArt::Sprite* native = nullptr) {
    using namespace Gdiplus;
    // Retain detail for the 4x export without enlarging tiny source sprites.
    size=native ? std::clamp(std::max(native->width,native->height),size*2,size*4) : size*2;
    if (native) {
        Bitmap sprite(native->width,native->height,native->width*4,PixelFormat32bppARGB,
            reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(native->pixels.data())));
        auto result=std::make_unique<Bitmap>(size,size,PixelFormat32bppARGB);
        Graphics resize(result.get());
        resize.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        resize.SetPixelOffsetMode(PixelOffsetModeHalf);
        if (portrait) {
            // Fill the avatar mask by cropping, never by stretching a vertical
            // team illustration or letterboxing it in a square.
            const int side=std::min(native->subjectWidth,native->subjectHeight);
            const int x=native->subjectX+(native->subjectWidth-side)/2;
            const int y=native->subjectY+(native->subjectHeight-side)/3;
            if (side && resize.DrawImage(&sprite,Rect(0,0,size,size),x,y,side,side,UnitPixel)==Ok)
                return result;
        }
        const int w=std::max(1,int(size*std::min(1.f,native->aspect)));
        const int h=std::max(1,int(size*std::min(1.f,1/native->aspect)));
        if (resize.DrawImage(&sprite,(size-w)/2,(size-h)/2,w,h)==Ok) return result;
    }
    auto stream = IconStream(bytes);
    if (!stream) return nullptr;
    Bitmap original(stream.get());
    if (original.GetLastStatus() != Ok || original.GetWidth() > 2048 || original.GetHeight() > 2048) return nullptr;
    auto icon = std::make_unique<Bitmap>(size, size, PixelFormat32bppARGB);
    Graphics resize(icon.get());
    resize.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    resize.SetPixelOffsetMode(PixelOffsetModeHalf);
    if (portrait) {
        const int w = int(original.GetWidth()), h = int(original.GetHeight()), side = std::min(w,h);
        const auto [left,top,width]=viewport;
        const bool focused=width>0 && width<=100 && left>=0 && top>=0 && left<=100-width && top<=100-width;
        const int x=(w-side)/2+(focused ? side*left/100 : 0);
        const int y=(h-side)/2+(focused ? side*top/100 : 0);
        const int extent=focused ? side*width/100 : side;
        if (resize.DrawImage(&original, Rect(0,0,size,size), x, y, extent, extent, UnitPixel) != Ok)
            return nullptr;
    } else if (resize.DrawImage(&original, 0, 0, size, size) != Ok) return nullptr;
    return icon;
}

static auto SkillBitmap(const ReportIcons& icons,const std::string& id,int size) {
    return IconBitmap(icons.Skill(id),size,false,{},icons.NativeSkill(id));
}

static auto PortraitBitmap(const ReportIcons& icons,bool pet,const std::string& id,int size,unsigned form=0,KiboColors colors={}) {
    return IconBitmap(icons.Portrait(pet,id),size,true,icons.HeroViewport(id),
                      icons.Head(icons.CardId(pet,id,form,colors)));
}

static bool DrawReceiver(Gdiplus::Graphics& g,const ReportIcons& icons,const BuildUnit* actor,
                         int x,int y,int d,Gdiplus::ARGB accent) {
    using namespace Gdiplus;
    if (!actor) return false;
    auto face=PortraitBitmap(icons,actor->companion,actor->PortraitId(),d,actor->special.value_or(0),actor->colors);
    if (!face) return false;
    const auto state=g.Save();
    GraphicsPath clip;
    clip.AddEllipse(x,y,d,d);
    SolidBrush wash(actor->companion ? 0xffc8e7d8 : 0xffc8dcec);
    g.FillPath(&wash,&clip);
    g.SetClip(&clip,CombineModeIntersect);
    g.DrawImage(face.get(),x,y,d,d);
    g.Restore(state);
    Pen rim(Color(accent),1.4f);
    g.DrawEllipse(&rim,x-1,y-1,d+2,d+2);
    return true;
}

static TimelineArt PaintTimelinePixels(const Encounter& encounter, const Formation& formation, const nlohmann::json& names,
                          const ReportIcons& icons, std::span<const Timeline* const> events,
                          std::span<const BuffRange* const> ranges, double from, double to, int page, bool rgba, int density=1) {
    using namespace Gdiplus;
    TimelineArt result;
    if (to <= from) return result;
    constexpr int width = TimelineArt::width, row = TimelineArt::buffHeight;
    constexpr ARGB colors[]{0xff3877a4,0xff228778,0xffa06c31,0xff7066a5,0xffb35c73};
    FontFamily family(L"Microsoft YaHei UI");
    Font font(family.IsAvailable() ? &family : FontFamily::GenericSansSerif(), 14.f, FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(StringAlignmentCenter);
    const auto x = [&](double t) {
        return static_cast<int>(std::clamp((t - from) / (to - from), 0., 1.) * (width - 1));
    };
    const auto paint = [&](std::vector<std::uint32_t>& pixels, int w,int h, auto draw) {
        const int scale=density;
        w*=scale;
        h*=scale;
        pixels.resize(w*h);
        Bitmap canvas(w,h,w*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(pixels.data()));
        {
            Graphics g(&canvas);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.Clear(Color(0xfffafbf8));
            g.ScaleTransform(float(scale),float(scale));
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            draw(g);
        }
        if (rgba)
            for (auto& p : pixels) p = (p & 0xff00ff00u) | ((p & 255u) << 16) | ((p >> 16) & 255u);
    };
    const auto rail=[&](Graphics& g,int start,int y,int h) {
        Pen guide(Color(0xffd0d9d8),1.1f);
        g.DrawLine(&guide,start,y+h/2,start+width-1,y+h/2);
        SolidBrush tick(0xffaababb);
        for (int i=0;i<=8;++i) {
            const int u=start+(width-1)*i/8;
            g.FillEllipse(&tick,u-2,y+h/2-2,4,4);
            if (!(i%2)) g.DrawLine(&guide,u,y+4,u,y+h-5);
        }
        Pen edge(Color(0xffe0e5e4),1.f);
        g.DrawLine(&edge,0,y+h-1,start+width,y+h-1);
    };
    std::map<std::string, std::unique_ptr<Bitmap>> decoded;
    const auto image = [&](const Timeline& event) -> Bitmap* {
        const auto& id=event.skill_id;
        auto [it, inserted] = decoded.try_emplace(id+"@"+event.player+"@"+event.source_id);
        if (inserted) {
            it->second=SkillBitmap(icons,id,30);
            if (!it->second) if (auto* unit=encounter.Unit(event.player,event.source_id))
                it->second=PortraitBitmap(icons,unit->companion,unit->PortraitId(),30,unit->special.value_or(0),unit->colors);
        }
        return it->second.get();
    };
    for (std::size_t i = 0; i < formation.units.size(); ++i) {
        const auto& unit = formation.units[i];
        if (unit.id.empty()) continue;
        auto& actions = result.actions[i];
        for (auto pos : unit.events) {
            const auto& event = encounter.timeline.at(pos);
            if (!event.seconds || *event.seconds < from || *event.seconds > to ||
                !std::binary_search(events.begin(), events.end(), &event)) continue;
            if (event.kind == "action" || event.kind == "release" || event.kind == "hit" || event.kind == "swap")
                actions.push_back(&event);
        }
        paint(result.labels[i],TimelineArt::keyWidth,TimelineArt::laneHeight,[&](Graphics& g) {
            const auto* actor=encounter.Unit(formation.player_id,unit.id);
            const bool pet=actor && actor->companion;
            const int inset=pet && !actor->pairedHero.empty() ? 26 : 0;
            const ARGB tint=pet ? 0xff248276 : 0xff456e97;
            LinearGradientBrush wash(Rect(0,0,TimelineArt::keyWidth,48),Color(pet?0xffd2eae3:0xffd8e6f2),
                                     Color(pet?0xfff0f7ee:0xfff1f4f8),0.f);
            g.FillRectangle(&wash,0,0,TimelineArt::keyWidth-2,47);
            if (inset) {
                Pen link(Color(0xff71afa2),2.f);
                g.DrawLine(&link,16,0,16,24);
                g.DrawLine(&link,16,24,29,24);
                SolidBrush star(tint);
                Point pts[]{{16,18},{21,24},{16,30},{11,24}};
                g.FillPolygon(&star,pts,4);
            }
            int left=10+inset;
            if (DrawReceiver(g,icons,actor,left,6,36,tint)) left+=46;
            SolidBrush name(pet?0xff176655:0xff233954);
            Font bold(family.IsAvailable() ? &family : FontFamily::GenericSansSerif(),18.f,FontStyleBold,UnitPixel);
            format.SetAlignment(StringAlignmentNear);
            const auto wide=Wide(unit.name);
            g.DrawString(wide.c_str(),-1,&bold,RectF(float(left),0,float(TimelineArt::keyWidth-left-5),46),&format,&name);
        });
        paint(result.lanes[i],width,TimelineArt::laneHeight,[&](Graphics& g) {
            rail(g,0,0,TimelineArt::laneHeight);
            SolidBrush tile(0xff26384b),badge(0xffffe299),shadow(0x36233845);
            Pen outline(Color(0xfff8f6eb),1.6f);
            const auto leftOf=[&](const auto* event){return std::clamp(x(*event->seconds)-17,1,width-36);};
            for (std::size_t first=0;first<actions.size();) {
                const auto* event=actions[first];
                const int left=leftOf(event);
                result.centers[i].push_back(left+17);
                auto last=first+1;
                while (last<actions.size() && leftOf(actions[last])-left<42) {
                    if (event->kind=="hit" && actions[last]->kind=="action") event=actions[last];
                    ++last;
                }
                g.FillEllipse(&shadow,left-1,7,37,37);
                g.FillEllipse(&tile,left,5,34,34);
                if (auto* icon=image(*event)) g.DrawImage(icon,left+2,7,30,30);
                else {
                    auto name=Wide(event->label);
                    SolidBrush ink(0xfff2f6ff);
                    if (!name.empty()) g.DrawString(name.c_str(),1,&font,PointF(float(left+8),12.f),&ink);
                }
                g.DrawEllipse(&outline,left,5,34,34);
                if (last-first>1) {
                    const auto label=std::to_wstring(last-first);
                    const int w=std::max(18,6+9*int(label.size()));
                    const int px=std::min(width-w-1,left+21);
                    g.FillEllipse(&badge,px,27,w,18);
                    SolidBrush ink(0xff302c29);
                    format.SetAlignment(StringAlignmentCenter);
                    g.DrawString(label.c_str(),-1,&font,RectF(float(px)-2,26.f,float(w)+4,19.f),&format,&ink);
                }
                first=last;
            }
        });
    }
    // A row has one stable recipient, effect and stack count. Re-applications
    // occupy the same rail; unrelated buffs never share a label.
    const int begin=page*TimelineArt::pageRows;
    for (const auto& unit:formation.units) {
        if (unit.id.empty()) continue;
        std::map<std::pair<std::size_t,std::uint64_t>,int> tracks;
        for (auto pos:unit.buff_ranges) {
            const auto& buff=encounter.buff_ranges.at(pos);
            if (buff.from>=to || buff.to<=from || !std::binary_search(ranges.begin(),ranges.end(),&buff)) continue;
            const auto [it,fresh]=tracks.try_emplace(std::pair{buff.group,buff.stacks},result.totalRows);
            if (fresh) ++result.totalRows;
            const int index=it->second-begin;
            if (index>=0 && index<TimelineArt::pageRows) {
                const int left=x(buff.from);
                result.bandRows[index].push_back({&buff,left,buff.to>=to ? width : std::max(left+1,x(buff.to))});
            }
        }
    }
    result.rows=std::clamp(result.totalRows-begin,0,TimelineArt::pageRows);
    constexpr int key=TimelineArt::keyWidth;
    if (result.rows) paint(result.bands,TimelineArt::bandWidth,row*result.rows,[&](Graphics& g) {
        const auto lookup=[&](const char* table,const std::string& id)->std::string {
            const auto group=names.find(table);
            if (group==names.end()) return {};
            const auto found=group->find(id);
            return found!=group->end() && found->is_string() ? found->get<std::string>() : std::string{};
        };
        const auto* face=family.IsAvailable()?&family:FontFamily::GenericSansSerif();
        const auto label=[&](int x,int y,int w,int h,int size,const std::string& s,ARGB color,bool bold) {
            if (s.empty()) return;
            const auto wide=Wide(s);
            SolidBrush brush(color);
            const int style=bold?FontStyleBold:FontStyleRegular;
            Font main(face,float(size),style,UnitPixel);
            RectF box;
            g.MeasureString(wide.c_str(),-1,&main,PointF{},&format,&box);
            Font fitted(face,box.Width>w ? std::max(11.f,size*(w-4)/box.Width) : float(size),style,UnitPixel);
            g.DrawString(wide.c_str(),-1,&fitted,RectF(float(x),float(y),float(w),float(h)),&format,&brush);
        };
        format.SetTrimming(StringTrimmingNone);
        format.SetAlignment(StringAlignmentNear);
        for (int i=0;i<result.rows;++i) {
            const auto& intervals=result.bandRows[i];
            const auto& b=*intervals.front().data;
            const int y=i*row,cy=y+row/2;
            const auto ink=colors[b.group%std::size(colors)];
            SolidBrush paper(0xffedf1ef);
            g.FillRectangle(&paper,0,y,key,row);
            rail(g,key,y,row);
            const auto known=encounter.buff_names.find(b.buff_id);
            auto name=known==encounter.buff_names.end()?lookup("buffs",b.buff_id):known->second;
            if (name.empty()) name=b.buff_id;
            if (b.stacks>1) name+=" ×"+std::to_string(b.stacks);
            const auto effect=lookup("buff_descriptions",b.buff_id);
            const bool desc=!effect.empty() && name.find(effect)==name.npos && effect.find_first_of("{}<>\r\n")==std::string::npos;
            SolidBrush disc(ink);
            const auto* recipient=encounter.Unit(formation.player_id,b.target_id);
            if (!DrawReceiver(g,icons,recipient,7,cy-18,36,ink)) {
                // No portrait in an older recording: keep the effect, not a fake seat number.
                if (auto icon=IconBitmap({},32,false,{},icons.art.Buff(b.buff_id)))
                    g.DrawImage(icon.get(),9,cy-16,32,32);
                else g.FillEllipse(&disc,18,cy-6,12,12);
            }
            auto who=encounter.BuffActor(b,false);
            if (who.empty()) who=b.target;
            label(48,y+(desc?0:6),key-53,21,15,who,ink,true);
            label(48,y+(desc?19:28),key-53,23,17,name,0xff262d3b,true);
            if (desc) label(48,y+41,key-53,20,14,effect,0xff485363,false);
            for (const auto& band:intervals) {
                const int a=key+band.left,z=key+band.right;
                Pen duration(Color(ink),10.f);
                duration.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
                if (z-a<8) {
                    const int cx=std::clamp((a+z)/2,key+6,key+width-7);
                    Point gem[]{{cx-6,cy},{cx,cy-7},{cx+6,cy},{cx,cy+7}};
                    g.FillPolygon(&disc,gem,4);
                    continue;
                }
                const int start=std::max(a,key+6),end=std::min(z,key+width-6);
                g.DrawLine(&duration,start,cy,end,cy);
                SolidBrush light(0xfffff6cc);
                g.FillEllipse(&light,start-2,cy-2,4,4);
                if (end-start>8) g.FillEllipse(&light,end-2,cy-2,4,4);
            }
            if (intervals.size()==1) {
                const auto& t=*intervals.front().data;
                const double start=std::max(from,t.from), stop=std::min(to,t.to);
                const auto caption=stop-start<0.1 ? std::to_string(std::max(1L,std::lround((stop-start)*1000)))+" ms" :
                    Decimal(start)+" – "+Decimal(stop)+" s";
                const int l=std::clamp((intervals.front().left+intervals.front().right)/2-80,0,width-160);
                format.SetAlignment(StringAlignmentCenter);
                label(key+l,y+39,160,22,14,caption,ink,false);
                format.SetAlignment(StringAlignmentNear);
            }
        }
    });
    return result;
}

TimelineArt PaintTimeline(const Encounter& encounter, const Formation& formation, const nlohmann::json& names,
                          const ReportIcons& icons, std::span<const Timeline* const> events,
                          std::span<const BuffRange* const> ranges, double from, double to, int page, int density) {
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &startup, nullptr) != Gdiplus::Ok) return {};
    struct Shutdown { ULONG_PTR token; ~Shutdown() { Gdiplus::GdiplusShutdown(token); } } shutdown{token};
    return PaintTimelinePixels(encounter, formation, names, icons, events, ranges, from, to, page, true, density);
}

namespace {
using namespace Gdiplus;
constexpr CLSID kPngCodec{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
constexpr ARGB kPaper=0xffe6ece9, kAccent=0xff256782, kTeal=0xff177362, kCoral=0xffaf475d;
constexpr ARGB kAmber=0xff925821, kInk=0xff282d3b, kMuted=0xff515c6b;
constexpr ARGB kPalette[]{kAccent,kTeal,kCoral,kAmber,0xff755996};
constexpr ARGB kNight=0xff282c38, kLemon=0xffffedac;
constexpr ARGB kSun=0xffffda8a, kCloud=0xffe8f5f9;
constexpr ARGB kSpectrum[]{0xff68cbe8,0xff68dfb9,0xfffe96a5,kSun,0xffc5b5ff};
constexpr ARGB kTrack=0x22414148, kRule=0x36404a53;

// Use the complete section as a sheet of frosted glass. The image never
// participates in header layout. Tall lists repeat an upright, edge-faded
// view rather than stretching a face over hundreds of rows.
void GalleryGlass(Graphics& g,const ReportArt::Canvas& canvas,int width,int height,GlassStyle style) {
    const auto& image=canvas.image;
    if (style.transparency==100) {
        SolidBrush hidden(0xfff7fafa);
        g.FillRectangle(&hidden,0,0,width,height);
        return;
    }
    LinearGradientBrush paper(Rect(0,-1,width,height+2),Color(0xfff6f6ee),Color(0xffcedfe6),65.f);
    g.FillRectangle(&paper,0,0,width,height);
    Bitmap source(image.width,image.height,image.width*4,PixelFormat32bppARGB,
                  reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(image.pixels.data())));
    // Original and zero-blur never go through an intermediate thumbnail.
    // The logical aspect may differ from the dimensions of a packed sprite.
    int sw=image.width,sh=image.height;
    std::unique_ptr<Bitmap> soft;
    Bitmap* picture=&source;
    ImageAttributes wrap;
    wrap.SetWrapMode(WrapModeTileFlipXY);
    const int bands=BackdropFit::Bands(width,height);
    const auto box0=BackdropFit::Inside(width,height/bands,image.aspect,style.focus);
    const bool feather=!image.cutout && (box0.w<width || box0.h<height/bands);
    if (style.Blur() || canvas.subject.width || feather) {
        const float factor=style.Scale();
        sw=std::max(1,int(sw*factor));
        sh=std::max(1,int(sh*factor));
        soft=std::make_unique<Bitmap>(sw,sh,PixelFormat32bppPARGB);
        Graphics filter(soft.get());
        filter.SetInterpolationMode(InterpolationModeHighQualityBilinear);
        filter.DrawImage(&source,Rect(0,0,sw,sh),0,0,image.width,image.height,UnitPixel,&wrap);
        const auto& face=canvas.subject;
        if (face.width) {
            Bitmap layer(face.width,face.height,face.width*4,PixelFormat32bppARGB,
                         reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(face.pixels.data())));
            const auto fit=BackdropFit::Inside(sw,sh,face.aspect,50);
            filter.DrawImage(&layer,Rect(fit.x,fit.y,fit.w,fit.h),0,0,face.width,face.height,UnitPixel,&wrap);
        }
        picture=soft.get();
    }
    Bitmap fog(16,12,PixelFormat32bppPARGB);
    {
        Graphics blur(&fog);
        blur.SetInterpolationMode(InterpolationModeHighQualityBilinear);
        // Use the scenery only so that there is no ghost of the subject.
        blur.DrawImage(&source,Rect(0,0,16,12),0,0,image.width,image.height,UnitPixel,&wrap);
    }
    if (feather) {
        // Fade the actual border into the extension instead of painting a
        // second pale strip on both sides of a sharply cut rectangle.
        BitmapData data{};
        Rect rect(0,0,sw,sh);
        if (picture->LockBits(&rect,ImageLockModeRead|ImageLockModeWrite,PixelFormat32bppARGB,&data)==Ok) {
            const bool side=box0.w<width;
            const int extent=side ? sw : sh;
            const int radius=std::max(1,extent/11);
            const bool before=side ? box0.x>0 : box0.y>0;
            const bool after=side ? box0.x+box0.w<width : box0.y+box0.h<height/bands;
            auto* base=static_cast<BYTE*>(data.Scan0);
            for (int depth=0;depth<radius;++depth) {
                const float t=float(depth)/radius;
                const unsigned a=unsigned(255*t*t*(3-2*t));
                for (int i=0;i<(side ? sh : sw);++i) {
                    auto* p=base+3+i*(side ? data.Stride : 4);
                    const int step=side ? 4 : data.Stride;
                    if (before) p[depth*step]=BYTE(p[depth*step]*a/255);
                    if (after) p[(extent-1-depth)*step]=BYTE(p[(extent-1-depth)*step]*a/255);
                }
            }
            picture->UnlockBits(&data);
        }
    }
    Rect visible;
    g.GetVisibleClipBounds(&visible);
    for (int i=0;i<bands;++i) {
        const int y=int(std::int64_t(height)*i/bands);
        const int end=int(std::int64_t(height)*(i+1)/bands);
        if (end<=visible.Y || y>=visible.GetBottom()) continue;
        const int pitch=end-y;
        const auto box=BackdropFit::Inside(width,pitch,image.aspect,style.focus);
        const auto state=g.Save();
        g.SetClip(Rect(0,y,width,pitch),CombineModeIntersect);
        g.SetInterpolationMode(InterpolationModeBilinear);
        // A soft extension fills both portrait and landscape margins.
        g.DrawImage(&fog,Rect(0,y,width,pitch),0,0,16,12,UnitPixel,&wrap);
        SolidBrush frost(0x44e8f1f5);
        g.FillRectangle(&frost,0,y,width,pitch);
        g.SetInterpolationMode(style.Blur() ? InterpolationModeBilinear : InterpolationModeHighQualityBicubic);
        g.DrawImage(picture,Rect(box.x,y+box.y,box.w,box.h),0,0,sw,sh,UnitPixel,&wrap);
        const bool acrylic=style.material==GlassStyle::Acrylic;
        const ARGB light=style.Tint(acrylic?0xfff4df:0xf7fafa);
        const ARGB cool=style.Tint(acrylic?0xc1e4ff:0xf7fafa);
        LinearGradientBrush wash(Rect(0,y-1,width,pitch+2),Color(light),Color(cool),90.f);
        constexpr ARGB join=0xffe6eff4;
        Color colors[]{Color(i ? join : light),Color(light),Color(cool),
                       Color(i+1<bands ? join : cool)};
        REAL stops[]{0,.07f,.93f,1};
        wash.SetInterpolationColors(colors,stops,4);
        g.FillRectangle(&wash,0,y,width,pitch);
        g.Restore(state);
    }
}

// Pin one published frame while GDI+ reads it. The original sky stays
// visible until a selected panorama is ready, and on missing resources.
bool Landscape(Graphics& g,const ReportIcons* icons,const std::string& scene,int width,int height,bool board,
               const GlassStyle* playerStyle) {
    const auto state=g.Save();
    g.SetClip(Rect(0,0,width,height),CombineModeIntersect);
    const int field=std::min(height,width);
    if (playerStyle) {
        // Leave a translucent foreground for the player underneath. Render
        // from the requested snapshot, not whichever clip is now playing.
        const auto style=*playerStyle;
        if (style.material==GlassStyle::Acrylic && style.transparency<100) {
            LinearGradientBrush tint(Rect(0,-1,width,height+2),Color(style.Tint(0xfff4df)),
                                     Color(style.Tint(0xc1e4ff)),90.f);
            g.SetCompositingMode(CompositingModeSourceCopy);
            g.FillRectangle(&tint,0,0,width,height);
        } else g.Clear(Color(style.Tint(0xf7fafa)));
        g.Restore(state);
        return true;
    }
    const auto frame=icons ? icons->art.Background() : nullptr;
    if (frame && frame->image.width) {
        GalleryGlass(g,*frame,width,height,icons->art.glass.load());
        g.Restore(state);
        return true;
    }
    const bool sky=icons && !icons->Sky().empty();
    const auto* art=!sky && icons ? icons->art.CardBack(scene,{},false) : nullptr;
    if (!sky && !art && icons) art=icons->art.Get(ReportArt::panorama);
    const int horizon=std::min(field,art ? width*9/16 : board ? 420 : 352);
    const auto backdrop=[&](Bitmap& source,float aspect) {
        const int sw=int(source.GetWidth()),sh=int(source.GetHeight());
        const int w=std::clamp(int(sw*width/(aspect*horizon)),1,sw);
        const int h=std::clamp(int(sh*aspect*horizon/width),1,sh);
        // Keep the moon and floating island in frame even on a narrow
        // dashboard or a short single-row ranking.
        const int cropY=sky ? (sh-h)/4 : (sh-h)/2;
        g.DrawImage(&source,Rect(0,0,width,horizon),sky ? sw-w : (sw-w)/2,cropY,w,h,UnitPixel);
    };
    LinearGradientBrush paper(Rect(0,-1,width,field+2),Color(0xffd5e2e8),Color(kPaper),90.f);
    g.FillRectangle(&paper,0,0,width,field);
    if (art) {
        Bitmap source(art->width,art->height,art->width*4,PixelFormat32bppARGB,
            reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(art->pixels.data())));
        backdrop(source,art->aspect);
    } else if (sky) {
        Bitmap source(ReportIcons::skyWidth,ReportIcons::skyHeight,ReportIcons::skyWidth*4,PixelFormat32bppPARGB,
            reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(icons->Sky().data())));
        backdrop(source,float(ReportIcons::skyWidth)/ReportIcons::skyHeight);
    }
    // Preserve the vista on the right, with a soft light scrim under text.
    const int veilWidth=width*(sky ? 68 : 75)/100;
    LinearGradientBrush veil(Rect(-1,0,veilWidth+2,horizon),Color(0xfaf8faf4),Color(0x00fafaf4),0.f);
    Color colors[]{Color(0xf4fafaf5),Color(sky ? 0xbafafaf5 : 0xe9fafaf5),Color(0x00ffffff)};
    REAL stops[]{0,.55f,1};
    veil.SetInterpolationColors(colors,stops,3);
    g.FillRectangle(&veil,0,0,veilWidth,horizon);
    const int start=horizon*(board ? 5 : 3)/10;
    LinearGradientBrush mist(Rect(0,start-1,width,horizon-start+2),Color(kPaper&0xffffff),Color(kPaper),90.f);
    g.FillRectangle(&mist,0,start,width,horizon-start);
    SolidBrush base(kPaper);
    g.FillRectangle(&base,0,horizon,width,field-horizon);
    const int left=width*59/100,cy=field/2;
    LinearGradientBrush shade(Rect(0,0,width,field+1),Color(0x08ffffff),Color(0x5da5babf),90.f);
    g.FillEllipse(&shade,left-14,cy-width,width*2,width*2);
    Pen rim(Color(0xb6ffffff),1.3f);
    g.DrawEllipse(&rim,left,cy-width,width*2,width*2);
    rim.SetDashStyle(DashStyleDot);
    g.DrawEllipse(&rim,left+8,cy-width,width*2,width*2);
    LinearGradientBrush bottom(Rect(0,field*2/3-1,width,field-field*2/3+2),Color(kPaper&0xffffff),Color(kPaper),90.f);
    g.FillRectangle(&bottom,0,field*2/3,width,field-field*2/3);
    g.Restore(state);
    return false;
}

void Star(Graphics& g, int x, int y, int r, ARGB ink) {
    Point tips[]{{x,y-r},{x+r/4,y-r/4},{x+r,y},{x+r/4,y+r/4},
                 {x,y+r},{x-r/4,y+r/4},{x-r,y},{x-r/4,y-r/4}};
    SolidBrush fill(ink);
    g.FillPolygon(&fill,tips,8);
}

void RoundRectPath(GraphicsPath& path, int x, int y, int w, int h, int r) {
    const int d = r*2;
    path.AddArc(x,y,d,d,180,90);
    path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);
    path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
}
// Protect the labels on a dark illustration without bleaching the whole scene.
void CaptionLight(Graphics& g,int width,int height) {
    LinearGradientBrush veil(Rect(-1,0,width+2,height),Color(0xcaf8fbff),Color(0x00f8fbff),0.f);
    Color colors[]{Color(0xcaf8fbff),Color(0xb5f8fbff),Color(0x00f8fbff)};
    REAL stops[]{0,.53f,1};
    veil.SetInterpolationColors(colors,stops,3);
    g.FillRectangle(&veil,0,0,width,height);
}

void Panel(Graphics& g,int x,int y,int w,int h,int radius,ARGB surface=0xffffffff,int cardFade=-1) {
    GraphicsPath path;
    RoundRectPath(path,x,y,w,h,std::min({radius,w/2,h/2}));
    if (surface==0xffffffff) {
        // Only the card fill fades. Glyphs, numbers and portraits remain opaque.
        const int alpha=255-std::max(0,cardFade)*255/100;
        const int edgeLight=std::min(12,255-alpha);
        LinearGradientBrush glass(Rect(x,y,w+1,h),
            cardFade<0 ? Color(0xe6ffffff) : Color(BYTE(alpha+edgeLight),255,255,255),
            cardFade<0 ? Color(0xb6fffefb) : Color(BYTE(alpha-edgeLight),255,255,255),0.f);
        g.FillPath(&glass,&path);
        Pen edge(Color(0xdeffffff),1.f);
        g.DrawPath(&edge,&path);
    } else {
        SolidBrush fill(surface);
        g.FillPath(&fill,&path);
    }
}

void Capsule(Graphics& g,int x,int y,int w,int h) {
    GraphicsPath path;
    RoundRectPath(path,x,y,w,h,h/2);
    Panel(g,x,y+3,w,h,h/2,0x21353332);
    LinearGradientBrush ink(Rect(x,y,w+1,h),Color(0xe13a3d45),Color(0xf121222a),14.f);
    g.FillPath(&ink,&path);
    Pen rim(Color(0x40ffffff),1.f);
    g.DrawPath(&rim,&path);
}

// Menu headings have the same inset glint and rule even when an offline
// recording has no matching menu sprite.
void Chapter(Graphics& g,int x,int y,int w,int h) {
    Capsule(g,x,y,w,h);
    const int mid=y+h/2;
    Pen edge(Color(0x83ffffff),1.f);
    Point cut[]{{x+22,mid-9},{x+31,mid},{x+22,mid+9},{x+13,mid}};
    g.DrawPolygon(&edge,cut,4);
    Star(g,x+22,mid,5,0xfffff9df);
    LinearGradientBrush fade(Rect(x+26,y,48,h),Color(0xaaffffff),Color(0x00ffffff),0.f);
    g.FillRectangle(&fade,x+26,mid,47,1);
}

void Disc(Graphics& g,int cx,int cy,int r,ARGB color) {
    SolidBrush fill(color);
    g.FillEllipse(&fill,cx-r,cy-r,r*2,r*2);
}

// Keep one time coordinate system for drawing and hit testing. Only
// the trend needs dark glass; the legend shares the character sheet paper.
void PlotSurfaces(Graphics& g,const ReportLayout& layout,int cardFade) {
    const int y=layout.trendY+218;
    const int x=layout.compact ? 40 : 758, top=layout.ringY+218;
    GraphicsPath tray;
    RoundRectPath(tray,40,y,706,260,18);
    // The trend uses white lettering, so keep more contrast than on light cards.
    const int shade=255-std::max(0,cardFade)*5/4;
    LinearGradientBrush glass(Rect(40,y-1,706,262),
        cardFade<0 ? Color(0xee262c39) : Color(BYTE(shade),27,36,53),
        cardFade<0 ? Color(0xe330535d) : Color(BYTE(shade-std::min(15,255-shade)),31,57,73),24.f);
    g.FillPath(&glass,&tray);
    Pen trim(Color(0x99ffffff),1.3f);
    g.DrawPath(&trim,&tray);
    const auto state=g.Save();
    g.SetClip(&tray,CombineModeIntersect);
    Pen thread(Color(0x29d4e6e4),1.f);
    g.DrawEllipse(&thread,486,y-165,518,518);
    thread.SetDashStyle(DashStyleDot);
    g.DrawEllipse(&thread,494,y-157,502,502);
    g.Restore(state);
    Panel(g,x,top,layout.Width()-40-x,260,18,0xffffffff,cardFade);
    const int cx=868+layout.ringX,cy=371+layout.ringY;
    Disc(g,cx,cy,89,0x33283346);
    Disc(g,cx,cy,87,kNight);
    Disc(g,cx,cy,85,0xff384459);
    Pen axis(Color(0x48455360),1.f);
    axis.SetDashPattern(std::array<REAL,2>{4.f,4.f}.data(),2);
    g.DrawLine(&axis,x+24,top+54,layout.Width()-64,top+54);
}

void AlbumFrame(Graphics& g,int l,int t,int w,int h,bool companion) {
    const auto saved=g.Save();
    GraphicsPath frame;
    RoundRectPath(frame,l,t,w,h,9);
    LinearGradientBrush foil(Rect(l,t,w,h),Color(0xff9d623b),Color(0xff96c1d6),61.f);
    Color stops[]{Color(0xffb2845d),Color(0xffffe8a0),Color(0xfff7fbf0),Color(0xffbb784c),Color(0xffeac577)};
    REAL at[]{0,.28f,.51f,.77f,1};
    foil.SetInterpolationColors(stops,at,5);
    g.FillPath(&foil,&frame);
    GraphicsPath pane;
    RoundRectPath(pane,l+4,t+4,w-8,h-8,6);
    LinearGradientBrush sky(Rect(l,t,w,h),Color(companion?0xff7dc7bc:0xff76acd3),Color(0xffedf9f0),66.f);
    g.FillPath(&sky,&pane);
    Pen thread(Color(0xbaffffff),1.f);
    g.DrawPath(&thread,&pane);
    g.SetClip(&pane,CombineModeIntersect);
    g.DrawEllipse(&thread,l-14,t+10,w+18,w+18);
    Star(g,l+12,t+14,5,0xfffef6c0);
    g.Restore(saved);
}

ReportComposition Compose(const Encounter& e, const ReportLabels& labels) {
    ReportComposition composition;
    auto& slices = composition.slices;
    std::map<std::string, std::size_t> byKey;
    std::map<std::string,std::string> actors;
    std::map<std::string,std::size_t> count;
    for (const auto& row : e.details) {
        const auto [it, added] = byKey.try_emplace(Detail::SkillKey(row.skill_id, row.skill), slices.size());
        if (added) {
            slices.push_back({row.skill.empty() ? labels.other : row.skill, 0, 0, it->first});
            ++count[slices.back().name];
            actors[it->first]=row.source;
        }
        auto& item = slices[it->second];
        item.damage += row.damage;
        item.hits += row.hits;
    }
    for (auto& slice:slices) {
        const auto& actor=actors.at(slice.key);
        if (count.at(slice.name)>1 && !actor.empty()) slice.name+=" · "+actor;
    }
    std::stable_sort(slices.begin(), slices.end(), [](const auto& a, const auto& b) { return a.damage > b.damage; });
    composition.distinct = slices.size();
    if (slices.size() > 5) {
        for (std::size_t j = 5; j < slices.size(); ++j) {
            slices[4].damage += slices[j].damage;
            slices[4].hits += slices[j].hits;
        }
        slices.resize(5);
        slices.back().name = labels.other;
        slices.back().key.clear();
    }
    // Resolve links once on the worker. The aggregate slice has no individual key.
    for (auto& [key, index] : byKey) {
        const auto it = std::find_if(slices.begin(), slices.end(), [&](const auto& s) { return s.key == key; });
        index = it == slices.end() ? slices.size()-1 : static_cast<std::size_t>(it - slices.begin());
    }
    composition.detailSlices.reserve(e.details.size());
    for (const auto& row : e.details) {
        composition.detailSlices.push_back(byKey.at(Detail::SkillKey(row.skill_id, row.skill)));
    }
    return composition;
}

bool DrawSprite(Graphics& g,const ReportArt::Sprite* sprite,int x,int y,int size) {
    if (!sprite) return false;
    Bitmap bitmap(sprite->width,sprite->height,sprite->width*4,PixelFormat32bppARGB,
        reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(sprite->pixels.data())));
    const float aspect=sprite->aspect;
    const int w=std::max(1,int(size*std::min(1.f,aspect)));
    const int h=std::max(1,int(size*std::min(1.f,1/aspect)));
    return g.DrawImage(&bitmap,x+(size-w)/2,y+(size-h)/2,w,h)==Ok;
}

bool GameSprite(Graphics& g,const ReportIcons* icons,unsigned slot,int x,int y,int size) {
    return DrawSprite(g,icons ? icons->art.Get(slot) : nullptr,x,y,size);
}

// A head icon is already composed for a round slot. Do not enlarge a
// 128 x 94 thumbnail to the dimensions of a full-body character card.
void KiboStars(Graphics& g,int cx,int cy,int r,unsigned form) {
    KiboOrbit(float(cx),float(cy),float(r),form,.016f,
        [&](float x,float y,float x2,float y2,ARGB color,float width) {
            Pen ribbon(Color(color),width);
            ribbon.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            g.DrawLine(&ribbon,x,y,x2,y2);
        },
        [&](float x,float y,float d,ARGB color) {
            const int a=int(x),b=int(y),n=int(d+.5f);
            Disc(g,a,b,n*3/2,0x38000000|(color&0xffffff));
            Star(g,a,b,n+2,color);
            Star(g,a,b,n,0xffffffff);
        });
}

// Right-aligned marks: a gold shine can coexist with either a variant or a palette.
int FormBadges(Graphics& g,int right,int y,int r,const SheetRow& row) {
    const auto form=row.form;
    const int end=right;
    const auto mark=[&](int type) {
        const int x=right-r;
        Disc(g,x,y+1,r+1,0x200a2344);
        Disc(g,x,y,r,0xfffdfefe);
        LinearGradientBrush tone(Rect(x-r,y-r,2*r,2*r),Color(type==2?0xff765224:0xff9e86f3),
            Color(type==2?0xffffd54b:type==1?0xff6b9be1:0xff57ddc7),75.f);
        if (type==2) {
            g.FillEllipse(&tone,x-r+1,y-r+1,2*r-2,2*r-2);
            Star(g,x+2,y-2,r*2/3,0xffffffff);
            Star(g,x-r/3,y+r/3,r/3,0xffffffff);
        } else if (type==1) {
            g.FillEllipse(&tone,x-r*2/3,y-r*4/5,r*2/3,r*4/5);
            g.FillEllipse(&tone,x,y-r*4/5,r*2/3,r*4/5);
            g.FillEllipse(&tone,x-r*2/3,y-r/3,4*r/3,r);
            for (int s:{-1,1}) Disc(g,x+s*r/4,y+r/6,1,0xffffffff);
        } else {
            g.FillEllipse(&tone,x-r+2,y-r+2,2*r-4,2*r-4);
            Disc(g,x-r/2,y+r/2,r/3,0xfffdfefe);
            for (int j=0;j<4;++j) {
                const float a=-2.64f+j*.85f;
                Disc(g,x+int(.54f*r*std::cos(a)),y+int(.54f*r*std::sin(a)),std::max(1,r/9),0xffffffff);
            }
        }
        right-=2*r+5;
    };
    if (IsStarlit(form)) mark(4);
    if (row.alternate) mark(1);
    if (IsShiny(form)) mark(2);
    return end-right;
}

void PaintCard(Graphics& g,const ReportIcons* icons,const std::string& key,
               std::span<const std::uint8_t> portrait,bool pet,int x,int y,int size,bool framed=true,unsigned form=0,bool glints=true) {
    const auto* figure=icons ? icons->art.Picture(key) : nullptr;
    // PetBox has separate illustration, scenery and effect layers. The duo
    // uses only the transparent subject. A flat card belongs in a mask.
    const auto* actor=figure && (size>88 || (pet && !framed)) && (!pet || figure->cutout) ? figure : nullptr;
    if (!actor) {
        const auto* head=icons ? icons->Head(key) : nullptr;
        if (!head && portrait.empty()) head=figure;
        if (!head && portrait.empty()) return;
        const auto view=icons && !pet ? icons->HeroViewport(key) : std::array<int,3>{};
        const int d=std::min(size,head ? 232 : (pet || key.empty() ? 168 : 92));
        const int cx=x+size/2,cy=y+size/2,r=d/2;
        auto icon=IconBitmap(portrait,d,true,view,head);
        if (!icon) return;
        Disc(g,cx,cy+2,r+4,0x3132314a);
        Disc(g,cx,cy,r+3,0xfffefbee);
        const auto state=g.Save();
        GraphicsPath circle;
        circle.AddEllipse(cx-r,cy-r,d,d);
        LinearGradientBrush wash(Rect(cx-r,cy-r,d,d),Color(pet?0xff71bba6:0xff769bc0),Color(0xfffff7df),60.f);
        g.FillPath(&wash,&circle);
        g.SetClip(&circle,CombineModeIntersect);
        g.DrawImage(icon.get(),cx-r,cy-r,d,d);
        g.Restore(state);
        Pen border(Color(pet?0xff98bdae:0xffdfb275),1.7f);
        g.DrawPath(&border,&circle);
        if (pet && glints) KiboStars(g,cx,cy,r,form);
        return;
    }
    if (framed && !pet) {
        const auto state=g.Save();
        g.TranslateTransform(float(x)+size*.5f,float(y)+size*.5f);
        g.RotateTransform(-4.f);
        const int w=size*3/4;
        AlbumFrame(g,-w/2,size/9-size/2,w,size*8/9,false);
        g.Restore(state);
    }
    if (pet) {
        const int cx=x+size/2,cy=y+size/2;
        Disc(g,cx,cy+size*3/10,size/5,0x24a0dab3);
    }
    // PetBox's transparent foreground belongs over the subject, not
    // behind it. Reuse resident effects only, never enqueue work per frame.
    if (pet && !framed) {
        const auto* back=icons->art.LoadedPicture("backfx/"+key);
        if (back && back->cutout) DrawSprite(g,back,x,y,size);
    }
    DrawSprite(g,actor,x,y,size);
    if (pet && !framed) {
        const auto* front=icons->art.LoadedPicture("frontfx/"+key);
        if (front && front->cutout) DrawSprite(g,front,x,y,size);
    }
    if (pet && glints) KiboStars(g,x+size/2,y+size/2,size/2,form);
}

void Medallion(Graphics& g,const ReportIcons& icons,unsigned slot,int x,int y,int size) {
    Disc(g,x+size/2,y+size/2,size/2,kNight);
    Pen edge(Color(0x8affffff),1.f);
    g.DrawEllipse(&edge,x+2,y+2,size-4,size-4);
    GameSprite(g,&icons,slot,x+size/8,y+size/8,size*3/4);
}

void Dashboard(Graphics& g, const Encounter& e, const HistoryLabel& meta, const ReportLabels& labels,
               const ReportIcons& icons, bool exporting = false, const Fight* live=nullptr,
               ReportComposition* output=nullptr, bool compact=false,const GlassStyle* playerStyle=nullptr) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.Clear(Color(kPaper));
    Matrix dashboardTransform;
    g.GetTransform(&dashboardTransform);
    FontFamily family(L"Microsoft YaHei UI");
    FontFamily numberFace(L"Segoe UI");
    const auto text = [&](int x, int y, int w, int h, int size, const std::string& s, ARGB color,
                          bool bold=false, StringAlignment align=StringAlignmentNear, bool numeric=false,
                          bool wrap=false) {
        auto* face = numeric && numberFace.IsAvailable() ? &numberFace :
            family.IsAvailable() ? &family : FontFamily::GenericSansSerif();
        StringFormat format;
        format.SetAlignment(align);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        const auto value = Wide(s);
        SolidBrush brush(color);
        const int style=bold ? FontStyleBold : FontStyleRegular;
        Font font(face,float(size),style,UnitPixel);
        const RectF target{float(x),float(y),float(w),float(h)};
        if (!numeric && size>=15 && value.size()*size+12>std::size_t(w)) {
            RectF measured;
            g.MeasureString(value.c_str(),-1,&font,PointF{},&format,&measured);
            if (measured.Width>w-2) {
                float fit=(w-4)*size/measured.Width;
                if (wrap && fit<13.f) {
                    format.SetFormatFlags(0);
                    fit=14.f;
                }
                Font fitted(face,std::max(13.f,fit),style,UnitPixel);
                g.DrawString(value.c_str(),-1,&fitted,target,&format,&brush);
                return;
            }
        }
        g.DrawString(value.c_str(),-1,&font,target,&format,&brush);
    };
    const auto dot = [&](int x,int y,int r,ARGB color) {
        SolidBrush ink(color);
        g.FillEllipse(&ink,x-r,y-r,r*2,r*2);
    };
    const auto line = [&](int x,int y,int xx,int yy,ARGB color,float thick=1) {
        Pen pen(color,thick);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.DrawLine(&pen,x,y,xx,yy);
    };
    const ReportLayout layout(e,exporting,compact);
    const auto glow=[&](int x,int y,int r,ARGB color) {
        GraphicsPath path;path.AddEllipse(x-r,y-r,r*2,r*2);
        PathGradientBrush b(&path); b.SetCenterColor(Color(color));
        Color edge(color&0xffffff);int one=1;b.SetSurroundColors(&edge,&one);
        g.FillPath(&b,&path);
    };
    const auto amount=[&](std::uint64_t n){
        return e.seconds && *e.seconds>0 ? Decimal(double(n)/ *e.seconds) : "-";
    };
    const auto section = [&](int x,int y,int kind,const std::string& title) {
        constexpr unsigned sections[]{2,1,10,3,4};
        const auto slot=ReportArt::Header(sections[kind]);
        const bool night=kind==0;
        if (night && icons.art.Get(slot)) GameSprite(g,&icons,slot,x,y+1,28);
        else if (icons.art.Get(slot)) Medallion(g,icons,slot,x,y+1,28);
        else {
            line(x,y+15,x+24,y+15,night?0x99ffeaab:0x85454045);
            Star(g,x+10,y+15,night?10:7,night?kSun:kInk);
            Star(g,x+19,y+8,3,night?0xffffffff:0xffc08b47);
        }
        text(x+34,y-3,269,35,20,title,night?0xffffffff:kInk,true);
    };
    const bool gallery=Landscape(g,&icons,e.map_id,layout.Width(),layout.Height(),true,playerStyle);
    const int cardFade=playerStyle ? playerStyle->cards : gallery ? icons.art.glass.load().cards : -1;
    if (gallery) CaptionLight(g,compact?548:705,compact?192:215);
    Chapter(g,40,23,209,41);
    text(82,22,156,41,21,labels.title,0xffffffff,true,StringAlignmentCenter);
    auto location=ReportArt::Region(e.map_id);
    if (!icons.art.Get(location)) location=ReportArt::journey;
    const bool crest=icons.art.Get(location)!=nullptr;
    if (crest) Medallion(g,icons,location,264,27,34);
    if (!meta.map.empty()) {
        const int x=crest?303:267;
        text(x,17,(compact?474:682)-x,50,19,meta.map,kInk,true,StringAlignmentNear,false,true);
    }
    if (!meta.date.empty())
        text(42,compact?157:166,302,25,16,meta.date,kMuted,false,StringAlignmentNear,true);
    // Group by the recorded owner, never by name, skin or damage rank.
    auto composition=Compose(e,labels);
    struct Deployment { std::string lead,paired,card,partnerCard,owner; bool pet{}; unsigned form{}; };
    std::vector<Deployment> lineup;
    const auto lineupLimit=live ? live->lineup.size() : e.roster_cards.size();
    std::string lastOwner,lastHero;
    for (std::size_t i=0;i<lineupLimit;++i) {
        bool pet{},linked{};
        unsigned form{};
        KiboColors colors;
        std::string id,owner;
        if (live) {
            const auto& actor=live->lineup[i];
            if (!actor.config) continue;
            pet=actor.kind==SourceKind::Pet;
            owner=std::to_string(actor.player);
            linked=actor.linked;
            form=actor.form;
            colors=actor.colors;
            id=std::to_string(actor.config);
        } else {
            const auto [b,u]=e.roster_cards[i];
            const auto& build=e.builds[b];
            const auto& unit=build.units[u];
            pet=unit.companion;
            id=unit.PortraitId();
            form=unit.special.value_or(0);
            colors=unit.colors;
            linked=pet && !unit.pairedHero.empty() && unit.pairedHero==lastHero && lastOwner==build.player_id;
            owner=build.player_id;
            lastOwner=owner;
            lastHero=pet ? "" : unit.id;
        }
        const auto card=icons.CardId(pet,id,form,colors);
        form=colors.Effects(form);
        if (linked && !lineup.empty() && !lineup.back().pet &&
            lineup.back().owner==owner && lineup.back().paired.empty()) {
            lineup.back().paired=id;
            lineup.back().partnerCard=card;
            lineup.back().form=form;
        } else lineup.push_back({id,{},card,{},owner,pet,form});
    }
    if (!lineup.empty()) {
        const auto clip=g.Save();
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        const auto draw=[&](const Deployment& group,LineupPlacement bounds) {
            const auto [x,y,size]=bounds;
            glow(x+size/2,y+size/2,size*2/3,0xcfffffff);
            PaintCard(g,&icons,group.card,icons.Portrait(group.pet,group.lead),group.pet,x,y,size,true,group.form,!output);
            if (!group.paired.empty()) {
                bounds=bounds.Partner();
                const auto [px,py,d]=bounds;
                glow(px+d/2,py+d/2,d*2/3,0xd4ffffff);
                PaintCard(g,&icons,group.partnerCard,icons.Portrait(true,group.paired),true,px,py,d,false,group.form,!output);
            }
            if (IsStarlit(group.form) || IsShiny(group.form))
                composition.sparkles.push_back({bounds,group.form});
        };
        struct PartyRow { std::string_view owner; std::vector<const Deployment*> groups; };
        std::vector<PartyRow> rows;
        for (const auto& group:lineup) {
            auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.owner==group.owner;});
            if (row==rows.end()) row=rows.emplace(rows.end(),PartyRow{group.owner,{}});
            if (row->groups.size()<6) row->groups.push_back(&group);
        }
        if (rows.size()==1) {
            const int count=int(rows.front().groups.size());
            for (int i=0;i<count;++i) draw(*rows.front().groups[i],LineupPlacement::At(i,count,compact));
        } else {
            if (!e.local_player_id.empty()) std::stable_partition(rows.begin(),rows.end(),
                [&](const auto& row){return row.owner==e.local_player_id;});
            const int count=std::min(3,int(rows.size()));
            const int left=compact ? 474 : 743, width=layout.Width()-left-(compact ? 14 : 27);
            const int names=compact ? 125 : 180, pitch=(compact ? 170 : 201)/count;
            for (int r=0;r<count;++r) {
                const auto& row=rows[r];
                const int y=10+pitch*r,cy=y+(pitch-5)/2;
                const auto player=std::find_if(e.players.begin(),e.players.end(),[&](const auto& p){
                    return p.attributed && p.id==row.owner;
                });
                std::string name;
                if (player!=e.players.end()) name=player->name;
                if (name.empty()) {
                    const auto source=std::find_if(e.builds.begin(),e.builds.end(),
                        [&](const auto& b){return b.player_id==row.owner;});
                    if (source!=e.builds.end()) name=source->player;
                }
                if (name.empty()) name="#"+std::to_string(r+1);
                const bool share=player!=e.players.end() && e.damage;
                Panel(g,left,y,width,pitch-5,14,0xcaffffff);
                const auto accent=row.owner==e.local_player_id ? kTeal : kAccent;
                Disc(g,left+10,cy,3,accent);
                text(left+19,cy-(share ? 21 : 12),names-22,23,compact?15:17,name,kInk,true);
                if (share) text(left+19,cy+1,names-22,21,compact?14:16,
                    Decimal(100.*player->damage/e.damage)+"%",accent,true,StringAlignmentNear,true);
                const int n=int(row.groups.size()),step=(width-names-6)/std::max(3,n);
                const int size=std::min(pitch-14,step-9);
                for (int i=0;i<n;++i) {
                    const int cx=left+names+step*i+step/2;
                    draw(*row.groups[i],{cx-size/2,cy-size/2,size});
                }
            }
        }
        g.Restore(clip);
    }
    const std::array<std::string,4> captions{labels.damage,labels.dps,labels.hits,labels.time};
    const std::array<std::string,4> values{Group(e.damage),amount(e.damage),Group(e.hits),Decimal(e.duration)};
    text(42,compact?70:75,284,27,17,captions[0],kMuted,true);
    const int totalWidth=compact?392:348;
    const int digitSize=std::min(compact?57:65,totalWidth*10/(6*int(values[0].size())));
    text(34,compact?85:93,totalWidth,76,digitSize,values[0],kInk,true,StringAlignmentNear,true);
    for(int i=1;i<4;++i) {
        const int x=compact ? 40+(i-1)*238 : 397, y=compact ? 195 : 74+41*(i-1);
        const int w=compact?230:319;
        if (i==1) Capsule(g,x,y,w,compact?60:36);
        else Panel(g,x,y,w,compact?60:36,compact?13:7,0xd6fffefb);
        if (compact) {
            text(x+5,y+2,w-10,23,15,captions[i],i==1?kCloud:kMuted,true,StringAlignmentCenter);
            text(x+5,y+22,w-10,34,25,values[i],i==1?kLemon:kInk,true,StringAlignmentCenter,true);
        } else {
            const auto slot=ReportArt::Header(i==1 ? 3 : i==2 ? 1 : 2);
            const bool native=icons.art.Get(slot)!=nullptr;
            if (native && i==1) GameSprite(g,&icons,slot,x+13,y+6,24);
            else if (native) Medallion(g,icons,slot,x+13,y+6,24);
            else Star(g,x+23,y+18,6,i==1?kSun:kMuted);
            const int col=163, digits=w-col-15;
            text(x+43,y,129,35,16,captions[i],i==1?kCloud:kMuted,true);
            const int size=std::min(23,(digits+1)*10/(6*int(values[i].size())));
            text(x+col,y-1,digits,36,size,values[i],i==1?kLemon:kInk,true,StringAlignmentFar,true);
        }
    }
    const auto& bins=e.damage_curve;
    const auto peak=bins.empty()?0:*std::max_element(bins.begin(),bins.end());
    const auto distinct = composition.distinct;
    const auto& skills = composition.slices;
    if (layout.statusHeight) {
        const auto units=e.unique_units;
        const std::array<std::string_view,4> titles{labels.events, labels.actions, labels.coverage, labels.attributes};
        const std::array counts{e.timeline.size(),e.actions.size(),e.buff_ranges.size(),units};
        const int y=layout.StatusTop(), w=layout.StatusWidth();
        Panel(g,40,y+10,layout.Width()-80,56,15,0xf12d303a);
        constexpr unsigned links[]{2,3,4,10};
        for (int i=0;i<4;++i) {
            const int x=40+i*(w+12);
            const auto slot=ReportArt::Header(links[i]);
            if (i) line(x-6,y+22,x-6,y+54,0x4cffffff);
            const int d=compact ? 24 : 36;
            bool drawn=GameSprite(g,&icons,slot,x+14,y+38-d/2,d);
            if (!drawn && i==2 && !e.buff_ranges.empty())
                drawn=DrawSprite(g,icons.art.Buff(e.buff_ranges.front().buff_id),x+14,y+38-d/2,d);
            if (!drawn && !compact) {
                auto image=i==3 && !lineup.empty() ? PortraitBitmap(icons,lineup[0].pet,lineup[0].lead,d) :
                    i==1 && !e.details.empty()?SkillBitmap(icons,e.details[0].skill_id,d):nullptr;
                if (image) {
                    g.DrawImage(image.get(),x+14,y+38-d/2,d,d);
                    drawn=true;
                }
            }
            const int offset=drawn?(compact?d+12:d+22):compact?10:23;
            const auto count=Group(counts[i]);
            const int countWidth=std::max(54,int(count.size())*12+10);
            if (compact) {
                text(x+offset,y+15,w-offset-8,23,14,std::string(titles[i]),0xffffffff,true,StringAlignmentCenter);
                text(x+offset,y+36,w-offset-8,23,16,count,kLemon,true,StringAlignmentCenter,true);
            } else {
                text(x+offset,y+16,w-offset-countWidth-12,43,18,std::string(titles[i]),0xffffffff,true);
                text(x+w-12-countWidth,y+16,countWidth,42,22,count,kLemon,true,StringAlignmentCenter,true);
            }
        }
    }
    if(layout.charts) {
        PlotSurfaces(g,layout,cardFade);
        if (compact) g.TranslateTransform(0,float(layout.trendY));
        section(62,237,0,labels.trend);
        if(peak) {
            constexpr int left=74,right=713,bottom=434;
            const int n=static_cast<int>(bins.size());
            const auto col=[&](int i){return left+float(i)*(right-left)/n;};
            line(377,253,396,253,kSun,1.8f);
            Star(g,386,253,6,kSun);
            text(398,236,150,32,16,labels.cumulative,kCloud);
            Star(g,538,253,8,kSpectrum[0]);
            text(548,236,180,32,16,labels.peak+"  "+Group(peak),kCloud);
            line(left,bottom,right,bottom,0x99bfeafa);
            for(int i=0;i<=4;++i){
                const int x=left+i*(right-left)/4;
                if (i && i<4) line(x,bottom-141,x,bottom,0x24c6eeff);
                Star(g,x,bottom,4,0xffdcf5ff);
                text(x-38,440,76,33,16,Decimal(e.duration*i/4)+" s",kCloud,false,StringAlignmentCenter,true);
            }
            GraphicsPath curve;
            std::uint64_t running{};
            const auto py=[&](double amount){return bottom-float(140.*amount/e.damage);};
            for(int i=0;i<n;++i) {
                const float a=col(i),b=col(i+1),third=(b-a)/3;
                const auto segment=TrendSegment(bins,i,running);
                curve.AddBezier(a,py(double(running)),a+third,py(segment.first),
                                b-third,py(segment.second),b,py(double(running+bins[i])));
                running+=bins[i];
            }
            std::unique_ptr<GraphicsPath> area(curve.Clone());
            area->AddLine(right,int(py(double(running))),right,bottom);
            area->AddLine(right,bottom,left,bottom);
            area->CloseFigure();
            LinearGradientBrush glowFill(Rect(left,291,right-left,148),Color(0x5a77e6ff),Color(0x003d94eb),90.f);
            g.FillPath(&glowFill,area.get());

            // The tip of each faceted shard is the exact interval value.
            // Keep the brightest cap for the maximum, and retain empty bins.
            for(int i=0;i<n;++i) if (bins[i]) {
                const int h=std::max(2,int(std::lround(122.*bins[i]/peak)));
                const int x=int(std::lround((col(i)+col(i+1))*.5f));
                const int r=std::clamp(int((col(i+1)-col(i))*.34f),1,9);
                const int y=bottom-h,neck=y+std::min(h/2,r+1);
                const bool high=bins[i]==peak;
                const ARGB tip=high ? kSun : 0xff84fff1;
                Point crystal[]{{x,y},{x+r,neck},{x+r,bottom},{x-r,bottom},{x-r,neck}};
                LinearGradientBrush shard(Rect(x-r,y-1,r*2,h+2),Color(tip),
                    Color(high?0x45ff9447:0x3422b8fc),90.f);
                g.FillPolygon(&shard,crystal,5);
                Point facet[]{{x,y},{x+r,neck},{x+r,bottom},{x,bottom}};
                SolidBrush shadow(high?0x4eec6936:0x492576cb);
                g.FillPolygon(&shadow,facet,4);
                line(x-r,neck,x,y,0xb8ffffff,1.1f);
                line(x,y,x+r,neck,tip,1.1f);
                if(high) {
                    glow(x,y,24,0x99ffab43);
                    Star(g,x,y,10,kSun);
                    Star(g,x,y,5,0xffffffff);
                }
            }
            Pen under(Color(0x702e3b59),5.f),halo(Color(0x30ffbf58),10.f);
            LinearGradientBrush rays(Rect(left-1,290,right-left+2,150),Color(0xffffba58),Color(0xfffffbd3),0.f);
            Pen trace(&rays,2.8f);
            g.DrawPath(&halo,&curve);
            g.DrawPath(&under,&curve);
            g.DrawPath(&trace,&curve);
            const int end=int(py(double(running)));
            glow(right,end,25,0x94ffcc5e);
            Star(g,right,end,12,kSun);
            Star(g,right,end,7,0xffffffff);
        } else text(62,265,660,150,19,labels.noTiming,kCloud,false,StringAlignmentCenter);
        if (compact) {
            g.SetTransform(&dashboardTransform);
            g.TranslateTransform(float(layout.ringX),float(layout.ringY));
        }
        const int ringLeft=compact ? 40-layout.ringX : 762;
        section(ringLeft+22,237,1,labels.composition);
        Pen orbitLine(Color(0x99a7d9f8),1.f);
        g.DrawEllipse(&orbitLine,782,285,172,172);
        for (int i=0;i<48;++i) {
            const auto a=i*6.283185307/48;
            const auto tick=[&](int radius){
                return Point(868+int(std::lround(radius*std::sin(a))),371-int(std::lround(radius*std::cos(a))));
            };
            g.DrawLine(&orbitLine,tick(78),tick(i%6?80:84));
        }
        glow(930,311,16,0x66ffe99c);
        Star(g,930,311,8,kSun);
        Star(g,806,431,6,kSun);
        Pen base(Color(0x405fa1c5),10.f);
        g.DrawEllipse(&base,799,302,138,138);
        dot(868,371,60,0x9889cde6);
        dot(868,371,55,kNight);
        auto single=distinct==1 ? SkillBitmap(icons,e.details.front().skill_id,58) : nullptr;
        if (single) {
            dot(868,371,46,kNight);
            g.DrawImage(single.get(),839,342,58,58);
        } else {
            text(814,328,108,56,40,std::to_string(distinct),kLemon,true,StringAlignmentCenter,true);
            text(809,381,118,31,15,labels.skill,0xfff3f2e5,false,StringAlignmentCenter);
        }
        double start=-90;
        const int step=composition.LegendStep();
        int y=composition.LegendTop();
        for(std::size_t i=0;i<skills.size();++i,y+=step) {
            const double share=double(skills[i].damage)/e.damage;
            const double degrees=share*360;
            Pen arc(Color(kSpectrum[i]),10.f);
            if (degrees > 0) {
                const float gap=degrees>3 && distinct>1 ? 2.f : 0.f;
                g.DrawArc(&arc,799,302,138,138,float(start)+gap/2,float(degrees)-gap);
            }
            start+=degrees;
            dot(971,y+16,4,kPalette[i]);
            if(i+1<skills.size())line(985,y+step-1,1214,y+step-1,kRule);
            const auto& skill=skills[i];
            auto icon=skill.key.starts_with("#") ? SkillBitmap(icons,skill.key.substr(1),24) : nullptr;
            if (icon) {
                dot(996,y+16,14,kNight);
                g.DrawImage(icon.get(),984,y+5,23,23);
            }
            text(icon?1014:985,y,icon?122:150,32,17,skill.name,kInk,step>34);
            if(step>34) {
                const auto stats=Group(skill.damage)+"  ·  "+labels.hits+" "+Group(skill.hits);
                text(985,y+26,230,24,15,stats,kMuted);
            }
            text(1137,y,82,step,18,Decimal(share*100)+"%",kPalette[i],true,StringAlignmentFar,true);
        }
    }
    if (compact) g.SetTransform(&dashboardTransform);
    if(!layout.players && !layout.skills)return;
    int top=layout.top;
    const auto shown=[](int count,std::size_t total){
        return std::to_string(count)+(total>std::size_t(count)?" / "+std::to_string(total):"");
    };
    const auto heading=[&](int x,int w,int type,const std::string& title,const std::string& count) {

        if (gallery) Panel(g,x,top+1,w,46,12,0x9cf8fbff);
        section(x+12,top+8,type,title);
        const int badge=std::max(32,18+10*static_cast<int>(count.size()));
        Panel(g,x+w-22-badge,top+14,badge,26,13,0x17424247);
        text(x+w-22-badge,top+13,badge,27,16,count,kMuted,true,StringAlignmentCenter,true);
        Pen rule(Color(0x80526067),1.f);
        rule.SetDashPattern(std::array<REAL,2>{5.f,4.f}.data(),2);
        g.DrawLine(&rule,x+11,top+48,x+w-12,top+48);
        Star(g,x+11,top+48,4,kMuted);
        Star(g,x+w-12,top+48,4,kMuted);
    };
    const int split=compact ? 706 : layout.players&&layout.skills?480:1200;
    if(!compact && layout.players && layout.skills) g.TranslateTransform(720.f,0);
    if(layout.players)heading(40,split,2,labels.team,shown(layout.players,e.players.size()));
    for(int i=0;i<layout.players;++i) {
        const int row=(layout.teamSize-68)/layout.players;
        const int y=top+59+i*row;
        Panel(g,40,y-4,split,row-4,11,0xffffffff,cardFade);
        const auto& player=e.players[i];
        const auto name=player.name==player.id || player.name.empty()?labels.player:player.name;
        const double share=e.damage?double(player.damage)/double(e.damage):0;
        const auto c=kPalette[i%5];
        Panel(g,63,y+5,27,27,9,(c&0xffffffu)|0x1b000000u);
        text(63,y+4,27,28,15,std::to_string(i+1),c,true,StringAlignmentCenter,true);
        text(96,y,split-318,37,19,name,kInk,true);
        text(40+split-278,y,161,37,22,Group(player.damage),kInk,true,StringAlignmentFar,true);
        text(40+split-114,y,93,37,18,Decimal(share*100)+"%",c,true,StringAlignmentFar,true);
        const int track=split-52;
        line(66,y+43,66+track,y+43,kTrack,6);
        if(share>0)line(66,y+43,66+int(track*share),y+43,c,6);
        // Encounter and live snapshots already aggregate per player. Summons
        // must not suppress known hero/Kibo values or count as either one.
        const bool known=player.HasBreakdown();
        const auto other=player.OtherDamage();
        const int columns=other && row>=140 ? 4 : 3;
        const std::string fields[]{labels.hero,labels.pet,columns==4 ? labels.other+" DPS" : labels.dps,labels.dps};
        for(int k=0;k<columns;++k){
            const int cell=(split-35)/columns,x=60+k*cell;
            const auto value=k==columns-1 ? amount(player.damage) : k==2 ? amount(other) :
                known ? amount(k ? player.pet : player.hero) : "-";
            if(row>=140){
                if (k) line(x-4,y+75,x-4,y+139,kRule);
                text(x+7,y+69,cell-12,30,16,fields[k],kMuted);
                text(x+6,y+98,cell-10,42,value.size()>7?19:columns==4?22:26,value,kInk,true,StringAlignmentNear,true);
            } else {
                text(x,y+52,cell-7,31,15,fields[k]+" "+value,kMuted,false,StringAlignmentCenter);
            }
        }
        if (known && row>=154) {
            const int barY=y+(row>=230 && row<304 ? 171 : 143);
            const int heroEnd=66+int(std::lround(track*double(player.hero)/player.damage));
            const int petEnd=66+int(std::lround(track*double(player.hero+player.pet)/player.damage));
            if (heroEnd>66) line(66,barY,heroEnd,barY,kAccent,6);
            if (petEnd>heroEnd) line(heroEnd,barY,petEnd,barY,kTeal,6);
            if (other && petEnd<66+track) line(petEnd,barY,66+track,barY,0xffb67e38,6);
            const int pieces=other ? 3 : 2;
            const int cell=track/pieces;
            const int lineY=barY+6;
            std::string otherName;
            if (other) for (const auto& source:e.details) {
                if (source.player!=player.id || source.actor_kind=="hero" || source.actor_kind=="pet") continue;
                if (source.source.empty() || (!otherName.empty() && otherName!=source.source)) {
                    otherName.clear();
                    break;
                }
                otherName=source.source;
            }
            const std::string names[]{labels.heroDamage,labels.petDamage,otherName.empty()?labels.other:otherName};
            const std::uint64_t totals[]{player.hero,player.pet,other};
            const ARGB inks[]{kAccent,kTeal,0xff955616};
            for (int j=0;j<pieces;++j)
                text(63+cell*j,lineY,cell+2,25,15,names[j]+" "+Group(totals[j]),inks[j],true,
                    j==0?StringAlignmentNear:j+1==pieces?StringAlignmentFar:StringAlignmentCenter);
        }
        // A long skill list leaves more room in the paired team panel. Show
        // who contributed the damage across all skills and targets.
        if (row>=304 && player.damage) {
            std::map<std::string,ReportSlice> byUnit;
            for (const auto& d : e.details) {
                if (d.player!=player.id || d.attributed!=player.attributed) continue;
                auto& unit=byUnit[d.source_id.empty()?d.actor_kind+"/"+d.source:d.source_id];
                unit.name=d.source.empty()?labels.other:d.source;
                unit.key=d.actor_kind;
                unit.source_id=d.source_id;
                unit.damage+=d.damage;
                unit.hits+=d.hits;
            }
            std::vector<ReportSlice> units;
            for (auto& [id,unit] : byUnit) units.push_back(std::move(unit));
            std::stable_sort(units.begin(),units.end(),[](const auto& a,const auto& b){return a.damage>b.damage;});
            const auto limit=static_cast<std::size_t>((row-218)/72);
            if (units.size()>limit) {
                auto& tail=units[limit-1];
                tail.name=labels.other;
                tail.key.clear();
                tail.source_id.clear();
                for (auto n=limit;n<units.size();++n) {
                    tail.damage+=units[n].damage;
                    tail.hits+=units[n].hits;
                }
                units.resize(limit);
            }
            if (!units.empty()) {
                line(62,y+177,split+16,y+177,kRule);
                text(64,y+180,200,32,16,labels.source,kMuted,true);
                text(split-130,y+180,146,32,16,labels.damage,kMuted,true,StringAlignmentFar);
                const int stride=std::min(132,(row-218)/static_cast<int>(units.size()));
                for (std::size_t n=0;n<units.size();++n) {
                    const auto& unit=units[n];
                    const auto ink=unit.key=="pet"?kTeal:unit.key=="hero"?kAccent:kPalette[4];
                    const int yy=y+212+stride*int(n), right=split+16;
                    const auto fraction=double(unit.damage)/player.damage;
                    if (stride>85) Panel(g,59,yy+1,split-38,stride-8,16,(ink&0xffffffu)|0x09000000u);
                    const int cy=yy+std::max(0,(stride-76)/2);
                    const auto* actor=e.Unit(player.id,unit.source_id);
                    if (!DrawReceiver(g,icons,actor,70,cy-1,29,ink)) Panel(g,79,cy+6,14,14,7,ink);
                    text(105,cy,split-295,27,18,unit.name,kInk,true);
                    text(right-190,cy,178,27,19,Group(unit.damage),ink,true,StringAlignmentFar,true);
                    const std::string rate=unit.key=="pet"?labels.pet:unit.key=="hero"?labels.hero:"DPS";
                    text(74,cy+26,split-151,23,15,rate+"  "+amount(unit.damage)+"   ·   "+labels.hits+" "+Group(unit.hits),kMuted);
                    text(right-90,cy+26,78,23,15,Decimal(fraction*100)+"%",kMuted,false,StringAlignmentFar,true);
                    const int width=right-88;
                    line(76,cy+57,76+width,cy+57,kTrack,5);
                    line(76,cy+57,76+int(width*fraction),cy+57,ink,5);
                }
            }
        }

    }
    if(layout.skills) {
        top=layout.detailTop;
        g.SetTransform(&dashboardTransform);
        g.TranslateTransform(float(layout.detailX),0);
        const int x=40-layout.detailX;
        heading(x,1240-x,3,labels.breakdown,shown(layout.skills,e.details.size()));
        std::map<std::string,std::unique_ptr<Bitmap>> cache;
        const int row=(layout.detailSize-68)/layout.skills;
        for(int i=0;i<layout.skills;++i) {
            const auto& d=e.details[i];
            const int y=top+59+i*row+(row-64)/2;
            Panel(g,x,y-(row-64)/2,1240-x,row-4,10,0xffffffff,cardFade);
            const auto name=d.skill.empty()?labels.other:d.skill;
            const ARGB color=kPalette[composition.detailSlices[i]];
            auto [entry,fresh]=cache.try_emplace(d.skill_id+"@"+d.player+"@"+d.source_id);
            if (fresh) {
                entry->second=SkillBitmap(icons,d.skill_id,38);
                if (!entry->second) if (const auto* unit=e.Unit(d.player,d.source_id))
                    entry->second=PortraitBitmap(icons,unit->companion,unit->PortraitId(),38,unit->special.value_or(0),unit->colors);
            }
            const auto image=entry->second.get();
            dot(x+44,y+32,23,image ? kNight : (color&0xffffffu)|0x19000000u);
            if(image)g.DrawImage(image,x+25,y+13,38,38);
            else Panel(g,x+36,y+24,16,16,8,color);
            text(x+78,y+1,844-x,30,18,name,kInk,true);
            auto source=d.source;
            if(layout.players>1 && !d.player_name.empty() && d.player_name!=d.player)
                source=d.player_name+" / "+source;
            text(x+78,y+30,844-x,26,15,source+"  →  "+d.target,kMuted);
            text(926,y+2,134,28,15,labels.hits+"  "+Group(d.hits),kMuted,false,StringAlignmentFar);
            text(1066,y+1,151,30,21,Group(d.damage),color,true,StringAlignmentFar,true);
            line(981,y+43,1210,y+43,kRule,5);
            if(e.damage && d.damage)line(981,y+43,981+int(229.*d.damage/e.damage),y+43,color,5);

        }
    }
    g.SetTransform(&dashboardTransform);
    if (layout.buffRows) {
        const int y=layout.BuffTop(), w=layout.Width()-80;
        const int x0=layout.BuffLeft(), x1=layout.BuffRight();
        Panel(g,40,y,w,layout.Height()-y-18,24,0xffffffff,cardFade);
        section(62,y+13,4,labels.buffs);
        text(x0-175,y+14,108,30,15,shown(layout.buffRows,e.buff_ranges.size()),kMuted,false,StringAlignmentFar,true);
        for (int j=0;j<=4;++j) {
            const int x=x0+(x1-x0)*j/4;
            text(x-40,y+20,80,28,14,Decimal(e.duration*j/4)+" s",kMuted,false,StringAlignmentCenter,true);
            line(x,y+52,x,layout.Height()-34,kRule);
        }
        for (int i=0;i<layout.buffRows;++i) {
            const auto& band=e.buff_ranges[i];
            const auto named=e.buff_names.find(band.buff_id);
            const auto& name=named!=e.buff_names.end()?named->second:band.buff_id;
            const auto color=kPalette[i%5];
            const int row=y+60+44*i;
            const auto* receiver=band.group<e.buffs.size() ?
                e.Unit(e.buffs[band.group].target_player_id,band.target_id) : nullptr;
            const bool buffIcon=DrawReceiver(g,icons,receiver,55,row+4,32,color) ||
                DrawSprite(g,icons.art.Buff(band.buff_id),55,row+4,32);
            if (!buffIcon) dot(68,row+20,5,color);
            const int labelX=buffIcon?94:82;
            text(labelX,row-2,x0-labelX-10,24,17,name,kInk,true);
            auto actor=e.BuffActor(band,false);
            const auto from=e.BuffActor(band,true);
            const auto* effect=band.group<e.buffs.size() ? &e.buffs[band.group] : nullptr;
            if (!from.empty() && (from!=actor || (effect && effect->source_id!=effect->target_id)))
                actor=from+"  \u2192  "+actor;
            text(labelX,row+18,x0-labelX-10,22,14,actor,kMuted);
            const auto pos=[&](double t) { return x0+int((x1-x0)*std::clamp(t/e.duration,0.,1.)); };
            const int start=pos(band.from), end=pos(band.to);
            line(x0,row+20,x1,row+20,kTrack,7);
            if (end>start) line(start,row+20,end,row+20,color,8);
            dot(start,row+20,5,color);
            dot(end,row+20,5,color);
            if (band.start_unknown) dot(start,row+20,3,0xffffffff);
            if (band.end_unknown) dot(end,row+20,3,0xffffffff);
            text(x1+10,row,70,39,17,"\u00d7"+std::to_string(band.stacks),color,true,StringAlignmentFar,true);
        }
    }
    if (output) *output = std::move(composition);
}

struct SheetInk { ARGB ink, tint; };
constexpr SheetInk kSections[]{
    {kAccent,0xff3191c6}, {kTeal,0xff29ac9c}, {kAccent,0xff2795ae},
    {kTeal,0xff199d9b}, {kTeal,0xff31b096}, {0xff166286,0xff2bb5bb},
    {kCoral,0xffee875e}, {kAmber,0xffe5a453}, {kAccent,0xff398cbb},
    {0xff5b559f,0xff827fca}
};

void SheetEmblem(Graphics& g,const Sheet& sheet,const ReportIcons* icons) {
    const auto slot=ReportArt::Header(sheet.section);
    if (icons && icons->art.Get(slot)) {
        GameSprite(g,icons,slot,65,29,36);
        return;
    }
    // An offline replay has no Unity sprite loader. Use the actual party or
    // skill from this page instead of an unrelated account/profile symbol.
    int drawn{};
    for (const auto& row:sheet.rows) {
        const bool portrait=!row.portrait.empty() || !row.illustration.empty();
        if (icons && !row.buff.empty() && DrawSprite(g,icons->art.Buff(row.buff),59,29,36)) break;
        const auto bytes=portrait ? std::span<const std::uint8_t>(row.portrait) :
            icons && !row.skill.empty() ? icons->Skill(row.skill) : std::span<const std::uint8_t>{};
        const int size=drawn ? 26 : 34;
        auto icon=IconBitmap(bytes,size,portrait,row.viewport, !icons ? nullptr :
            portrait ? icons->Head(row.illustration) : icons->NativeSkill(row.skill));
        if (!icon) continue;
        const int x=drawn ? 79 : 59, y=drawn ? 44 : 26;
        SolidBrush frame(0xfffefbf2), base(row.companion ? 0xffcfefed : 0xffcce7fc);
        g.FillEllipse(&frame,x-3,y-3,size+6,size+6);
        g.FillEllipse(&base,x,y,size,size);
        const auto state=g.Save();
        GraphicsPath circle;
        circle.AddEllipse(x,y,size,size);
        g.SetClip(&circle);
        g.DrawImage(icon.get(),x,y,size,size);
        g.Restore(state);
        if (++drawn==2 || !sheet.UnitSheet()) break;
    }
}

void SheetTrack(Graphics& g, const Sheet& sheet, const SheetRow& row, int y, SheetInk ink) {
    const int left=sheet.TrackLeft(), right=sheet.TrackRight();
    const auto x = [&](double fraction) {
        return left+int(std::lround((right-left)*std::clamp(fraction,0.,1.)));
    };
    const auto bar = [&](int begin,int end,int center,int h,SheetInk paint) {
        if (end<=begin) return;
        const int w=end-begin;
        LinearGradientBrush brush(Rect(begin,center-h/2,w,h),Color(paint.ink),Color(paint.tint),0.f);
        if (w<2) { g.FillRectangle(&brush,begin,center-h/2,w,h); return; }
        GraphicsPath path;
        RoundRectPath(path,begin,center-h/2,w,h,std::min(w,h)/2);
        g.FillPath(&brush,&path);
    };
    const auto dot = [&](int px,int radius,ARGB color) {
        SolidBrush brush(color);
        g.FillEllipse(&brush,px-radius,y-radius,2*radius,2*radius);
    };
    const auto rail = [&](int center,int h) {Panel(g,left,center-h/2,right-left,h,h/2,kTrack);};
    const auto ticks = [&] {
        for (int i=1;i<4;++i) dot(left+(right-left)*i/4,2,0xffc9d0dd);
    };
    constexpr SheetInk blue{kAccent,0xff78b0bc}, violet{kTeal,0xff81bf9d};
    if (!std::isfinite(row.first) || !std::isfinite(row.second)) return;
    const int first=x(row.first), second=x(row.second);
    switch(row.chart) {
    case SheetChart::Share:
        rail(y,10);
        bar(left,first,y,10,ink);
        break;
    case SheetChart::Split:
        rail(y,12);
        bar(left,first,y,12,blue);
        bar(first,second,y,12,violet);
        if (row.splitTotal>row.second) bar(second,x(row.splitTotal),y,12,{0xffa46b2b,0xffe5b76a});
        break;
    case SheetChart::Moment:
        rail(y,4);
        ticks();
        if (row.first < 0) break;
        bar(left,first,y,4,ink);
        dot(first,12,(ink.ink&0xffffffu)|0x20000000u);
        dot(first,7,ink.ink);
        dot(first,3,0xffffffff);
        break;
    case SheetChart::Interval:
        rail(y,6);
        ticks();
        bar(first,second,y,8,ink);
        dot(first,6,ink.ink);
        dot(second,6,ink.ink);
        if (row.start_unknown) dot(first,3,0xffffffff);
        if (row.end_unknown) dot(second,3,0xffffffff);
        break;
    case SheetChart::Compare:
        rail(y-14,9);
        rail(y+14,9);
        bar(left,first,y-14,9,{kAccent,0xff49b8c5});
        bar(left,second,y+14,9,{kAmber,0xffefba6a});
        break;
    }
}

// Use battle_info sprites for attributes and the actual element artwork for bonuses.
void StatGlyph(Graphics& g,int x,int y,unsigned id,bool pet,const ReportIcons* icons) {
    if (icons && id>=51 && id<=60) {
        if (auto icon=IconBitmap(icons->Element(pet,id-51),20,false,{},icons->NativeElement(pet,id-51))) {
            g.DrawImage(icon.get(),x,y,20,20);
            return;
        }
    }
    const auto slot=ReportArt::Stat(id);
    if (icons && icons->art.Get(slot)) {
        SolidBrush ink(kNight);
        g.FillEllipse(&ink,x-1,y-1,22,22);
        GameSprite(g,icons,slot,x+1,y+1,18);
    } else {
        Star(g,x+10,y+10,6,pet ? kTeal : kAccent);
    }
}

// Use the full illustration here, not the cropped avatar from the heading.
// A native card may be tall, wide, or already include its own Kibo backdrop.
void UnitArtwork(Graphics& g,const ReportIcons* icons,const SheetRow& row,const std::string& scene,
                 int x,int y,int w,int h,bool animated) {
    const auto* figure=icons ? icons->art.Picture(row.illustration) : nullptr;
    const auto* head=icons ? icons->art.Head(row.illustration) : nullptr;
    const auto* bg=icons ? icons->art.CardBack(scene,row.illustration,row.companion) : nullptr;
    auto stream=IconStream(!figure && !head ? std::span<const std::uint8_t>(row.portrait) :
                           std::span<const std::uint8_t>{});
    const auto saved=g.Save();
    GraphicsPath window;
    RoundRectPath(window,x,y,w,h,22);
    g.SetClip(&window,CombineModeIntersect);
    LinearGradientBrush paper(Rect(x,y,w,h),Color(row.companion ? 0xfface0d8 : 0xffa0cceb),
        Color(IsShiny(row.form) ? 0xffffedb3 : 0xfffdf6e6),75.f);
    g.FillPath(&paper,&window);
    const int cx=x+w/2,cy=y+h/2;
    const auto compose=[&](Bitmap& bitmap,float aspect,int width,int height,bool cover) {
        const float scale=cover ? std::max(width/aspect,float(height)) : std::min(width/aspect,float(height));
        const int dw=int(scale*aspect+.5f),dh=int(scale+.5f);
        g.DrawImage(&bitmap,Rect(cx-dw/2,cy-dh/2,dw,dh),0,0,bitmap.GetWidth(),bitmap.GetHeight(),UnitPixel);
    };
    const auto draw=[&](const ReportArt::Sprite& sprite,bool background) {
        Bitmap bitmap(sprite.width,sprite.height,sprite.width*4,PixelFormat32bppARGB,
            reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(sprite.pixels.data())));
        compose(bitmap,sprite.aspect,background ? w : w-8,background ? h : h-10,background);
    };
    if (!bg && icons) bg=icons->art.Get(ReportArt::panorama);
    if (bg) draw(*bg,true);
    else if (icons && !icons->Sky().empty()) {
        Bitmap sky(ReportIcons::skyWidth,ReportIcons::skyHeight,ReportIcons::skyWidth*4,PixelFormat32bppPARGB,
                   reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(icons->Sky().data())));
        compose(sky,float(ReportIcons::skyWidth)/ReportIcons::skyHeight,w,h,true);
    }
    LinearGradientBrush fade(Rect(x,y,w,h),Color(0x00ffffff),Color(IsShiny(row.form)?0xffffefb8:0xe8f5fbfc),90.f);
    g.FillPath(&fade,&window);
    // PetBox's scenery and effect sprites are transparent layers, not a
    // material lookup for the subject. Only request them on detail cards.
    const auto overlay=[&](std::string_view layer) {
        if (!row.companion || !icons || !figure) return;
        const auto key=std::string(layer)+row.illustration;
        const auto* sprite=layer=="backfx/" ? icons->art.LoadedPicture(key) : icons->art.Picture(key);
        if (sprite && sprite->cutout) draw(*sprite,false);
    };
    overlay("fg/");
    overlay("backfx/");
    Pen orbit(Color(0x90ffffff),1.5f);
    orbit.SetDashStyle(DashStyleDot);
    g.DrawEllipse(&orbit,cx-w/2+7,cy-w/2+7,w-14,w-14);
    if (figure && (!row.companion || figure->cutout)) draw(*figure,false);
    else if (head || figure) {
        const int d=std::min({w-32,h-32,232});
        PaintCard(g,icons,row.illustration,{},row.companion,cx-d/2,cy-d/2,d,false,row.form,false);
    } else if (stream) {
        Bitmap original(stream.get());
        if (original.GetLastStatus()==Ok)
            compose(original,float(original.GetWidth())/original.GetHeight(),w-10,h-10,false);
    }
    overlay("frontfx/");
    g.Restore(saved);
    if (IsStarlit(row.form)) {
        LinearGradientBrush rainbow(Rect(x,y,w,h),Color(0xffffe599),Color(0xffee93fb),38.f);
        Color shades[]{Color(0xffffe599),Color(0xffb4ffdb),Color(0xff8cddff),Color(0xffc4adff),
                       Color(0xffffb0ef),Color(0xffffed92),Color(0xff9df7f6),Color(0xffee93fb)};
        REAL stops[]{0.f,.14f,.3f,.44f,.58f,.72f,.86f,1.f};
        rainbow.SetInterpolationColors(shades,stops,8);
        Pen foil(&rainbow,5.f);
        g.DrawPath(&foil,&window);
        Pen spark(Color(0xeaffffff),1.f);
        spark.SetDashStyle(DashStyleDot);
        g.DrawPath(&spark,&window);
    } else {
        Pen line(Color(row.companion ? 0xffe7bf70 : 0xeeffffff),2.f);
        g.DrawPath(&line,&window);
    }
    if (row.companion) FormBadges(g,x+w-12,y+27,16,row);
    else Star(g,x+w-19,y+22,10,kSun);
    if (!animated) KiboStars(g,cx,cy,std::min(w,h)/2-10,row.form);
}

void DrawBuildRow(Graphics& g, const Sheet& sheet, std::size_t i, const auto& text,const ReportIcons* icons,bool animated,int cardFade) {
    const auto& row = sheet.rows[i];
    const int y = sheet.RowTop(i), width = sheet.Width(), height = sheet.RowHeight(i) - 8;
    const SheetInk accent = row.companion ? SheetInk{kTeal,0xff59ac9c} : SheetInk{kAccent,0xff729fbe};
    const ARGB tint = row.companion ? 0xffd1eee0 : 0xffdbe9ed;
    if (const int h=sheet.PartyHeight(i)) {
        const int top=y-h;
        const ARGB ink=kInk;
        Panel(g,16,top+3,width-32,h-10,13,0x1c474543);
        Star(g,33,top+h/2,6,row.partySelf ? kTeal : kAccent);
        const int nameWidth=sheet.compact ? width-330 : width-620;
        text(49,top+(sheet.compact?8:10),nameWidth,36,22,row.partyTitle,ink,true);
        text(sheet.compact?49:width-549,top+(sheet.compact?41:12),288,32,17,row.partyCounts,ink);
        text(width-289,top+(sheet.compact?21:10),248,36,21,row.partyScore,ink,true,StringAlignmentFar,true);
    }
    if (sheet.section==10) {
        const int start=sheet.RosterStart(i);
        if (start>16) {
            Pen link(Color(0x887f8176),2.f);
            const int knot=start-17;
            g.DrawLine(&link,knot,y-7,knot,y+41);
            g.DrawLine(&link,knot,y+41,start-1,y+41);
            Star(g,knot,y+41,6,kAmber);
        }
        const int right=sheet.RowRight(i);
        const bool duo=sheet.Duo(i) || sheet.Duo(i+1);
        if (sheet.Duo(i+1)) {
            const auto& pet=sheet.rows[i+1];
            PaintCard(g,icons,row.illustration,row.portrait,false,right+76,y+1,166);
            PaintCard(g,icons,pet.illustration,pet.portrait,true,right+10,y+54,119,false,pet.form,!animated);
        }
        Panel(g,start,y+2,right-start,height,12,0xffffffff,cardFade);
        const int artWidth=sheet.RosterArtWidth(i);
        if (!duo) {
            const int size=78;
            PaintCard(g,icons,row.illustration,row.portrait,row.companion,
                      start+(artWidth-size)/2,y+5,size,true,row.form,!animated);
        } else Star(g,start+19,y+24,6,accent.ink);
        SolidBrush backing(kNight);
        const auto [left,end]=sheet.RosterTrack(i);
        const int middle=(duo?260:sheet.compact?303:456)+sheet.extraWidth/4;
        const int marks=FormBadges(g,middle-12,y+24,12,row);
        text(left,y+6,middle-left-marks-8,35,21,row.title,kInk,true);
        const auto role=row.badge+(row.level.empty()?"":"  ·  "+row.level);
        text(left,y+40,middle-left,27,15,role,accent.ink,true);
        text(middle,y+7,end-middle-114,32,sheet.compact?14:16,row.partner.empty()?row.subtitle:row.partner,kInk,true);
        text(middle,y+40,end-middle-118,26,sheet.compact?14:15,row.note,kMuted);
        text(end-124,y+7,124,34,22,row.value,kInk,true,StringAlignmentFar,true);
        text(end-124,y+39,124,27,16,row.secondary,accent.ink,true,StringAlignmentFar,true);
        if (row.first>0) {
            const int span=std::max(3,int((end-left)*row.first));
            Panel(g,left,y+74,end-left,3,1,kTrack);
            Panel(g,left,y+74,span,3,1,accent.tint);
        }
        if (sheet.collapsible) {
            const int cx=right-35,cy=y+40;
            const int dy=sheet.expanded==sheet.offset+i ? -4 : 4;
            g.FillEllipse(&backing,cx-15,cy-15,30,30);
            Pen pen(Color(0xfff8f8ed),2.f);
            g.DrawLine(&pen,cx-6,cy-dy/2,cx,cy+dy);
            g.DrawLine(&pen,cx,cy+dy,cx+6,cy-dy/2);
        }
        if (row.readouts.empty()) return;
    } else {
        Panel(g,16,y+2,width-32,height,23,0xffffffff,cardFade);
        const auto state = g.Save();
        GraphicsPath card;
        RoundRectPath(card,16,y+2,width-32,height,23);
        g.SetClip(&card,CombineModeIntersect);
        LinearGradientBrush wash(Rect(16,y+2,width-32,sheet.MetricTop()),
            Color(row.companion ? 0x5291d6bb : 0x52aacadc), Color(0x00ffffff),90.f);
        g.FillRectangle(&wash,16,y+2,width-32,sheet.MetricTop());

        constexpr int avatar = 76;
        GraphicsPath frame;
        RoundRectPath(frame,40,y+16,avatar,avatar,21);
        SolidBrush backing(tint);
        g.FillPath(&backing,&frame);
        if (auto portrait = IconBitmap(row.portrait,avatar,true,row.viewport,icons ? icons->Head(row.illustration) : nullptr)) {
            g.SetClip(&frame,CombineModeIntersect);
            g.DrawImage(portrait.get(),40,y+16,avatar,avatar);
        } else {
            text(40,y+15,avatar,avatar,17,row.badge,accent.ink,true,StringAlignmentCenter);
        }
        g.Restore(state);
        Pen outline(Color(0x15112944),1.f);
        g.DrawPath(&outline,&frame);

        const int left=135, right=width-40, titleRight=sheet.compact ? right-174 : sheet.TrackLeft()-24;
        const int marks=FormBadges(g,titleRight-4,y+28,14,row);
        text(left,y+9,titleRight-left-marks,39,26,row.title,kInk,true);
        int playerX=left;
        if (!row.badge.empty()) {
            const int badgeWidth=std::clamp(21+int(Wide(row.badge).size()-1)*14,62,124);
            Panel(g,left,y+48,badgeWidth,26,13,tint);
            text(left,y+47,badgeWidth,27,15,row.badge,accent.ink,true,StringAlignmentCenter);
            playerX+=badgeWidth+10;
        }
        text(playerX,y+46,titleRight-playerX,29,17,row.subtitle,kMuted);
        const int valueX=sheet.compact ? titleRight+10 : sheet.TrackRight()+18;
        text(valueX,y+11,right-valueX,36,24,row.value,kInk,true,StringAlignmentFar,true);
        text(valueX,y+46,right-valueX,29,17,row.secondary,accent.ink,true,StringAlignmentFar);
        text(sheet.TrackLeft(),y+(sheet.compact?75:15),sheet.TrackRight()-sheet.TrackLeft(),28,
             16,row.note,kMuted);
        if (row.chart==SheetChart::Moment || sheet.section==10) SheetTrack(g,sheet,row,y+sheet.TrackY(),accent);

    }
    if (const auto count=sheet.BesideCard(i)) {
        const auto box=sheet.Artwork(i,count);
        if (box.h>=68) UnitArtwork(g,icons,row,sheet.scene,box.x,y+box.y,box.w,box.h,animated);
        if (box.strip && icons) {
            const int pitch=box.w/int(row.variants.size()),top=y+box.y+box.h+6;
            const int size=std::min(pitch-8,box.strip-35);
            int x=box.x;
            for (const auto& [id,label]:row.variants) {
                const bool selected=id==row.illustration;
                Panel(g,x+2,top,pitch-4,box.strip-7,12,selected?0xffdaeeef:0xffedf2f1);
                const auto* sprite=icons->art.LoadedPicture(id);
                if (sprite && sprite->cutout) DrawSprite(g,sprite,x+(pitch-size)/2,top+2,size);
                else PaintCard(g,icons,id,{},true,x+(pitch-size)/2,top+2,size);
                text(x+2,top+size+2,pitch-4,23,14,label,selected?kAccent:kMuted,true,StringAlignmentCenter);
                if (selected) Panel(g,x+pitch/4,top+box.strip-10,pitch/2,3,1,0xff419bb2);
                x+=pitch;
            }
        }
    }
    for (const auto& [start,label] : row.groups) {
        if (start>=row.readouts.size()) break;
        const int top=y+int(sheet.ReadoutPos(i,start).second)-48-Sheet::groupHeight;
        const int span=start<sheet.BesideCard(i)?2*sheet.ReadoutPitch():width-72;
        const int end=std::min(77+18*int(Wide(label).size()),30+span);
        Pen divide(Color(0x72525d67),1.f);
        divide.SetDashPattern(std::array<REAL,2>{5.f,4.f}.data(),2);
        g.DrawLine(&divide,end,top+17,30+span,top+17);
        Star(g,50,top+16,6,kInk);
        Star(g,30+span,top+17,4,kMuted);
        text(63,top,span-28,32,17,label,kInk,true);
    }
    const int cellWidth=sheet.ReadoutPitch()-8;
    for (std::size_t j=0;j<row.readouts.size();++j) {
        const auto& field=row.readouts[j];
        const auto [gx,gy]=sheet.ReadoutPos(i,j);
        const int x=int(gx)-10, top=y+int(gy)-48;
        const bool gauge=field.fraction>=0.;
        const ARGB color=j==0 ? kTeal : kAccent;
        if (gauge) Panel(g,x,top,cellWidth,56,10,j==0 ? 0x4088bb7e : 0x406da7c2);
        else {
            LinearGradientBrush band(Rect(x,top,cellWidth,56),Color(row.companion?0x2869ac9d:0x246a95b6),
                                     Color(0x05ffffff),0.f);
            g.FillRectangle(&band,x,top,cellWidth,56);
            Pen rule(Color(row.companion?0x5172ac97:0x5280a7bc),1.f);
            g.DrawLine(&rule,x,top+55,x+cellWidth-8,top+55);
        }
        int inset=11;
        if (field.attribute) {
            StatGlyph(g,x+9,top+3,field.attribute,row.companion,icons);
            inset=34;
        } else if (icons && !field.buff.empty()) {
            if (const auto* effect=icons->art.Buff(field.buff)) {
                Panel(g,x+7,top+9,38,38,9,kNight);
                DrawSprite(g,effect,x+9,top+11,34);
                inset=52;
            }
        } else if (icons && (!field.skill.empty() || !field.essence.empty())) {
            if (auto icon=field.essence.empty() ? SkillBitmap(*icons,field.skill,34) : IconBitmap(icons->Essence(field.essence),34,false,{},icons->NativeEssence(field.essence))) {
                Panel(g,x+7,top+9,38,38,9,kNight);
                g.DrawImage(icon.get(),x+9,top+11,34,34);
                inset=52;
            }
        }
        text(x+inset,top+2,cellWidth-inset-10,22,15,field.label,gauge ? color : kMuted);
        const bool numeric=field.value.find_first_not_of("0123456789., +-%/")==std::string::npos;
        const int valueInset=inset;
        text(x+valueInset,top+(gauge?18:21),cellWidth-valueInset-10,31,
            valueInset==52 ? 17 : 20,field.value,kInk,true,StringAlignmentNear,numeric);
        if (gauge) {
            const int length=int((cellWidth-20)*std::clamp(field.fraction,0.,1.));
            Panel(g,x+10,top+47,cellWidth-20,3,1,kTrack);
            if (length>1) Panel(g,x+10,top+47,length,3,1,color);
        }
    }
}

ARGB DeltaInk(const std::string& change) {
    return change.starts_with("+") ? kTeal : change.starts_with("−") ? kCoral : kInk;
}

void DrawDuel(Graphics& g,const Sheet& sheet,const auto& text) {
    const auto& duel=*sheet.duel;
    const int width=sheet.Width(),half=width/2;
    const int summary=sheet.compact?505:642;
    text(summary,18,196,25,15,duel.dpsLabel,kMuted,true);
    text(summary-2,38,width-summary-16,42,29,duel.dpsDelta,DeltaInk(duel.dpsDelta),true,StringAlignmentNear,true);
    constexpr ARGB dark[]{kAccent,kAmber},light[]{0xff6ee7e9,kSun};
    for (int j=0;j<2;++j) {
        const auto& side=duel.sides[j];
        const int x=j?half+6:16,w=half-22;
        Panel(g,x,114,w,120,17);
        Panel(g,x+15,128,102,27,13,dark[j]);
        text(x+17,127,98,28,14,side.label,0xffffffff,true,StringAlignmentCenter);
        text(x+125,126,w-140,31,17,side.map,kInk,true,StringAlignmentFar);
        text(x+15,155,w/2-3,45,sheet.compact?26:30,side.score,dark[j],true,StringAlignmentNear,true);
        text(x+w/2,159,w/2-15,35,19,side.dps+" DPS",kInk,true,StringAlignmentFar,true);
        text(x+16,196,w-125,28,15,side.date,kMuted,false,StringAlignmentNear,true);
        text(x+w-116,196,101,28,16,side.duration,kMuted,true,StringAlignmentFar,true);
    }
    if (!duel.peak) return;
    const int x0=DuelPanel::left,x1=width-DuelPanel::right,top=DuelPanel::top,bottom=DuelPanel::baseline;
    Panel(g,16,245,width-32,192,18,0xff29394a);
    text(33,248,200,32,17,duel.chartLabel,kCloud,true);
    for (int j=0;j<2;++j) {
        const int x=width-286+130*j;
        Disc(g,x,264,4,light[j]);
        text(x+10,249,113,30,14,duel.sides[j].label,kCloud,true);
    }
    Pen grid(Color(0x35bfe8fa),1.f);
    for (int n=0;n<=2;++n) {
        const int y=bottom-(bottom-top)*n/2;
        g.DrawLine(&grid,x0,y,x1,y);
        text(18,y-12,x0-24,24,14,Group(n==2 ? duel.peak : n ? duel.peak/2 : 0),kCloud,false,StringAlignmentFar,true);
    }
    for (int n=0;n<=4;++n) {
        const int x=x0+(x1-x0)*n/4;
        const double at=duel.begin+(duel.end-duel.begin)*n/4;
        g.DrawLine(&grid,x,top,x,bottom);
        text(x-42,bottom+2,84,26,14,Decimal(at==0?0:at)+" s",kCloud,false,StringAlignmentCenter,true);
    }
    if (duel.begin<0 && duel.end>0) {
        const int x=x0+int((x1-x0)*(-duel.begin)/(duel.end-duel.begin));
        Pen anchor(Color(0xb0ffffff),1.5f);
        anchor.SetDashStyle(DashStyleDash);
        g.DrawLine(&anchor,x,top,x,bottom);
        Star(g,x,top,5,0xffffffff);
    }
    for (int j:{1,0}) {
        const auto& series=duel.sides[j].cumulative;
        const float stride=float(x1-x0)/(series.size()-1);
        GraphicsPath path;
        for (std::size_t n=1;n<series.size();++n)
            path.AddLine(x0+(n-1)*stride,duel.CurveY(series[n-1]),x0+n*stride,duel.CurveY(series[n]));
        Pen line(Color(light[j]),j?3.8f:2.8f);
        line.SetLineJoin(LineJoinRound);
        if (j) line.SetDashStyle(DashStyleDash);
        g.DrawPath(&line,&path);
        path.AddLine(x1,bottom,x0,bottom);
        path.CloseFigure();
        LinearGradientBrush area(Rect(x0,top,x1-x0,bottom-top),
            Color(0x48000000|(light[j]&0xffffff)),Color(light[j]&0xffffff),90.f);
        g.FillPath(&area,&path);
        const int y=int(duel.CurveY(series.back()));
        Disc(g,x1,y,5,light[j]);
        Disc(g,x1,y,2,0xffffffff);
    }
}

void DrawDuelRow(Graphics& g,const Sheet& sheet,std::size_t i,const auto& text,const ReportIcons* icons) {
    const auto& row=sheet.rows[i];
    const int w=sheet.Width(),y=sheet.RowTop(i),left=sheet.TrackLeft(),right=sheet.TrackRight();
    Panel(g,16,y+2,w-32,94,16);
    const auto* head=icons ? icons->Head(row.illustration) : nullptr;
    auto face=IconBitmap(row.portrait,48,true,row.viewport,head);
    if (face) {
        GraphicsPath mask;
        mask.AddEllipse(32,y+25,48,48);
        Disc(g,56,y+49,26,0xffdfeced);
        const auto state=g.Save();
        g.SetClip(&mask,CombineModeIntersect);
        g.DrawImage(face.get(),32,y+25,48,48);
        g.Restore(state);
    } else {
        Disc(g,56,y+49,19,kNight);
        text(39,y+33,34,30,17,Group(sheet.offset+i+1),kCloud,true,StringAlignmentCenter,true);
    }
    text(88,y+24,left-108,46,18,row.title,kInk,true);
    Disc(g,left-10,y+37,4,kAccent);
    Disc(g,left-10,y+65,4,kAmber);
    SheetTrack(g,sheet,row,y+sheet.TrackY(),{kAccent,kTeal});
    const int cell=sheet.compact?103:143,dx=right+cell+17;
    text(right+4,y+21,cell,30,17,row.value,kAccent,true,StringAlignmentFar,true);
    text(right+4,y+50,cell,30,17,row.subtitle,kAmber,true,StringAlignmentFar,true);
    Pen rule(Color(kRule),1.f);
    g.DrawLine(&rule,dx,y+18,dx,y+80);
    text(dx+10,y+20,68,29,14,sheet.duel->damageLabel,kMuted,true);
    text(dx+10,y+50,68,29,14,sheet.duel->dpsLabel,kMuted,true);
    text(dx+73,y+20,w-dx-104,29,17,row.secondary,DeltaInk(row.secondary),true,StringAlignmentFar,true);
    text(dx+73,y+50,w-dx-104,29,17,row.note,DeltaInk(row.note),true,StringAlignmentFar,true);
}

void DrawSheet(Graphics& g,const Sheet& sheet,const ReportIcons* icons,bool animated,const GlassStyle* playerStyle) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    const int width=sheet.Width();
    const auto palette=kSections[sheet.section%std::size(kSections)];
    const bool compact=sheet.compact;
    FontFamily body(L"Microsoft YaHei UI"), numbers(L"Segoe UI");
    const auto text = [&](int x,int y,int w,int h,int size,const std::string& s,ARGB color,
                          bool bold=false,StringAlignment align=StringAlignmentNear,bool numeric=false) {
        if (s.empty()) return;
        const auto* family=numeric && numbers.IsAvailable() ? &numbers :
            body.IsAvailable() ? &body : FontFamily::GenericSansSerif();
        StringFormat format;
        format.SetAlignment(align);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        const auto str=Wide(s);
        const auto style=bold ? FontStyleBold : FontStyleRegular;
        const auto pixels=[&] {
            // Skill damage and hit counts share one cell, also in narrow layouts.
            if ((!numeric && !bold) || s.size()<8) return float(size);
            Font sample(family,float(size),style,UnitPixel);
            RectF box;
            g.MeasureString(str.c_str(),-1,&sample,PointF{},&format,&box);
            return box.Width>w ? std::max(14.f,float(size)*(w-2)/box.Width) : float(size);
        };
        Font font(family,pixels(),style,UnitPixel);
        SolidBrush brush(color);
        g.DrawString(str.c_str(),-1,&font,RectF(float(x),float(y),float(w),float(h)),&format,&brush);
    };
    const bool gallery=Landscape(g,icons,sheet.scene,width,sheet.Height(),false,playerStyle);
    const int cardFade=playerStyle ? playerStyle->cards : gallery ? icons->art.glass.load().cards : -1;
    if (gallery) CaptionLight(g,std::min(width,compact?730:972),sheet.Top());
    const int titleWidth=compact?246:306;
    Chapter(g,17,21,titleWidth,52);
    SheetEmblem(g,sheet,icons);
    text(81,20,titleWidth-56,52,22,sheet.title,0xffffffff,true,StringAlignmentCenter);
    const int metricX=titleWidth+52;
    const int metricWidth=compact?184:253;
    text(metricX,18,metricWidth,25,15,sheet.metricLabel,kMuted,true);
    text(metricX-2,38,metricWidth,42,29,sheet.metric,sheet.duel ? DeltaInk(sheet.metric) : kInk,true,StringAlignmentNear,true);
    if (sheet.duel) DrawDuel(g,sheet,text);
    text(25,77,compact?420:645,29,compact?14:16,sheet.context,kMuted);
    if (sheet.total>sheet.rows.size()) {
        const auto page=Group(sheet.offset+1)+"\u2013"+Group(sheet.offset+sheet.rows.size())+" / "+Group(sheet.total);
        const int start=compact?446:673;
        text(start,77,204,29,15,page,kMuted,true,StringAlignmentNear,true);
    }
    for (std::size_t i=0;i<sheet.rows.size();++i) {
        // The lead paints both portraits across the two rows. A strip may
        // start below its text but still intersect the pair (or the link).
        const int visibleTop=sheet.RowTop(i)-sheet.PartyHeight(i)-(sheet.rows[i].linked ? 8 : 0);
        const int bottom=sheet.Duo(i+1) ? sheet.RowTop(i+1)+sheet.RowHeight(i+1) :
            sheet.RowTop(i)+sheet.RowHeight(i);
        if (!g.IsVisible(0,visibleTop,width,bottom-visibleTop)) continue;
        if (sheet.duel) {
            DrawDuelRow(g,sheet,i,text,icons);
            continue;
        }
        if (sheet.UnitSheet()) {
            DrawBuildRow(g,sheet,i,text,icons,animated,cardFade);
            continue;
        }
        const auto& row=sheet.rows[i];
        const auto ordinal=sheet.offset+i+1;
        const int y=sheet.Top()+static_cast<int>(i)*sheet.RowHeight();
        const int valueX=compact?508:width-250;
        const auto code=Group(ordinal);
        const bool event=sheet.Chronology();
        const int node=compact ? 103 : 125;
        const int middle=y+sheet.RowHeight()/2;
        const int badge=compact?39:44, by=event ? middle-badge/2 : y+(compact?15:21);
        const int bx=event ? node+28 : compact?27:31;
        if (event) {
            Pen rail(Color(0x8c70716b),2);
            g.DrawLine(&rail,node,i ? y : middle,node,i+1==sheet.rows.size()?middle:y+sheet.RowHeight());
            SolidBrush seed(palette.ink);
            g.FillEllipse(&seed,node-6,middle-6,12,12);
            Star(g,node,middle,5,0xfffff9dc);
            text(4,middle-16,node-17,32,compact?14:16,row.secondary,kMuted,true,StringAlignmentFar,true);
            Panel(g,node+16,y+3,width-node-32,sheet.RowHeight()-6,13,0xffffffff,cardFade);
        } else Panel(g,16,y+2,width-32,sheet.RowHeight()-8,16,0xffffffff,cardFade);
        const bool target=sheet.section==5 && (!row.portrait.empty() || (icons && icons->Head(row.illustration)));
        const auto* effect=icons && !target && !row.buff.empty() ? icons->art.Buff(row.buff) : nullptr;
        auto art=icons && !effect && !row.skill.empty() ? SkillBitmap(*icons,row.skill,badge-4) : nullptr;
        if (!effect && !art && (!row.portrait.empty() || !row.illustration.empty())) art=IconBitmap(row.portrait,badge-4,true,row.viewport,
            icons ? icons->Head(row.illustration) : nullptr);
        const bool symbol=icons && icons->art.Get(ReportArt::Header(sheet.section));
        const bool marked=art || effect || symbol || sheet.section==0;
        const int left=marked ? (compact?74:87) : bx;
        if (art || effect) Disc(g,bx+badge/2,by+badge/2,badge/2,kNight);
        if (effect) DrawSprite(g,effect,bx+2,by+2,badge-4);
        else if (art) {
            const auto state=g.Save();
            GraphicsPath circle;
            circle.AddEllipse(bx+2,by+2,badge-4,badge-4);
            g.SetClip(&circle,CombineModeIntersect);
            g.DrawImage(art.get(),bx+2,by+2,badge-4,badge-4);
            g.Restore(state);
        }
        else if (symbol)
            Medallion(g,*icons,ReportArt::Header(sheet.section),bx,by,badge);
        if (event) {
            const int titleX=marked ? bx+badge+13 : bx;
            text(titleX,middle-31,valueX-titleX-4,31,compact?18:20,row.title,kInk,true);
            text(titleX,middle,valueX-titleX+16,28,compact?14:16,row.subtitle,kMuted);
            text(valueX,middle-32,width-valueX-34,34,23,row.value,palette.ink,true,StringAlignmentFar,true);
            text(valueX+16,middle+3,width-valueX-50,24,15,row.note,kMuted,false,StringAlignmentFar);
            continue;
        }
        if (sheet.section==0) {
            // Ranking: keep the ordinal and the player's actual formation together.
            Panel(g,bx-5,by+badge-13,26,20,8,ordinal==1?0xffb77519:0xff19487a);
            text(bx-5,by+badge-14,26,21,13,code,0xffffffff,true,StringAlignmentCenter,true);
            int px=compact?valueX-36:sheet.TrackLeft()-47;
            for (auto it=row.party.rbegin();icons && it!=row.party.rend();++it) {
                auto face=PortraitBitmap(*icons,it->pet,it->id,32,it->form,it->colors);
                if (!face) continue;
                SolidBrush frame(it->pet?0xffdbf4ec:0xffe1efff);
                g.FillEllipse(&frame,px,y+10,34,34);
                const auto state=g.Save();
                GraphicsPath circle;
                circle.AddEllipse(px+1,y+11,32,32);
                g.SetClip(&circle,CombineModeIntersect);
                g.DrawImage(face.get(),px+1,y+11,32,32);
                g.Restore(state);
                px-=30;
            }
        }
        const int nameWidth=(compact?valueX:sheet.TrackLeft())-left-18;
        text(left,y+(compact?6:10),nameWidth-30*static_cast<int>(row.party.size()),34,compact?20:21,row.title,kInk,true);
        text(left,y+(compact?33:44),nameWidth,27,16,row.subtitle,kMuted);
        text(sheet.TrackLeft(),y+(compact?54:12),sheet.TrackRight()-sheet.TrackLeft(),compact?23:30,
             compact?15:16,row.note,palette.ink,true);
        SheetTrack(g,sheet,row,y+sheet.TrackY(),palette);
        const int valueWidth=width-valueX-35;
        text(valueX,y+(compact?4:8),valueWidth,38,25,row.value,kInk,true,StringAlignmentFar,true);
        text(valueX,y+(compact?35:44),valueWidth,28,16,row.secondary,kMuted,false,StringAlignmentFar);
        const int pitch=(width-72)/4;
        for (std::size_t j=0;j<row.readouts.size();++j) {
            const auto& field=row.readouts[j];
            const int x=40+int(j%4)*pitch, top=y+sheet.MetricTop()+int(j/4)*60;
            const int w=pitch-8;
            Panel(g,x,top,w,52,7,0x10424448);
            text(x+11,top+2,w-21,20,14,field.label,kMuted);
            text(x+11,top+19,w-21,30,compact?17:19,field.value,kInk,true,StringAlignmentNear,true);
            if (field.fraction>=0.) {
                const auto color = j==0 ? 0xff1eaa79u : 0xff137ce6u;
                const int length=int((w-20)*std::clamp(field.fraction,0.,1.));
                Panel(g,x+10,top+47,w-20,3,1,kTrack);
                if (length>1) Panel(g,x+10,top+47,length,3,1,color);
            }
        }
    }
}

std::vector<std::uint8_t> EncodePng(Bitmap& bitmap) {
    IStream* stream{};
    if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))) return {};
    const std::unique_ptr<IStream,void(*)(IStream*)> owner(stream,[](IStream* s){s->Release();});
    STATSTG info{};
    if(bitmap.Save(stream,&kPngCodec,nullptr)!=Ok || FAILED(stream->Stat(&info,STATFLAG_NONAME)) ||
        info.cbSize.HighPart || FAILED(stream->Seek({},STREAM_SEEK_SET,nullptr))) return {};
    std::vector<std::uint8_t> bytes(info.cbSize.LowPart);
    ULONG read{};
    if(FAILED(stream->Read(bytes.data(),info.cbSize.LowPart,&read)) || read!=bytes.size())return {};
    return bytes;
}
} // namespace

std::vector<std::uint8_t> SheetPng(const Sheet& sheet,const ReportIcons* icons,bool animated,const GlassStyle* playerStyle) {
    using namespace Gdiplus;
    if (sheet.rows.empty()) return {};
    GdiplusStartupInput startup;
    ULONG_PTR token{};
    if (GdiplusStartup(&token,&startup,nullptr)!=Ok) return {};
    struct Shutdown { ULONG_PTR token; ~Shutdown(){GdiplusShutdown(token);} } shutdown{token};
    Bitmap bitmap(sheet.Width(),sheet.Height(),PixelFormat32bppARGB);
    {Graphics g(&bitmap); g.Clear(Color(kPaper)); DrawSheet(g,sheet,icons,animated,playerStyle);}
    return EncodePng(bitmap);
}

std::vector<std::uint8_t> OverviewPng(const Encounter& e, const HistoryLabel& meta, const ReportLabels& labels, const ReportIcons& icons, const Fight* live, ReportComposition* composition, bool compact, float density,const GlassStyle* playerStyle) {
    using namespace Gdiplus;
    GdiplusStartupInput startup;
    ULONG_PTR token{};
    if(GdiplusStartup(&token,&startup,nullptr)!=Ok) return {};
    struct Shutdown { ULONG_PTR token; ~Shutdown(){GdiplusShutdown(token);} } shutdown{token};
    const ReportLayout layout(e,false,compact);
    Bitmap bitmap(int(layout.Width()*density),int(std::ceil(layout.Height()*density)),PixelFormat32bppARGB);
    {Graphics g(&bitmap); g.ScaleTransform(density,density); Dashboard(g,e,meta,labels,icons,false,live,composition,compact,playerStyle);}
    return EncodePng(bitmap);
}

namespace {
// Retain only chart positions, not the rasterized timeline, between frames.
struct LaneLights {
    static constexpr int banner=86, top=banner+54, axis=56+TimelineArt::keyWidth;
    int bottom{},laneEnd{};
    std::vector<std::pair<int,int>> hits;
    struct Range {int left,right,y;};
    std::vector<Range> buffs;
    void Capture(const TimelineArt& chart) {
        bottom=top;
        for (std::size_t i=0;i<chart.lanes.size();++i) if (!chart.lanes[i].empty()) {
            for (int x:chart.centers[i]) hits.emplace_back(axis+x,bottom+22);
            bottom+=chart.laneHeight;
        }
        laneEnd=bottom;
        if (chart.rows) bottom+=49;
        for (int i=0;i<chart.rows;++i) {
            for (const auto& band:chart.bandRows[i])
                buffs.push_back({axis+band.left,axis+band.right,bottom+chart.buffHeight/2});
            bottom+=chart.buffHeight;
        }
    }
    void Paint(MotionLayer& layer,float t,bool ambient) const {
        if (ambient) motion::Sky(layer,1280,banner,t);
        const float x=axis+TimelineArt::width*t;
        if (laneEnd>top) motion::Playhead(layer,x,top-3,float(laneEnd));
        if (bottom>laneEnd) motion::Playhead(layer,x,laneEnd+46.f,float(bottom));
        for (const auto& [cx,cy]:hits) motion::Hit(layer,float(cx),float(cy),x-cx);
        for (const auto& b:buffs) if (x>=b.left && x<=b.right) {
            motion::Beacon(layer,x,float(b.y),5,motion::mint);
            layer.Ring(81,float(b.y),19,0xbbacb03e,2);
        }
    }
};

// PNG has a single zlib stream, not a separate image per sheet. Feed it
// scanlines and backfill IHDR once the last page has established the height.
// Neither the complete report nor an encoded PNG is kept in process memory.
class ReportPng {
    const unsigned width;
    const float scale_;
    unsigned sequence_{};
    std::uint64_t logicalHeight_{};
    unsigned fps=30,frames=fps*42/10; // 4.2 s chart loop unless a movie supplies the clock
    std::shared_ptr<const ReportFilm> film_;
    GlassStyle style_;
    std::vector<std::uint32_t> foreground_,bgra_;

    // Composite the sampled film underneath, never across labels. Use the full
    // page coordinates even when the encoder is working on a partial strip.
    ReportFilm::Size filmSize_{};
    void FilmStrip(std::vector<std::uint32_t>& pixels,const std::uint32_t* front,int top,int rows,
                   int height,unsigned frame) {
        if (!top) {
            filmSize_=film_->Sample(frame,width,height,style_,bgra_);
            std::transform(bgra_.begin(),bgra_.end(),bgra_.begin(),[](unsigned p){
                return (p&0xff00ff00u)|((p&255u)<<16)|((p>>16)&255u);
            });
        }
        Bitmap source(filmSize_.w,filmSize_.h,filmSize_.w*4,PixelFormat32bppARGB,
                      reinterpret_cast<BYTE*>(bgra_.data()));
        Bitmap foreground(width,rows,width*4,PixelFormat32bppARGB,
                          reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(front)));
        Bitmap target(width,rows,width*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(pixels.data()));
        Graphics g(&target);
        ImageAttributes wrap;
        wrap.SetWrapMode(WrapModeTileFlipXY);
        g.SetInterpolationMode(InterpolationModeBilinear);
        g.DrawImage(&source,Rect(0,-top,width,height),0,0,filmSize_.w,filmSize_.h,UnitPixel,&wrap);
        g.DrawImage(&foreground,Rect(0,0,width,rows),0,0,width,rows,UnitPixel);
    }
    bool delta_{},animated_{};
    std::filesystem::path tmp_;
    std::ofstream file_;
    std::unique_ptr<tdefl_compressor> stream_=std::make_unique<tdefl_compressor>();
    unsigned height_{};

    void Word(unsigned n) {
        const auto value=_byteswap_ulong(n);
        file_.write(reinterpret_cast<const char*>(&value),4);
    }
    bool Chunk(const char* type,const void* data,unsigned count,bool numbered=false) {
        Word(count+(numbered?4:0));
        file_.write(type,4);
        auto crc=mz_crc32(0,reinterpret_cast<const unsigned char*>(type),4);
        if (numbered) {
            const auto id=_byteswap_ulong(sequence_++);
            file_.write(reinterpret_cast<const char*>(&id),4);
            crc=mz_crc32(crc,reinterpret_cast<const unsigned char*>(&id),4);
        }
        if (count) {
            file_.write(static_cast<const char*>(data),count);
            crc=mz_crc32(crc,static_cast<const unsigned char*>(data),count);
        }
        Word(static_cast<unsigned>(crc));
        return file_.good();
    }
    bool Header() {
        const std::uint8_t head[]{0,0,std::uint8_t(width>>8),std::uint8_t(width),
            std::uint8_t(height_>>24),std::uint8_t(height_>>16),std::uint8_t(height_>>8),std::uint8_t(height_),
            8,std::uint8_t(animated_ ? 6 : 2),0,0,0};
        return Chunk("IHDR",head,sizeof(head));
    }
    bool StartStream() {
        return tdefl_init(stream_.get(),[](const void* data,int size,void* self)->mz_bool {
            auto& png=*static_cast<ReportPng*>(self);
            return png.delta_ ? png.Chunk("fdAT",data,size,true) : png.Chunk("IDAT",data,size);
        },this,TDEFL_WRITE_ZLIB_HEADER|(delta_ ? TDEFL_GREEDY_PARSING_FLAG|1 : 32))==TDEFL_STATUS_OKAY;
    }
public:
    ReportPng(const std::filesystem::path& output,unsigned pixels,bool animated,
              std::shared_ptr<const ReportFilm> film,GlassStyle style)
        : width(pixels),scale_(pixels/1280.f),film_(std::move(film)),style_(style),animated_(animated),tmp_(output) {
        if (film_ && animated_) {
            fps=ReportFilm::fps;
            frames=static_cast<unsigned>(film_->rgba.size());
        }
        tmp_+=L"."+std::to_wstring(std::random_device{}())+L".tmp";
        file_.open(tmp_,std::ios::binary|std::ios::trunc);
        file_.write("\x89PNG\r\n\x1a\n",8);
        if (!Preamble() || !StartStream()) file_.setstate(std::ios::failbit);
    }
    ~ReportPng() {
        if (!tmp_.empty()) {
            file_.close();
            DeleteFileW(tmp_.c_str());
        }
    }
    // The poster is shared by PNG and APNG. Keep one compressor alive
    // across all strips, including the detail pages of a long encounter.
    bool Draw(int h,const auto& draw) {
        if (!file_ || h<=0 || h>(0x7fffffffu-height_)/scale_) return false;
        const float offset=float(double(logicalHeight_)*scale_-height_);
        logicalHeight_+=h;
        h=int(std::llround(double(logicalHeight_)*scale_)-height_);
        std::vector<std::uint32_t> pixels;
        if (film_ && animated_) {
            // Motion is scoped to one report block, never a concatenated page.
            if (height_) return false;
            foreground_.resize(std::size_t(width)*h);
        }
        constexpr int stripe=1536;
        for (int top=0;top<h;top+=stripe) {
            const int rows=std::min(stripe,h-top);
            pixels.resize(width*std::size_t(rows));
            {
                Bitmap surface(width,rows,4*width,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(pixels.data()));
                if (surface.GetLastStatus()!=Ok) return false;
                Graphics g(&surface);
                g.Clear(Color(kPaper));
                g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.TranslateTransform(0,offset-top);
                g.ScaleTransform(scale_,scale_);
                g.SetPixelOffsetMode(PixelOffsetModeHalf);
                draw(g);
                if (g.GetLastStatus()!=Ok) return false;
            }
            if (film_) {
                // Still exports use a representative frame, not the intro fade.
                if (animated_) {
                    auto* saved=foreground_.data()+std::size_t(top)*width;
                    std::copy(pixels.begin(),pixels.end(),saved);
                    FilmStrip(pixels,saved,top,rows,h,0);
                } else {
                    auto front=pixels;
                    FilmStrip(pixels,front.data(),top,rows,h,unsigned(film_->rgba.size()/2));
                }
            }
            if (!FrameRows(Rect(0,0,width,rows),pixels)) return false;
        }
        height_+=h;
        return true;
    }
    // IHDR and the first fcTL both need the final height. Reserve them
    // before IDAT and overwrite the same bytes, with fresh CRCs, at commit.
    bool Preamble() {
        if (!Header()) return false;
        if (!animated_) return true;
        const unsigned control[]{_byteswap_ulong(frames),0};
        sequence_=0;
        return Chunk("acTL",control,sizeof(control)) && FrameControl(Rect(0,0,width,height_));
    }
    bool FrameControl(const Rect& box) {
        const unsigned fields[]{_byteswap_ulong(sequence_++),_byteswap_ulong(box.Width),
            _byteswap_ulong(box.Height),_byteswap_ulong(box.X),_byteswap_ulong(box.Y)};
        std::uint8_t control[26]{};
        std::memcpy(control,fields,sizeof(fields));
        control[21]=1; control[23]=static_cast<std::uint8_t>(fps);
        if (!film_ && sequence_>1) { control[24]=2; control[25]=1; } // PREVIOUS / OVER
        return Chunk("fcTL",control,sizeof(control));
    }
    bool FrameRows(const Rect& box,const std::vector<std::uint32_t>& pixels) {
        std::vector<std::uint8_t> row(1+(animated_ ? 4 : 3)*box.Width);
        row[0]=delta_ && !film_ ? 0 : 1;
        const auto* src=pixels.data();
        for (int y=0;y<box.Height;++y) {
            auto* out=row.data()+1;
            unsigned prev=0;
            for (int x=0;x<box.Width;++x) {
                const auto p=*src++;
                *out++=std::uint8_t((p>>16)-(prev>>16));
                *out++=std::uint8_t((p>>8)-(prev>>8));
                *out++=std::uint8_t(p-prev);
                if (animated_) *out++=std::uint8_t((p>>24)-(prev>>24));
                if (row[0]) prev=p;
            }
            if (tdefl_compress_buffer(stream_.get(),row.data(),row.size(),TDEFL_NO_FLUSH)!=TDEFL_STATUS_OKAY) return false;
        }
        return true;
    }
    bool EndFrame() {
        if (tdefl_compress_buffer(stream_.get(),nullptr,0,TDEFL_FINISH)!=TDEFL_STATUS_DONE) return false;
        delta_=true;
        return true;
    }
    Error Accents(const ImageExport&,const ReportComposition&,const Sheet*,const LaneLights&);
    Error Commit(const std::filesystem::path& output) {
        if (!Chunk("IEND",nullptr,0)) return Error::File;
        file_.seekp(8);
        if (!Preamble()) return Error::File;
        file_.close();
        if (file_.fail()) return Error::File;
        if (!MoveFileW(tmp_.c_str(),output.c_str())) return std::filesystem::exists(output)?Error::Exists:Error::File;
        tmp_.clear();
        return Error::None;
    }
};

// Each later frame restores the poster, then composites the moving marks.
Error ReportPng::Accents(const ImageExport& options,const ReportComposition& data,
                         const Sheet* sheet,const LaneLights& lanes) {
    MotionLayer layer;
    std::vector<std::uint32_t> pixels;
    const float scale=sheet ? 1.1f : 1.f;
    const float dx=sheet ? (1280.f-sheet->Width()*scale)*.5f : 0;
    const float zoom=scale_*scale;
    for (unsigned frame=1;frame<frames;++frame) {
        if (options.cancelled && options.cancelled(options.context)) return Error::Cancelled;
        const float phase=float(frame)/frames;
        layer.marks.clear();
        if (lanes.bottom) lanes.Paint(layer,phase,options.ambient);
        else options.motion(layer,phase,data,sheet);
        int left=int(width),right=0,top=int(height_),bottom=0;
        for (const auto& m:layer.marks) {
            const float pad=m.pen+(m.line ? 0 : m.x2);
            const float x2=m.line?m.x2:m.x,y2=m.line?m.y2:m.y;
            left=std::min(left,int((std::min(m.x,x2)-pad)*zoom+dx*scale_)-2);
            right=std::max(right,int((std::max(m.x,x2)+pad)*zoom+dx*scale_)+3);
            top=std::min(top,int((std::min(m.y,y2)-pad)*zoom)-2);
            bottom=std::max(bottom,int((std::max(m.y,y2)+pad)*zoom)+3);
        }
        Rect box(0,0,width,height_);
        if (!film_ && (layer.marks.empty() || !box.Intersect(Rect(left,top,right-left,bottom-top))))
            box=Rect(0,0,1,1);
        if (!FrameControl(box) || !StartStream()) return Error::File;
        constexpr int stripe=768;
        for (int y=0;y<box.Height;y+=stripe) {
            if (options.cancelled && options.cancelled(options.context)) return Error::Cancelled;
            const Rect tile(box.X,box.Y+y,box.Width,std::min(stripe,box.Height-y));
            pixels.assign(std::size_t(tile.Width)*tile.Height,0);
            if (film_) FilmStrip(pixels,foreground_.data()+std::size_t(y)*width,y,tile.Height,height_,frame);
            {
                Bitmap surface(tile.Width,tile.Height,tile.Width*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(pixels.data()));
                if (surface.GetLastStatus()!=Ok) return Error::File;
                Graphics g(&surface);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetPixelOffsetMode(PixelOffsetModeHalf);
                g.TranslateTransform(dx*scale_-tile.X,float(-tile.Y));
                g.ScaleTransform(zoom,zoom);
                for (const auto& m:layer.marks) {
                    const Color color((m.ink&0xff00ff00u)|((m.ink&255u)<<16)|((m.ink>>16)&255u));
                    if (m.line) {
                        Pen line(color,m.pen);
                        line.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
                        g.DrawLine(&line,m.x,m.y,m.x2,m.y2);
                    } else if (m.pen) {
                        Pen ring(color,m.pen);
                        g.DrawEllipse(&ring,m.x-m.x2,m.y-m.x2,2*m.x2,2*m.x2);
                    } else {
                        SolidBrush dot(color);
                        g.FillEllipse(&dot,m.x-m.x2,m.y-m.x2,2*m.x2,2*m.x2);
                    }
                }
                if (g.GetLastStatus()!=Ok) return Error::File;
            }
            if (!FrameRows(tile,pixels)) return Error::File;
        }
        if (!EndFrame()) return Error::File;
    }
    return Error::None;
}
}

Error SavePng(const Encounter& e, const HistoryLabel& meta, const ReportLabels& labels,
              const std::filesystem::path& output, const nlohmann::json& names, const ReportIcons& icons,
              const NextSheet& next,bool dashboard,const TimelineView* lanes,unsigned pixelWidth,const ImageExport& options) {
    using namespace Gdiplus;
    const bool animated=bool(options.motion);
    const bool full=options.scope==ExportScope::Current;
    const bool laneClip=options.scope==ExportScope::Clip && lanes;
    const auto stopped=[&]{return options.cancelled && options.cancelled(options.context);};
    if (stopped()) return Error::Cancelled;
    if (animated && full) return Error::Invalid;
    if (output.extension()!=(animated ? L".apng" : L".png")) return Error::Invalid;
    GdiplusStartupInput startup;
    ULONG_PTR token{};
    if (GdiplusStartup(&token, &startup, nullptr) != Ok) return Error::File;
    struct Shutdown { ULONG_PTR token; ~Shutdown() { GdiplusShutdown(token); } } shutdown{token};
    const ReportLayout layout(e,full);
    std::filesystem::create_directories(output.parent_path());
    if (!pixelWidth || pixelWidth>65535) return Error::Invalid;
    const int printScale=int((pixelWidth+1279)/1280);
    const auto film=icons.art.film.load();
    const auto style=icons.art.glass.load();
    const auto* playerStyle=film ? &style : nullptr;
    ReportPng png(output,pixelWidth,animated,film,style);
    ReportComposition composition;
    std::optional<Sheet> accentSheet;
    LaneLights lights;
    if (dashboard && !png.Draw(layout.Height(),[&](Graphics& g){
            Dashboard(g,e,meta,labels,icons,full,nullptr,animated ? &composition : nullptr,false,playerStyle);
        }))
        return Error::File;
    FontFamily family(L"Microsoft YaHei UI");
    auto* face=family.IsAvailable() ? &family : FontFamily::GenericSansSerif();
    const auto text=[&](Graphics& g,int x,int y,int w,int size,const std::string& s,ARGB color,bool right=false) {
        const auto value=Wide(s);
        StringFormat format;
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetAlignment(right ? StringAlignmentFar : StringAlignmentNear);
        const auto style=size>=18 ? FontStyleBold : FontStyleRegular;
        Font sample(face,float(size),style,UnitPixel);
        RectF box;
        g.MeasureString(value.c_str(),-1,&sample,PointF{},&format,&box);
        Font font(face,box.Width>w ? std::max(12.f,(w-3)*size/box.Width) : float(size),style,UnitPixel);
        SolidBrush brush(color);
        g.DrawString(value.c_str(),-1,&font,RectF(float(x),float(y),float(w),float(size*2)),&format,&brush);
    };
    const double from=lanes ? lanes->from : 0.;
    const auto duration=lanes ? e.seconds.value_or(e.duration) : e.duration;
    const double to=lanes && lanes->to>0 ? std::min(lanes->to,duration) : duration;
    const auto start=lanes && lanes->formation ? lanes->formation-1 : 0;
    const auto count=lanes && lanes->formation ? 1u : 3u;
    if (((full && (dashboard || lanes)) || laneClip) && to>from && start<e.formations.size()) {
        std::vector<const Timeline*> events;
        std::vector<const BuffRange*> buffs;
        if (dashboard || laneClip) {
            for (const auto& event : e.timeline) events.push_back(&event);
            for (const auto& buff : e.buff_ranges) buffs.push_back(&buff);
        }
        for (auto i=start;i<e.formations.size() && i-start<count;++i) {
            const auto& team=e.formations[i];
            auto player=team.name;
            if (player.empty() || player==team.player_id) {
                const auto found=std::find_if(e.players.begin(),e.players.end(),[&](const Player& p){return p.id==team.player_id;});
                player=found==e.players.end() || found->name==found->id ? "" : found->name;
            }
            for (int page=0;;++page) {
                auto chart=PaintTimelinePixels(e,team,names,icons,
                    lanes && !laneClip ? lanes->events : std::span<const Timeline* const>(events),
                    lanes && !laneClip ? lanes->ranges : std::span<const BuffRange* const>(buffs),from,to,page,false,printScale);
                const int banner=page ? 0 : LaneLights::banner;
                int h=page ? 24 : 74+banner;
                if (!page) for (const auto& lane:chart.lanes) if (!lane.empty()) h+=chart.laneHeight;
                if (chart.rows) h+=44+chart.rows*chart.buffHeight;
                if (animated && laneClip) lights.Capture(chart);
                if (stopped()) return Error::Cancelled;
                if (!png.Draw(h,[&](Graphics& g){
                    constexpr int axis=56+TimelineArt::keyWidth;
                    if (banner || playerStyle || icons.art.Visible()) Landscape(g,&icons,e.map_id,1280,h,false,playerStyle);
                    if (banner) {
                        Chapter(g,40,21,277,48);
                        if (icons.art.Get(ReportArt::Header(2)))
                            GameSprite(g,&icons,ReportArt::Header(2),84,30,30);
                        text(g,123,26,184,22,labels.timeline,0xffffffff);
                        text(g,343,26,435,22,player,kInk);
                    }
                    Panel(g,40,banner+1,1200,h-banner-10,16);
                    int y=page ? 4 : banner+10;
                    const auto ruler=[&](const std::string& title) {
                        Panel(g,56,y,chart.bandWidth,35,10,kNight);
                        Star(g,76,y+17,7,kSun);
                        text(g,93,y+5,axis-102,18,title,0xffffffff);
                        for (int n=0;n<5;++n) {
                            const int x=axis+n*chart.width/4;
                            text(g,x-(n==4 ? 120 : n==0 ? 0 : 28),y+6,108,16,Decimal(from+(to-from)*n/4)+" s",kCloud,n==4);
                        }
                        y+=44;
                    };
                    if (!page) {
                        ruler(labels.actions);
                        for (std::size_t slot=0;slot<team.units.size();++slot) {
                            auto& pixels=chart.lanes[slot];
                            if (pixels.empty()) continue;
                            Bitmap tag(chart.keyWidth*printScale,chart.laneHeight*printScale,
                                chart.keyWidth*printScale*4,PixelFormat32bppARGB,
                                reinterpret_cast<BYTE*>(chart.labels[slot].data()));
                            g.DrawImage(&tag,56,y,chart.keyWidth,chart.laneHeight);
                            Bitmap bitmap(chart.width*printScale,chart.laneHeight*printScale,
                                chart.width*printScale*4,PixelFormat32bppARGB,
                                reinterpret_cast<BYTE*>(pixels.data()));
                            g.DrawImage(&bitmap,axis,y,chart.width,chart.laneHeight);
                            y+=chart.laneHeight;
                        }
                    }
                    if (chart.rows) {
                        y+=5;
                        ruler(labels.buffs);
                        const int bandHeight=chart.rows*chart.buffHeight;
                        Bitmap bitmap(chart.bandWidth*printScale,bandHeight*printScale,chart.bandWidth*printScale*4,PixelFormat32bppARGB,
                            reinterpret_cast<BYTE*>(chart.bands.data()));
                        g.DrawImage(&bitmap,56,y,chart.bandWidth,bandHeight);
                    }
                })) return Error::File;
                if (laneClip || (page+1)*chart.pageRows>=chart.totalRows) break;
            }
        }
    }
    for (;;) {
        Sheet sheet;
        if (auto err=next(sheet);err!=Error::None) return err;
        if (sheet.rows.empty()) break;
        constexpr float scale=1.1f;
        const int height=static_cast<int>(std::ceil(sheet.Height()*scale));
        const bool lead=animated && !dashboard && !lights.bottom && !accentSheet;
        if (!png.Draw(height,[&](Graphics& g){
            g.TranslateTransform((layout.Width()-sheet.Width()*scale)/2.f,0);
            g.ScaleTransform(scale,scale);
            DrawSheet(g,sheet,&icons,lead,playerStyle);
        })) return Error::File;
        if (lead) accentSheet=std::move(sheet);
    }
    if (full && !png.Draw(64,[&](Graphics& g){
        text(g,42,15,590,16,"Cabbird   /   DamageStats",kMuted);
        if (e.interrupted || (e.partial && !e.local_observation))
            text(g,661,15,577,18,labels.partial,kMuted,true);
    })) return Error::File;
    if (!png.EndFrame()) return Error::File;
    if (animated) {
        const auto result=png.Accents(options,composition,accentSheet ? &*accentSheet : nullptr,lights);
        if (result!=Error::None) return result;
    }
    if (stopped()) return Error::Cancelled;
    return png.Commit(output);
}
}
