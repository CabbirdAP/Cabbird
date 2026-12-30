// SPDX-License-Identifier: AGPL-3.0-only
// Text clipboard support adapted from Stars426 (#382).
#pragma once
#include <windows.h>
#include <string_view>

namespace cabbird::plugins {
inline bool CopyClipboardUtf8(std::string_view utf8) noexcept {
    if (utf8.empty() || utf8.size() > 0x7FFFFFFFu) return false;
    try {
        const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (length <= 0) return false;
        HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, (static_cast<std::size_t>(length) + 1u) * sizeof(wchar_t));
        if (!block) return false;
        auto* wide = static_cast<wchar_t*>(GlobalLock(block));
        if (!wide) { GlobalFree(block); return false; }
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide, length);
        wide[length] = L'\0';
        GlobalUnlock(block);
        if (!OpenClipboard(nullptr)) { GlobalFree(block); return false; }
        if (!EmptyClipboard()) { CloseClipboard(); GlobalFree(block); return false; }
        if (!SetClipboardData(CF_UNICODETEXT, block)) {
            CloseClipboard();
            GlobalFree(block);
            return false;
        }
        CloseClipboard();
        return true;
    } catch (...) { return false; }
}

} // namespace cabbird::plugins
