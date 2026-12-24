#include "cabbird/launcher/mod_download.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace cabbird::launcher {
namespace {

struct InternetCloser { void operator()(void* value) const noexcept { WinHttpCloseHandle(value); } };
struct FileCloser { void operator()(void* value) const noexcept { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); } };
using Internet = std::unique_ptr<void, InternetCloser>;
using File = std::unique_ptr<void, FileCloser>;
constexpr std::uint64_t kParallelMinimum = 2 * 1024 * 1024;
constexpr unsigned kConnections = 4;

bool Cancelled(ModDownloadProgress* progress, std::stop_token stop, const std::atomic<bool>* abort = nullptr) {
    return stop.stop_requested() || (progress && progress->cancel.load()) || (abort && abort->load());
}

std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!size) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), size)) return {};
    return result;
}

struct Address { std::wstring host, path; INTERNET_PORT port{}; bool secure{}; };
std::optional<Address> ParseAddress(const std::wstring& url) {
    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
        parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts) ||
            (parts.nScheme != INTERNET_SCHEME_HTTPS && parts.nScheme != INTERNET_SCHEME_HTTP) ||
            parts.dwUserNameLength || parts.dwPasswordLength) return std::nullopt;
    Address result;
    result.host.assign(parts.lpszHostName, parts.dwHostNameLength);
    result.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) result.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (result.path.empty()) result.path = L"/";
    result.port = parts.nPort;
    result.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    return result;
}

std::wstring Header(HINTERNET request, DWORD field) {
    DWORD bytes{};
    WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes > 64 * 1024) return {};
    std::vector<wchar_t> buffer((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t));
    if (!WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &bytes, WINHTTP_NO_HEADER_INDEX)) return {};
    return std::wstring(buffer.data());
}

std::optional<std::uint64_t> Number(std::wstring_view text) {
    if (text.empty()) return std::nullopt;
    std::uint64_t result{};
    for (const auto c : text) {
        if (c < L'0' || c > L'9' || result > (std::numeric_limits<std::uint64_t>::max() - (c - L'0')) / 10) return std::nullopt;
        result = result * 10 + (c - L'0');
    }
    return result;
}

struct ByteRange { std::uint64_t first{}, last{}, total{}; };
std::optional<ByteRange> ContentRange(HINTERNET request) {
    const auto value = Header(request, WINHTTP_QUERY_CONTENT_RANGE);
    if (!value.starts_with(L"bytes ")) return std::nullopt;
    const auto dash = value.find(L'-', 6), slash = value.find(L'/', 6);
    if (dash == std::wstring::npos || slash == std::wstring::npos || dash >= slash) return std::nullopt;
    const auto first = Number(std::wstring_view(value).substr(6, dash - 6));
    const auto last = Number(std::wstring_view(value).substr(dash + 1, slash - dash - 1));
    const auto total = Number(std::wstring_view(value).substr(slash + 1));
    if (!first || !last || !total || *first > *last || *last >= *total) return std::nullopt;
    return ByteRange{*first, *last, *total};
}

struct Response {
    Internet connection, request;
    DWORD status{};
    std::wstring final_url;
};

Response Open(HINTERNET session, const std::wstring& url, const std::wstring& extra_headers = {}) {
    Response result;
    const auto address = ParseAddress(url);
    if (!address) return result;
    result.connection.reset(WinHttpConnect(session, address->host.c_str(), address->port, 0));
    if (!result.connection) return result;
    result.request.reset(WinHttpOpenRequest(result.connection.get(), L"GET", address->path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, address->secure ? WINHTTP_FLAG_SECURE : 0));
    if (!result.request) return result;
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(result.request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects));
    const std::wstring headers = L"Accept: */*\r\nAccept-Encoding: identity\r\n" + extra_headers;
    if (!WinHttpSendRequest(result.request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(result.request.get(), nullptr)) return result;
    DWORD size = sizeof(result.status);
    if (!WinHttpQueryHeaders(result.request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &size, WINHTTP_NO_HEADER_INDEX)) return result;
    DWORD bytes{};
    WinHttpQueryOption(result.request.get(), WINHTTP_OPTION_URL, nullptr, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes > 64 * 1024) { result.status = 0; return result; }
    std::vector<wchar_t> final_url((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t));
    if (!WinHttpQueryOption(result.request.get(), WINHTTP_OPTION_URL, final_url.data(), &bytes)) { result.status = 0; return result; }
    result.final_url.assign(final_url.data());
    const auto final_address = ParseAddress(result.final_url);
    const auto encoding = Header(result.request.get(), WINHTTP_QUERY_CONTENT_ENCODING);
    if (!final_address || (address->secure && !final_address->secure) || (!encoding.empty() && encoding != L"identity")) result.status = 0;
    return result;
}

struct Validator { DWORD field{}; std::wstring value; };
Validator GetValidator(HINTERNET request) {
    const auto etag = Header(request, WINHTTP_QUERY_ETAG);
    if (!etag.empty()) {
        if (etag.size() >= 2 && etag.front() == L'"' && etag.back() == L'"') return {WINHTTP_QUERY_ETAG, etag};
        return {};
    }
    const auto modified = Header(request, WINHTTP_QUERY_LAST_MODIFIED);
    const auto date = Header(request, WINHTTP_QUERY_DATE);
    SYSTEMTIME modified_time{}, response_time{};
    FILETIME modified_file{}, response_file{};
    if (!modified.empty() && WinHttpTimeToSystemTime(modified.c_str(), &modified_time) &&
            WinHttpTimeToSystemTime(date.c_str(), &response_time) &&
            SystemTimeToFileTime(&modified_time, &modified_file) && SystemTimeToFileTime(&response_time, &response_file)) {
        ULARGE_INTEGER m{}, d{};
        m.LowPart = modified_file.dwLowDateTime; m.HighPart = modified_file.dwHighDateTime;
        d.LowPart = response_file.dwLowDateTime; d.HighPart = response_file.dwHighDateTime;
        // HTTP-date is a strong validator only when it predates Date by at least a minute.
        if (d.QuadPart >= m.QuadPart && d.QuadPart - m.QuadPart >= 60ULL * 10000000ULL)
            return {WINHTTP_QUERY_LAST_MODIFIED, modified};
    }
    return {};
}

bool ReadBody(HINTERNET request, HANDLE file, std::uint64_t expected, bool length_known,
    ModDownloadProgress* progress, std::stop_token stop, const std::atomic<bool>* abort = nullptr) {
    std::array<char, 128 * 1024> buffer;
    std::uint64_t received{};
    for (;;) {
        if (Cancelled(progress, stop, abort)) return false;
        DWORD count{};
        if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &count)) return false;
        if (!count) break;
        if (length_known && (received > expected || count > expected - received)) return false;
        DWORD written{};
        if (!WriteFile(file, buffer.data(), count, &written, nullptr) || written != count) return false;
        received += count;
        if (progress) progress->bytes.fetch_add(count);
    }
    return !Cancelled(progress, stop, abort) && received && (!length_known || received == expected);
}

File CreateOutput(const std::filesystem::path& path) {
    return File(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
}
bool ValidFile(const File& file) { return file && file.get() != INVALID_HANDLE_VALUE; }

bool Single(Response& response, const std::filesystem::path& destination, std::uint64_t expected_size,
    ModDownloadProgress* progress, std::stop_token stop) {
    if (response.status != HTTP_STATUS_OK || Cancelled(progress, stop)) return false;
    const auto declared = Number(Header(response.request.get(), WINHTTP_QUERY_CONTENT_LENGTH));
    if (declared && expected_size && *declared != expected_size) return false;
    const auto total = expected_size ? expected_size : declared.value_or(0);
    if (total > static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) return false;
    if (progress) { progress->bytes.store(0); progress->total.store(static_cast<long long>(total)); }
    auto file = CreateOutput(destination);
    return ValidFile(file) && ReadBody(response.request.get(), file.get(), total, total != 0, progress, stop);
}

bool Transfer(const std::wstring& url, const std::filesystem::path& destination,
    ModDownloadProgress* progress, const std::wstring& proxy, std::stop_token stop, std::uint64_t expected_size) {
    Internet session(WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) CabbirdLauncher/1.0",
        proxy.empty() ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
        proxy.empty() ? WINHTTP_NO_PROXY_NAME : proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || Cancelled(progress, stop)) return false;
    // Real CDN responses occasionally take more than eight seconds to start.
    WinHttpSetTimeouts(session.get(), 8000, 15000, 15000, 20000);
    DWORD connections = kConnections;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &connections, sizeof(connections));
    WinHttpSetOption(session.get(), WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER, &connections, sizeof(connections));
    // A second round trip costs more than parallelism can save for small MODs.
    if (expected_size && expected_size < kParallelMinimum) {
        auto response = Open(session.get(), url);
        return Single(response, destination, expected_size, progress, stop);
    }
    auto probe = Open(session.get(), url, L"Range: bytes=0-0\r\n");
    if (probe.status == HTTP_STATUS_OK) return Single(probe, destination, expected_size, progress, stop);
    if (probe.status != HTTP_STATUS_PARTIAL_CONTENT || Cancelled(progress, stop)) return false;
    const auto range = ContentRange(probe.request.get());
    if (!range || range->first != 0 || range->last != 0 ||
            (expected_size && range->total != expected_size) ||
            range->total > static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) return false;
    const auto final_url = probe.final_url;
    const auto validator = GetValidator(probe.request.get());
    // Read the probe to EOF as well; a misleading range header is not proof of range support.
    std::array<char, 2> byte{}; DWORD count{};
    if (!WinHttpReadData(probe.request.get(), byte.data(), static_cast<DWORD>(byte.size()), &count) || count != 1 ||
            !WinHttpReadData(probe.request.get(), byte.data(), static_cast<DWORD>(byte.size()), &count) || count != 0) return false;
    probe.request.reset(); probe.connection.reset();
    if (range->total < kParallelMinimum || validator.value.empty()) {
        auto response = Open(session.get(), final_url);
        return Single(response, destination, range->total, progress, stop);
    }
    if (progress) { progress->bytes.store(0); progress->total.store(static_cast<long long>(range->total)); }
    auto file = CreateOutput(destination);
    if (!ValidFile(file)) return false;
    LARGE_INTEGER size{}; size.QuadPart = static_cast<LONGLONG>(range->total);
    if (!SetFilePointerEx(file.get(), size, nullptr, FILE_BEGIN) || !SetEndOfFile(file.get())) return false;
    file.reset();
    std::atomic<bool> abort{}, no_ranges{}, hard_failure{};
    std::array<bool, kConnections> complete{};
    {
        std::vector<std::jthread> workers;
        for (unsigned index = 0; index < kConnections; ++index) {
            workers.emplace_back([&, index] {
              try {
                const auto boundary = [&](unsigned part) { return range->total / kConnections * part +
                    range->total % kConnections * part / kConnections; };
                const auto first = boundary(index);
                const auto last = boundary(index + 1) - 1;
                if (Cancelled(progress, stop, &abort)) return;
                const auto headers = L"Range: bytes=" + std::to_wstring(first) + L"-" + std::to_wstring(last) +
                    L"\r\nIf-Range: " + validator.value + L"\r\n";
                auto response = Open(session.get(), final_url, headers);
                if (response.status == HTTP_STATUS_OK) { no_ranges.store(true); abort.store(true); return; }
                const auto actual = ContentRange(response.request.get());
                if (response.status != HTTP_STATUS_PARTIAL_CONTENT || !actual || actual->first != first || actual->last != last ||
                        actual->total != range->total || Header(response.request.get(), validator.field) != validator.value) {
                    hard_failure.store(true); abort.store(true); return;
                }
                File part(CreateFileW(destination.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                LARGE_INTEGER offset{}; offset.QuadPart = static_cast<LONGLONG>(first);
                if (!ValidFile(part) || !SetFilePointerEx(part.get(), offset, nullptr, FILE_BEGIN)) {
                    hard_failure.store(true); abort.store(true); return;
                }
                if (!ReadBody(response.request.get(), part.get(), last - first + 1, true, progress, stop, &abort)) {
                    if (!abort.load()) hard_failure.store(true);
                    abort.store(true); return;
                }
                complete[index] = true;
              } catch (...) { hard_failure.store(true); abort.store(true); }
            });
        }
    } // jthread joins before any file is replaced or removed.
    if (Cancelled(progress, stop)) return false;
    if (std::ranges::all_of(complete, [](bool value) { return value; })) return true;
    // Some servers honor only the initial small Range. Use one ordinary stream,
    // never a fallback after rate limiting, changed validators or malformed ranges.
    if (no_ranges.load() && !hard_failure.load()) {
        auto response = Open(session.get(), final_url);
        return Single(response, destination, range->total, progress, stop);
    }
    return false;
}

} // namespace

bool DownloadModArchive(const std::string& url, const std::filesystem::path& destination,
    ModDownloadProgress* progress, const std::wstring& proxy, std::stop_token stop, std::uint64_t expected_size) {
    bool result{};
    try {
        if (progress) { progress->bytes.store(0); progress->total.store(static_cast<long long>(expected_size)); }
        const auto wide = Wide(url);
        const auto address = ParseAddress(wide);
        if (address && (address->secure || address->host == L"localhost" || address->host == L"127.0.0.1") &&
                expected_size <= static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) {
            if (!destination.parent_path().empty()) std::filesystem::create_directories(destination.parent_path());
            result = Transfer(wide, destination, progress, proxy, stop, expected_size);
        }
    } catch (...) { result = false; }
    if (!result) { std::error_code ignored; std::filesystem::remove(destination, ignored); }
    return result;
}

} // namespace cabbird::launcher
