#include "cabbird/platform_notice.hpp"
#include "cabbird/obfuscated_literal.hpp"
#include "cabbird/embedded_notice_payload.hpp"
#include <span>
namespace cabbird {
abc::NoticeSourceConfig CreateProductNoticeSource() {
    abc::NoticeSourceConfig source;
    source.remote_base_url = CABBIRD_TEXT("https://raw.githubusercontent.com/CabbirdAP/Cabbird/refs/heads/main/notices/");
    source.user_agent = CABBIRD_TEXT(L"Cabbird/1.0");
    source.embedded_payload = [](std::string_view locale) -> std::span<const std::uint8_t> {
        return locale == "zh-CN" ? std::span<const std::uint8_t>(detail::kEmbeddedBlobB)
            : locale == "zh-TW" ? std::span<const std::uint8_t>(detail::kEmbeddedBlobC)
            : std::span<const std::uint8_t>(detail::kEmbeddedBlobA);
    };
    return source;
}
}
