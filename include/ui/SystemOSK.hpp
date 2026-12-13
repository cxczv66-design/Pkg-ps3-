#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace omnilib::ui {

enum class OskLayoutMode : std::uint8_t {
    EnglishLower = 0,
    EnglishUpper = 1,
    UrlSymbols   = 2,
    Arabic       = 3
};

struct OskSessionResult {
    bool completed{false};
    bool confirmed{false};
    std::string text;
};

class SystemOSK final {
public:
    using CompletionCallback = std::function<void(const OskSessionResult&)>;

    static constexpr std::size_t kMaxInputChars = 256;

    SystemOSK() = default;
    ~SystemOSK();

    SystemOSK(const SystemOSK&) = delete;
    SystemOSK& operator=(const SystemOSK&) = delete;

    // Launches PS3 native sysutil OSK on __lv2ppu__ (with automatic fallback to built-in UI keyboard)
    bool open(const std::string& promptTitle,
              const std::string& initialText,
              CompletionCallback onComplete,
              bool preferNativePs3Osk = true);

    void cancel();
    void update();

    // Built-in Graphical Fallback Keyboard Navigation (DualShock 3 D-Pad / Cross / Square / Start)
    bool isActive() const noexcept { return m_active; }
    bool isUsingFallbackUi() const noexcept { return m_active && m_usingFallback; }

    void moveCursor(int deltaRow, int deltaCol) noexcept;
    void pressSelectedKey();
    void backspace();
    void insertSpace();
    void cycleLayout() noexcept;
    void confirmFallback();

    const std::string& promptTitle() const noexcept { return m_title; }
    const std::string& currentText() const noexcept { return m_buffer; }
    OskLayoutMode layoutMode() const noexcept { return m_layout; }
    int cursorRow() const noexcept { return m_cursorRow; }
    int cursorCol() const noexcept { return m_cursorCol; }
    const std::vector<std::vector<std::string>>& activeKeyGrid() const;

    static std::u16string utf8ToUtf16(const std::string& utf8);
    static std::string utf16ToUtf8(const std::uint16_t* utf16, std::size_t maxUnits);

private:
    void finishSession(bool confirmed, std::string finalText);

    bool m_active{false};
    bool m_usingFallback{false};
    std::string m_title;
    std::string m_buffer;
    CompletionCallback m_callback;

    OskLayoutMode m_layout{OskLayoutMode::EnglishLower};
    int m_cursorRow{0};
    int m_cursorCol{0};

#ifdef __lv2ppu__
    std::uint32_t m_memContainer{0};
    bool m_memContainerAllocated{false};
    std::vector<std::uint16_t> m_nativeOutBuf;
#endif
};

} // namespace omnilib::ui
