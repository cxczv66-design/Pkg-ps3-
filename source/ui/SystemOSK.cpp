#include "ui/SystemOSK.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cstring>

#ifdef __lv2ppu__
#include <sys/memory.h>
#include <sysutil/osk.h>
#include <sysutil/sysutil.h>
#endif

namespace omnilib::ui {

namespace {

constexpr const char* kOskTag = "SystemOSK";

const std::vector<std::vector<std::string>>& gridEnLower() {
    static const std::vector<std::vector<std::string>> g = {
        {"1","2","3","4","5","6","7","8","9","0"},
        {"q","w","e","r","t","y","u","i","o","p"},
        {"a","s","d","f","g","h","j","k","l","-"},
        {"z","x","c","v","b","n","m",".","/",":"}
    };
    return g;
}

const std::vector<std::vector<std::string>>& gridEnUpper() {
    static const std::vector<std::vector<std::string>> g = {
        {"1","2","3","4","5","6","7","8","9","0"},
        {"Q","W","E","R","T","Y","U","I","O","P"},
        {"A","S","D","F","G","H","J","K","L","_"},
        {"Z","X","C","V","B","N","M",".","/",":"}
    };
    return g;
}

const std::vector<std::vector<std::string>>& gridSymbols() {
    static const std::vector<std::vector<std::string>> g = {
        {"!","@","#","$","%","^","&","*","(",")"},
        {"https://","http://",".json",".pkg","?","=","~","+","-","_"},
        {":","/","\\",".","\"","'","<",">","[","]"},
        {",",";","|","{","}","`","127.0.0.1","localhost",".com",".org"}
    };
    return g;
}

const std::vector<std::vector<std::string>>& gridArabic() {
    static const std::vector<std::vector<std::string>> g = {
        {"ض","ص","ث","ق","ف","غ","ع","ه","خ","ح"},
        {"ش","س","ي","ب","ل","ا","ت","ن","م","ك"},
        {"ئ","ء","ؤ","ر","لا","ى","ة","و","ز","ظ"},
        {"ج","د","ذ","ط","أ","إ","آ","0","1","2"}
    };
    return g;
}

void popLastUtf8Codepoint(std::string& s) {
    if (s.empty()) {
        return;
    }
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0U) == 0x80U) {
        s.pop_back();
    }
    if (!s.empty()) {
        s.pop_back();
    }
}

} // namespace

SystemOSK::~SystemOSK() {
    cancel();
}

std::u16string SystemOSK::utf8ToUtf16(const std::string& utf8) {
    std::u16string out;
    out.reserve(utf8.size() + 1U);
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        char32_t cp = U'?';
        if (b0 < 0x80U) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0U) == 0xC0U && i + 1 < utf8.size()) {
            cp = (static_cast<char32_t>(b0 & 0x1FU) << 6U) |
                 static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 1]) & 0x3FU);
            i += 2;
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2 < utf8.size()) {
            cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) |
                 (static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 1]) & 0x3FU) << 6U) |
                 static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 2]) & 0x3FU);
            i += 3;
        } else {
            i += 1;
        }
        out.push_back(static_cast<char16_t>(cp <= 0xFFFFU ? cp : U'?'));
    }
    out.push_back(u'\0');
    return out;
}

std::string SystemOSK::utf16ToUtf8(const std::uint16_t* utf16, std::size_t maxUnits) {
    if (utf16 == nullptr) {
        return {};
    }
    std::string out;
    for (std::size_t i = 0; i < maxUnits; ++i) {
        const std::uint16_t ch = utf16[i];
        if (ch == 0) {
            break;
        }
        if (ch <= 0x7FU) {
            out.push_back(static_cast<char>(ch));
        } else if (ch <= 0x7FFU) {
            out.push_back(static_cast<char>(0xC0U | ((ch >> 6U) & 0x1FU)));
            out.push_back(static_cast<char>(0x80U | (ch & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xE0U | ((ch >> 12U) & 0x0FU)));
            out.push_back(static_cast<char>(0x80U | ((ch >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (ch & 0x3FU)));
        }
    }
    return out;
}

bool SystemOSK::open(const std::string& promptTitle,
                     const std::string& initialText,
                     CompletionCallback onComplete,
                     bool preferNativePs3Osk) {
    if (m_active) {
        cancel();
    }

    m_title    = promptTitle;
    m_buffer   = initialText;
    m_callback = std::move(onComplete);
    m_cursorRow = 0;
    m_cursorCol = 0;
    m_active   = true;

#ifdef __lv2ppu__
    if (preferNativePs3Osk) {
        if (!m_memContainerAllocated) {
            if (sysMemContainerCreate(&m_memContainer, 4U * 1024U * 1024U) == 0) {
                m_memContainerAllocated = true;
            }
        }
        if (m_memContainerAllocated) {
            const std::u16string title16 = utf8ToUtf16(m_title);
            const std::u16string init16  = utf8ToUtf16(m_buffer);
            m_nativeOutBuf.assign(kMaxInputChars + 1U, 0);

            oskInputFieldInfo fieldInfo{};
            fieldInfo.message = reinterpret_cast<const u16*>(title16.c_str());
            fieldInfo.startText = reinterpret_cast<const u16*>(init16.c_str());
            fieldInfo.maxLength = static_cast<u32>(kMaxInputChars);

            oskParam param{};
            param.allowedPanels = OSK_PANEL_TYPE_DEFAULT;
            param.firstViewPanel = OSK_PANEL_TYPE_ALPHABET;
            param.controlPoint.x = 0.0f;
            param.controlPoint.y = 0.0f;
            param.prohibitFlags = 0;

            oskSetInitialInputDevice(OSK_DEVICE_PAD);
            oskSetKeyLayoutOption(OSK_10KEY_PANEL | OSK_FULLKEY_PANEL);
            if (oskLoadAsync(m_memContainer, &param, &fieldInfo) == 0) {
                m_usingFallback = false;
                OMNI_LOG_INFO(kOskTag, "Opened PS3 native OSK: %s", m_title.c_str());
                return true;
            }
            OMNI_LOG_WARN(kOskTag, "oskLoadAsync failed; falling back to built-in UI keyboard");
        }
    }
#else
    (void)preferNativePs3Osk;
#endif

    m_usingFallback = true;
    OMNI_LOG_INFO(kOskTag, "Opened built-in fallback OSK: %s", m_title.c_str());
    return true;
}

void SystemOSK::cancel() {
    if (!m_active) {
        return;
    }
#ifdef __lv2ppu__
    if (!m_usingFallback) {
        oskAbort();
        if (m_memContainerAllocated) {
            sysMemContainerDestroy(m_memContainer);
            m_memContainerAllocated = false;
        }
    }
#endif
    finishSession(false, m_buffer);
}

void SystemOSK::update() {
    if (!m_active || m_usingFallback) {
        return;
    }
#ifdef __lv2ppu__
    sysUtilCheckCallback();
    oskCallbackReturnParam outParam{};
    outParam.result = OSK_OK;
    outParam.numCharsResultString = static_cast<u32>(m_nativeOutBuf.size());
    outParam.pResultString = reinterpret_cast<u16*>(m_nativeOutBuf.data());

    if (oskUnloadAsyncResult(&outParam) == 0) {
        if (m_memContainerAllocated) {
            sysMemContainerDestroy(m_memContainer);
            m_memContainerAllocated = false;
        }
        const bool confirmed = (outParam.result == OSK_OK);
        const std::string utf8 = confirmed
            ? utf16ToUtf8(m_nativeOutBuf.data(), m_nativeOutBuf.size())
            : m_buffer;
        finishSession(confirmed, utf8);
    }
#endif
}

const std::vector<std::vector<std::string>>& SystemOSK::activeKeyGrid() const {
    switch (m_layout) {
        case OskLayoutMode::EnglishUpper: return gridEnUpper();
        case OskLayoutMode::UrlSymbols:   return gridSymbols();
        case OskLayoutMode::Arabic:       return gridArabic();
        case OskLayoutMode::EnglishLower:
        default:                          return gridEnLower();
    }
}

void SystemOSK::moveCursor(int deltaRow, int deltaCol) noexcept {
    const auto& grid = activeKeyGrid();
    if (grid.empty()) {
        return;
    }
    const int rows = static_cast<int>(grid.size());
    m_cursorRow = (m_cursorRow + deltaRow + rows) % rows;
    const int cols = static_cast<int>(grid[static_cast<std::size_t>(m_cursorRow)].size());
    if (cols > 0) {
        m_cursorCol = (m_cursorCol + deltaCol + cols) % cols;
    }
}

void SystemOSK::pressSelectedKey() {
    if (!m_active) {
        return;
    }
    const auto& grid = activeKeyGrid();
    if (m_cursorRow >= 0 && m_cursorRow < static_cast<int>(grid.size())) {
        const auto& row = grid[static_cast<std::size_t>(m_cursorRow)];
        if (m_cursorCol >= 0 && m_cursorCol < static_cast<int>(row.size())) {
            const std::string& token = row[static_cast<std::size_t>(m_cursorCol)];
            if (m_buffer.size() + token.size() <= kMaxInputChars) {
                m_buffer += token;
            }
        }
    }
}

void SystemOSK::backspace() {
    if (m_active) {
        popLastUtf8Codepoint(m_buffer);
    }
}

void SystemOSK::insertSpace() {
    if (m_active && m_buffer.size() + 1U <= kMaxInputChars) {
        m_buffer.push_back(' ');
    }
}

void SystemOSK::cycleLayout() noexcept {
    const std::uint8_t next = (static_cast<std::uint8_t>(m_layout) + 1U) % 4U;
    m_layout = static_cast<OskLayoutMode>(next);
    m_cursorRow = 0;
    m_cursorCol = 0;
}

void SystemOSK::confirmFallback() {
    if (!m_active) {
        return;
    }
    finishSession(true, m_buffer);
}

void SystemOSK::finishSession(bool confirmed, std::string finalText) {
    m_active = false;
    m_usingFallback = false;
    OskSessionResult res;
    res.completed = true;
    res.confirmed = confirmed;
    res.text      = std::move(finalText);
    CompletionCallback cb = std::move(m_callback);
    m_callback = nullptr;
    if (cb) {
        cb(res);
    }
}

} // namespace omnilib::ui
