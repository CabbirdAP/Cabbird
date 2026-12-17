// SPDX-License-Identifier: AGPL-3.0-only
#include "report_backdrops.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <cmath>
#include <limits>

namespace damage_stats {
using Microsoft::WRL::ComPtr;

namespace {
// An extension is fully opaque, and picks up the colors of this frame.
// Interpolate packed pairs independently. t is the weight of b in [0,256].
std::uint32_t Blend(unsigned a,unsigned b,unsigned t) {
    constexpr unsigned mask=0xff00ff;
    const auto rb=((a&mask)*(256-t)+(b&mask)*t)>>8;
    const auto g=((a&0xff00)*(256-t)+(b&0xff00)*t)>>8;
    return 0xff000000u|(rb&mask)|(g&0xff00);
}

// Extend each side with the local edge color, softened towards a sampled
// mean. Only the padding is affected: no tint on the subject itself.
void Extend(std::uint32_t* origin,int step,int stride,int count,int length) {
    if (!length) return;
    unsigned r=0,g=0,b=0;
    for (int i=0;i<count;++i) {
        const auto p=origin[i*stride];
        r+=p&255; g+=(p>>8)&255; b+=(p>>16)&255;
    }
    const auto average=Blend((r/count)|((g/count)<<8)|((b/count)<<16),0xfff6efeb,55);
    const int fade=std::min(length,48);
    for (int i=0;i<count;++i) {
        auto* edge=origin+i*stride;
        const auto soft=Blend(edge[0],average,220);
        for (int d=1;d<=fade;++d)
            edge[d*step]=Blend(*edge,soft,256*d/fade);
        if (step==1) std::fill(edge+fade+1,edge+length+1,soft);
        else if (step==-1) std::fill(edge-length,edge-fade,soft);
        else for (int d=fade+1;d<=length;++d) edge[d*step]=soft;
    }
}
} // namespace

ReportFilm::Size ReportFilm::Sample(std::size_t frame,int w,int h,GlassStyle style,
                                    std::vector<std::uint32_t>& pixels) const {
    const int bands=BackdropFit::Bands(w,h);
    // Rasterize only one band, never supersample a small clip. Bound the
    // texture for very tall exports independently of the report resolution.
    const auto scale=std::min({1.,std::max(double(width)/w,double(height)*bands/h),
                               8192./h,8192./w})*style.Scale();
    const int sw=std::max(1,int(w*scale+.5));
    const int pitch=std::max(1,int(h*scale/bands+.5));
    const auto fit=BackdropFit::Inside(sw,pitch,float(width)/height,style.focus);
    pixels.resize(std::size_t(sw)*pitch*bands);
    const auto* src=rgba[frame].data();
    auto* dst=pixels.data()+fit.y*sw+fit.x;
    // Downsample in source space. Skip CPU filtering on a 1:1 image.
    for (int y=0;y<fit.h;++y) {
        auto* row=dst+y*sw;
        const int y0=y*height/fit.h,y1=std::max(y0,(y+1)*height/fit.h-1);
        const auto* a=src+y0*width;
        const auto* b=src+y1*width;
        if (fit.w==width && y0==y1) {
            std::copy_n(a,width,row);
            continue;
        }
        int x0=0;
        for (int x=0;x<fit.w;++x) {
            const int next=(x+1)*width/fit.w;
            const int x1=std::max(x0,next-1);
            row[x]=Blend(Blend(a[x0],b[x0],128),Blend(a[x1],b[x1],128),128);
            x0=next;
        }
    }
    Extend(dst,-1,sw,fit.h,fit.x);
    Extend(dst+fit.w-1,1,sw,fit.h,sw-fit.w-fit.x);
    Extend(dst,-sw,1,fit.w,fit.y);
    Extend(dst+(fit.h-1)*sw,sw,1,fit.w,pitch-fit.h-fit.y);
    const auto area=std::size_t(sw)*pitch;
    if (bands>1) {
        // Cross-fade adjoining scenery in long sections. Keep all poses
        // intact and the exact same number of pixels in every full band.
        const int seam=std::min(48,fit.h/36);
        for (int i=0;i<seam;++i) {
            auto* top=pixels.data()+i*sw;
            auto* bottom=pixels.data()+area-(i+1)*sw;
            for (int x=0;x<sw;++x) {
                const auto join=Blend(top[x],bottom[x],128);
                top[x]=Blend(join,top[x],256*i/seam);
                bottom[x]=Blend(join,bottom[x],256*i/seam);
            }
        }
    }
    for (int i=1;i<bands;++i)
        std::copy_n(pixels.data(),area,pixels.data()+area*i);
    return {sw,pitch*bands};
}

// Decode only on the worker. Use the Windows decoder rather than bundling
// another codec. Never open a remote URL or run the game's story director.
std::shared_ptr<const ReportFilm> ReadReportFilm(const std::filesystem::path& path,const std::atomic_bool& stop) {
    std::error_code fileError;
    if (stop || !path.is_absolute() || path.native().starts_with(L"\\\\") ||
        _wcsicmp(path.extension().c_str(),L".mp4") || !std::filesystem::is_regular_file(path,fileError) || fileError) return {};
    HMODULE mfplat=LoadLibraryW(L"mfplat.dll");
    HMODULE mfreadwrite=LoadLibraryW(L"mfreadwrite.dll");
    if (!mfplat || !mfreadwrite) {
        if (mfplat) FreeLibrary(mfplat);
        if (mfreadwrite) FreeLibrary(mfreadwrite);
        return {};
    }
    struct MediaModules {
        HMODULE platform,reader;
        ~MediaModules() { FreeLibrary(reader); FreeLibrary(platform); }
    } modules{mfplat,mfreadwrite};
    struct Apartment {
        HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } com;
    if (FAILED(com.result) && com.result!=RPC_E_CHANGED_MODE) return {};
    if (FAILED(MFStartup(MF_VERSION,MFSTARTUP_NOSOCKET))) return {};
    struct Shutdown { ~Shutdown() { MFShutdown(); } } shutdown;
    constexpr DWORD video=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> request,actual;
    if (FAILED(MFCreateAttributes(&attributes,1)) ||
        FAILED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE)) ||
        FAILED(MFCreateSourceReaderFromURL(path.c_str(),attributes.Get(),&reader)) ||
        FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE)) ||
        FAILED(reader->SetStreamSelection(video,TRUE)) ||
        FAILED(MFCreateMediaType(&request)) ||
        FAILED(request->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) ||
        FAILED(request->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32)) ||
        FAILED(reader->SetCurrentMediaType(video,nullptr,request.Get())) ||
        FAILED(reader->GetCurrentMediaType(video,&actual))) return {};
    UINT32 w{},h{};
    if (FAILED(MFGetAttributeSize(actual.Get(),MF_MT_FRAME_SIZE,&w,&h)) ||
        !w || !h || w>8192 || h>8192) return {};
    PROPVARIANT duration{};
    if (FAILED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),MF_PD_DURATION,&duration))) return {};
    const double seconds=duration.vt==VT_UI8 ? duration.uhVal.QuadPart/1.e7 : 0.;
    PropVariantClear(&duration);
    if (seconds<=0 || seconds>90.) return {};
    auto film=std::make_shared<ReportFilm>();
    // Bound the decoded cache, including long story clips. Text is rendered separately.
    constexpr size_t budget=80*1024*1024;
    constexpr unsigned fps=ReportFilm::fps;
    const auto count=size_t(std::ceil(seconds*fps));
    const double factor=std::min({1.,960./std::max(w,h),std::sqrt(double(budget)/(4.*w*h*count))});
    film->width=std::max(1,int(w*factor));
    film->height=std::max(1,int(h*factor));
    const size_t area=size_t(film->width)*film->height;
    LONGLONG origin=-1;
    while (!stop && film->rgba.size()<count) {
        DWORD flags{};
        LONGLONG stamp{};
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(video,0,nullptr,&flags,&stamp,&sample)) ||
            (flags&MF_SOURCE_READERF_ERROR)) return {};
        // Some H.264 decoders finalize their stride on the first sample.
        if (flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            GUID format{};
            UINT32 cw{},ch{};
            if (FAILED(reader->GetCurrentMediaType(video,&actual)) ||
                FAILED(actual->GetGUID(MF_MT_SUBTYPE,&format)) || format!=MFVideoFormat_RGB32 ||
                FAILED(MFGetAttributeSize(actual.Get(),MF_MT_FRAME_SIZE,&cw,&ch)) ||
                cw<w || ch<h || cw-w>=16 || ch-h>=16) return {};
            w=cw;
            h=ch;
        }
        if (flags&MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        if (origin<0) origin=stamp;
        const auto tick=(stamp-origin)*fps/10000000;
        if (tick<static_cast<LONGLONG>(film->rgba.size())) continue;
        while (!film->rgba.empty() && film->rgba.size()<count && film->rgba.size()<size_t(tick))
            film->rgba.push_back(film->rgba.back());
        if (film->rgba.size()==count) break;
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return {};
        ComPtr<IMF2DBuffer> plane;
        auto& pixels=film->rgba.emplace_back(area);
        BYTE* top{};
        LONG stride{};
        if (SUCCEEDED(buffer.As(&plane))) {
            if (FAILED(plane->Lock2D(&top,&stride))) return {};
        } else {
            DWORD bytes{};
            UINT32 pitch{};
            if (FAILED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE,&pitch))) pitch=w*4;
            stride=LONG(pitch);
            if (FAILED(buffer->Lock(&top,nullptr,&bytes))) return {};
            if (stride==(std::numeric_limits<LONG>::min)() ||
                bytes<static_cast<size_t>(std::abs(stride))*h) { buffer->Unlock(); return {}; }
            if (stride<0) top-=ptrdiff_t(h-1)*stride;
        }
        for (int y=0;y<film->height;++y) {
            const auto* line=top+ptrdiff_t((y+.5)*h/film->height)*stride;
            for (int x=0;x<film->width;++x) {
                const auto* p=line+4*int((x+.5)*w/film->width);
                pixels[y*film->width+x]=0xff000000u|(p[0]<<16)|(p[1]<<8)|p[2];
            }
        }
        if (plane) plane->Unlock2D(); else buffer->Unlock();
    }
    if (stop || film->rgba.size()<2) return {};
    return film;
}
} // namespace damage_stats
