#pragma once

#include "community.hpp"

#include <winhttp.h>
#include <miniz.h>
#include <atomic>
#include <utility>

namespace skd_share {

// The daily, early, draw and opening queues all use the same zlib stream.
// A failed compression never downgrades a POST to raw JSON or acknowledges it.
inline bool CompressBody(std::string& body) {
    if (body.empty() || body.size() > 256u * 1024u) return false;
    mz_ulong size = (std::min)(mz_compressBound(static_cast<mz_ulong>(body.size())), 256ul * 1024ul);
    std::string packed(size, '\0');
    if (mz_compress2(reinterpret_cast<unsigned char*>(packed.data()), &size,
            reinterpret_cast<const unsigned char*>(body.data()), static_cast<mz_ulong>(body.size()), 9) != MZ_OK)
        return false;
    packed.resize(size);
    body.swap(packed);
    return true;
}

// Only the host's scheduled Worker advances an exchange. No thread, callback
// into the game or wait for network traffic on Game/Render/Lifecycle.
class Exchange final {
    HINTERNET session_{}, connection_{}, request_{};
    HANDLE drained_{};
    bool notify_{};
    ULONGLONG started_{};
    std::atomic<DWORD> signal_{};
    std::string body_;
    bool notice_{};
    static constexpr DWORD maxReply = 64 * 1024;
    std::array<char, maxReply + 1> reply_{};
    DWORD used_{};
    std::atomic<DWORD> received_{};
    bool reading_{};

    static void CALLBACK OnStatus(HINTERNET, DWORD_PTR user, DWORD status, void*, DWORD length) noexcept {
        if (!user) return;
        auto* request = reinterpret_cast<Exchange*>(user);
        if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE)
            request->received_.store(length, std::memory_order_relaxed);
        request->signal_.store(status, std::memory_order_release);
    }

    unsigned RetryAfterSeconds() const noexcept {
        wchar_t value[96]{};
        DWORD bytes = sizeof(value) - sizeof(wchar_t);
        if (!WinHttpQueryHeaders(request_, WINHTTP_QUERY_RETRY_AFTER,
                WINHTTP_HEADER_NAME_BY_INDEX, value, &bytes, WINHTTP_NO_HEADER_INDEX) || !*value) return 0;
        if (value[0] >= L'0' && value[0] <= L'9') {
            unsigned seconds{};
            for (const wchar_t* p = value; *p; ++p) {
                if (*p < L'0' || *p > L'9') return 0;
                seconds = (std::min)(86400u, seconds * 10 + static_cast<unsigned>(*p - L'0'));
            }
            return seconds;
        }
        SYSTEMTIME date{};
        FILETIME file{}, now{};
        if (!WinHttpTimeToSystemTime(value, &date) || !SystemTimeToFileTime(&date, &file)) return 0;
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](FILETIME t) {
            return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
        };
        if (ticks(file) <= ticks(now)) return 0;
        return static_cast<unsigned>((std::min)(86400ULL, (ticks(file) - ticks(now)) / 10000000ULL));
    }

public:
    const std::string day;
    const std::uint64_t epoch;
    const std::string earlyId;
    unsigned retryAfter{};
    explicit Exchange(std::uint64_t generation, std::string date = {}, std::string early = {})
        : day(std::move(date)), epoch(generation), earlyId(std::move(early)) {}
    Exchange(const Exchange&) = delete;
    Exchange& operator=(const Exchange&) = delete;

    // Closing the session cancels outstanding I/O. The session unload event
    // covers callbacks already in flight, including their return into WinHTTP.
    bool Close(DWORD timeout) noexcept {
        if (request_) WinHttpCloseHandle(std::exchange(request_, nullptr));
        if (connection_) WinHttpCloseHandle(std::exchange(connection_, nullptr));
        if (session_) WinHttpCloseHandle(std::exchange(session_, nullptr));
        return !notify_ || WaitForSingleObject(drained_, timeout) == WAIT_OBJECT_0;
    }
    ~Exchange() {
        Close(INFINITE);
        if (drained_) CloseHandle(drained_);
    }

    bool Begin(std::string body, const std::atomic<std::uint64_t>& active) {
        if constexpr (Configured) {
            if (body.empty()) return false;
            body_ = std::move(body);
            return BeginRequest(earlyId.empty() ? L"/v2/daily" : L"/v2/daily/early", active);
        } else return false;
    }

    bool BeginNotice(std::string body,const std::atomic<std::uint64_t>& active) {
        if constexpr (Configured) {
            if (body.empty()) return false;
            body_=std::move(body);
            notice_=true;
            return BeginRequest(L"/v2/notices",active);
        } else return false;
    }

    bool Fetch(const std::wstring& path, const std::atomic<std::uint64_t>& active) {
        if constexpr (Configured) {
            reading_ = true;
            return BeginRequest(path.c_str(), active);
        } else return false;
    }

    std::string_view Reply() const noexcept { return {reply_.data(), used_}; }

private:
    bool BeginRequest(const wchar_t* path, const std::atomic<std::uint64_t>& active) {
        if (epoch != active.load()) return false;
        if (!reading_ && !CompressBody(body_)) return false;
        const std::wstring host(Origin.begin() + 8, Origin.end());
        started_ = GetTickCount64();
        session_ = WinHttpOpen(L"KiboDaily/1", WINHTTP_ACCESS_TYPE_NO_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_SECURE_DEFAULTS);
        if (!session_) return false;
        drained_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!drained_ || !WinHttpSetOption(session_, WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT,
                                            &drained_, sizeof(drained_))) return false;
        notify_ = true;
        if (!WinHttpSetTimeouts(session_, 4000, 5000, 6000, 8000)) return false;
        connection_ = WinHttpConnect(session_, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connection_) return false;
        request_ = WinHttpOpenRequest(connection_, reading_ ? L"GET" : L"POST", path, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!request_) return false;
        DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
        DWORD logon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        if (!WinHttpSetOption(request_, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
            !WinHttpSetOption(request_, WINHTTP_OPTION_AUTOLOGON_POLICY, &logon, sizeof(logon)) ||
            WinHttpSetStatusCallback(request_, OnStatus, WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
                WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                (reading_ ? WINHTTP_CALLBACK_FLAG_READ_COMPLETE : 0),
                0) == WINHTTP_INVALID_STATUS_CALLBACK) return false;
        if (reading_) {
            DWORD compression = WINHTTP_DECOMPRESSION_FLAG_GZIP;
            const bool compressed=WinHttpSetOption(request_,WINHTTP_OPTION_DECOMPRESSION,&compression,sizeof(compression))!=0;
            return epoch == active.load() && WinHttpSendRequest(request_,
                compressed ? L"Accept: application/json\r\n" : L"Accept: application/json\r\nAccept-Encoding: identity\r\n", DWORD(-1),
                WINHTTP_NO_REQUEST_DATA, 0, 0, reinterpret_cast<DWORD_PTR>(this));
        }
        constexpr auto* type = L"Content-Type: application/json\r\nContent-Encoding: deflate\r\n";
        const auto bytes = static_cast<DWORD>(body_.size());
        return epoch == active.load() && WinHttpSendRequest(request_, type, DWORD(-1), body_.data(),
            bytes, bytes, reinterpret_cast<DWORD_PTR>(this));
    }

public:
    // nullopt means pending, zero a transport or payload failure. The GET
    // has a fixed extra byte to distinguish a full legal body from overflow.
    std::optional<unsigned> Poll() noexcept {
        if (GetTickCount64() - started_ >= 20000) return 0;
        switch (signal_.exchange(0, std::memory_order_acquire)) {
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
                if (!WinHttpReceiveResponse(request_, nullptr)) return 0;
                return {};
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: {
                DWORD status{}, bytes = sizeof(status);
                if (!WinHttpQueryHeaders(request_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX)) return 0;
                if (status == 429) retryAfter = RetryAfterSeconds();
                if (notice_ && status==204) {
                    wchar_t receipt[16]{};
                    bytes=sizeof(receipt);
                    if (!WinHttpQueryHeaders(request_,WINHTTP_QUERY_CUSTOM,L"X-Kibo-Receipt",receipt,&bytes,
                            WINHTTP_NO_HEADER_INDEX) || std::wstring_view(receipt)!=L"stored") return 0;
                }
                if (!reading_ || status != 200) return status;
                DWORD length{};
                bytes = sizeof(length);
                if (WinHttpQueryHeaders(request_, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &length, &bytes, WINHTTP_NO_HEADER_INDEX) &&
                    (!length || length > maxReply)) return 0;
                if (!WinHttpReadData(request_, reply_.data(), maxReply + 1, nullptr)) return 0;
                return {};
            }
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
                const DWORD n = received_.load(std::memory_order_relaxed);
                if (!reading_ || n > maxReply - used_) return 0;
                if (!n) return used_ ? 200u : 0u;
                used_ += n;
                if (!WinHttpReadData(request_, reply_.data() + used_, maxReply + 1 - used_, nullptr)) return 0;
                return {};
            }
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: return 0;
            default: return {};
        }
    }
};

} // namespace skd_share
