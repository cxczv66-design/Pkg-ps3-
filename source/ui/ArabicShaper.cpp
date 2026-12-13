#include "ui/ArabicShaper.hpp"

#include <algorithm>
#include <vector>

namespace omnilib::ui {

namespace {

enum class JoinType : std::uint8_t {
    None  = 0,
    Right = 1, // Connects only to previous character (e.g. ا د ذ ر ز و ة)
    Dual  = 2  // Connects both previous and next character
};

struct ArabicFormEntry {
    char32_t codepoint;
    char32_t isolated;
    char32_t finalForm;
    char32_t initialForm;
    char32_t medialForm;
    JoinType join;
};

constexpr ArabicFormEntry kArabicTable[] = {
    {0x0621, 0xFE80, 0xFE80, 0xFE80, 0xFE80, JoinType::None},  // Hamza ء
    {0x0622, 0xFE81, 0xFE82, 0xFE81, 0xFE82, JoinType::Right}, // Alef Madda آ
    {0x0623, 0xFE83, 0xFE84, 0xFE83, 0xFE84, JoinType::Right}, // Alef Hamza Above أ
    {0x0624, 0xFE85, 0xFE86, 0xFE85, 0xFE86, JoinType::Right}, // Waw Hamza ؤ
    {0x0625, 0xFE87, 0xFE88, 0xFE87, 0xFE88, JoinType::Right}, // Alef Hamza Below إ
    {0x0626, 0xFE89, 0xFE8A, 0xFE8B, 0xFE8C, JoinType::Dual},  // Yeh Hamza ئ
    {0x0627, 0xFE8D, 0xFE8E, 0xFE8D, 0xFE8E, JoinType::Right}, // Alef ا
    {0x0628, 0xFE8F, 0xFE90, 0xFE91, 0xFE92, JoinType::Dual},  // Beh ب
    {0x0629, 0xFE93, 0xFE94, 0xFE93, 0xFE94, JoinType::Right}, // Teh Marbuta ة
    {0x062A, 0xFE95, 0xFE96, 0xFE97, 0xFE98, JoinType::Dual},  // Teh ت
    {0x062B, 0xFE99, 0xFE9A, 0xFE9B, 0xFE9C, JoinType::Dual},  // Theh ث
    {0x062C, 0xFE9D, 0xFE9E, 0xFE9F, 0xFEA0, JoinType::Dual},  // Jeem ج
    {0x062D, 0xFEA1, 0xFEA2, 0xFEA3, 0xFEA4, JoinType::Dual},  // Hah ح
    {0x062E, 0xFEA5, 0xFEA6, 0xFEA7, 0xFEA8, JoinType::Dual},  // Khah خ
    {0x062F, 0xFEA9, 0xFEAA, 0xFEA9, 0xFEAA, JoinType::Right}, // Dal د
    {0x0630, 0xFEAB, 0xFEAC, 0xFEAB, 0xFEAC, JoinType::Right}, // Thal ذ
    {0x0631, 0xFEAD, 0xFEAE, 0xFEAD, 0xFEAE, JoinType::Right}, // Reh ر
    {0x0632, 0xFEAF, 0xFEB0, 0xFEAF, 0xFEB0, JoinType::Right}, // Zain ز
    {0x0633, 0xFEB1, 0xFEB2, 0xFEB3, 0xFEB4, JoinType::Dual},  // Seen س
    {0x0634, 0xFEB5, 0xFEB6, 0xFEB7, 0xFEB8, JoinType::Dual},  // Sheen ش
    {0x0635, 0xFEB9, 0xFEBA, 0xFEBB, 0xFEBC, JoinType::Dual},  // Sad ص
    {0x0636, 0xFEBD, 0xFEBE, 0xFEBF, 0xFEC0, JoinType::Dual},  // Dad ض
    {0x0637, 0xFEC1, 0xFEC2, 0xFEC3, 0xFEC4, JoinType::Dual},  // Tah ط
    {0x0638, 0xFEC5, 0xFEC6, 0xFEC7, 0xFEC8, JoinType::Dual},  // Zah ظ
    {0x0639, 0xFEC9, 0xFECA, 0xFECB, 0xFECC, JoinType::Dual},  // Ain ع
    {0x063A, 0xFECD, 0xFECE, 0xFECF, 0xFED0, JoinType::Dual},  // Ghain غ
    {0x0640, 0x0640, 0x0640, 0x0640, 0x0640, JoinType::Dual},  // Tatweel ـ
    {0x0641, 0xFED1, 0xFED2, 0xFED3, 0xFED4, JoinType::Dual},  // Feh ف
    {0x0642, 0xFED5, 0xFED6, 0xFED7, 0xFED8, JoinType::Dual},  // Qaf ق
    {0x0643, 0xFED9, 0xFEDA, 0xFEDB, 0xFEDC, JoinType::Dual},  // Kaf ك
    {0x0644, 0xFEDD, 0xFEDE, 0xFEDF, 0xFEE0, JoinType::Dual},  // Lam ل
    {0x0645, 0xFEE1, 0xFEE2, 0xFEE3, 0xFEE4, JoinType::Dual},  // Meem م
    {0x0646, 0xFEE5, 0xFEE6, 0xFEE7, 0xFEE8, JoinType::Dual},  // Noon ن
    {0x0647, 0xFEE9, 0xFEEA, 0xFEEB, 0xFEEC, JoinType::Dual},  // Heh ه
    {0x0648, 0xFEED, 0xFEEE, 0xFEED, 0xFEEE, JoinType::Right}, // Waw و
    {0x0649, 0xFEEF, 0xFEF0, 0xFEEF, 0xFEF0, JoinType::Right}, // Alef Maksura ى
    {0x064A, 0xFEF1, 0xFEF2, 0xFEF3, 0xFEF4, JoinType::Dual}   // Yeh ي
};

const ArabicFormEntry* findArabicForm(char32_t cp) noexcept {
    for (const auto& entry : kArabicTable) {
        if (entry.codepoint == cp) {
            return &entry;
        }
    }
    return nullptr;
}

bool isArabicDiacritic(char32_t cp) noexcept {
    return (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670;
}

bool isArabicCodepoint(char32_t cp) noexcept {
    return (cp >= 0x0600 && cp <= 0x06FF) ||
           (cp >= 0x0750 && cp <= 0x077F) ||
           (cp >= 0xFE70 && cp <= 0xFEFF);
}

bool isLtrStrongOrDigit(char32_t cp) noexcept {
    if ((cp >= U'A' && cp <= U'Z') ||
        (cp >= U'a' && cp <= U'z') ||
        (cp >= U'0' && cp <= U'9')) {
        return true;
    }
    // Extended Latin-1 letters
    return (cp >= 0x00C0 && cp <= 0x024F);
}

bool isNeutralOrCommonPunct(char32_t cp) noexcept {
    return cp == U' ' || cp == U'\t' || cp == U'.' || cp == U',' ||
           cp == U':' || cp == U'-' || cp == U'_' || cp == U'/' ||
           cp == U'(' || cp == U')' || cp == U'[' || cp == U']' ||
           cp == U'%' || cp == U'+' || cp == U'!' || cp == U'?';
}

char32_t mirrorBracket(char32_t cp) noexcept {
    switch (cp) {
        case U'(': return U')';
        case U')': return U'(';
        case U'[': return U']';
        case U']': return U'[';
        case U'{': return U'}';
        case U'}': return U'{';
        case U'<': return U'>';
        case U'>': return U'<';
        default:   return cp;
    }
}

char32_t lamAlefLigature(char32_t alefCp, bool connectPrev) noexcept {
    switch (alefCp) {
        case 0x0622: return connectPrev ? 0xFEF6 : 0xFEF5; // لآ
        case 0x0623: return connectPrev ? 0xFEF8 : 0xFEF7; // لأ
        case 0x0625: return connectPrev ? 0xFEFA : 0xFEF9; // لإ
        case 0x0627: return connectPrev ? 0xFEFC : 0xFEFB; // لا
        default:     return 0;
    }
}

std::u32string shapeUtf32(const std::u32string& input) {
    std::u32string out;
    out.reserve(input.size());

    auto findPrevBase = [&input](std::size_t idx) -> std::size_t {
        while (idx > 0) {
            --idx;
            if (!isArabicDiacritic(input[idx])) {
                return idx;
            }
        }
        return static_cast<std::size_t>(-1);
    };

    auto findNextBase = [&input](std::size_t idx) -> std::size_t {
        ++idx;
        while (idx < input.size()) {
            if (!isArabicDiacritic(input[idx])) {
                return idx;
            }
            ++idx;
        }
        return static_cast<std::size_t>(-1);
    };

    for (std::size_t i = 0; i < input.size(); ++i) {
        const char32_t cp = input[i];
        if (isArabicDiacritic(cp)) {
            out.push_back(cp);
            continue;
        }

        const ArabicFormEntry* cur = findArabicForm(cp);
        if (cur == nullptr) {
            out.push_back(cp);
            continue;
        }

        const std::size_t prevIdx = findPrevBase(i);
        const ArabicFormEntry* prevEntry = (prevIdx != static_cast<std::size_t>(-1))
            ? findArabicForm(input[prevIdx])
            : nullptr;
        const bool connectPrev = (prevEntry != nullptr && prevEntry->join == JoinType::Dual &&
                                  cur->join != JoinType::None);

        // Handle Lam-Alef ligature (ل + ا/أ/إ/آ)
        if (cp == 0x0644) {
            const std::size_t nextIdx = findNextBase(i);
            if (nextIdx != static_cast<std::size_t>(-1)) {
                const char32_t lig = lamAlefLigature(input[nextIdx], connectPrev);
                if (lig != 0) {
                    out.push_back(lig);
                    i = nextIdx; // Skip combined Alef (and intervening diacritics)
                    continue;
                }
            }
        }

        const std::size_t nextIdx = findNextBase(i);
        const ArabicFormEntry* nextEntry = (nextIdx != static_cast<std::size_t>(-1))
            ? findArabicForm(input[nextIdx])
            : nullptr;
        const bool connectNext = (cur->join == JoinType::Dual &&
                                  nextEntry != nullptr &&
                                  nextEntry->join != JoinType::None);

        if (connectPrev && connectNext) {
            out.push_back(cur->medialForm);
        } else if (connectPrev) {
            out.push_back(cur->finalForm);
        } else if (connectNext) {
            out.push_back(cur->initialForm);
        } else {
            out.push_back(cur->isolated);
        }
    }

    return out;
}

std::u32string reorderLineBidi(const std::u32string& shapedLine, bool baseRtl) {
    if (shapedLine.empty()) {
        return {};
    }

    enum class Dir : std::uint8_t { RTL, LTR };
    struct Run {
        Dir dir{Dir::RTL};
        std::u32string text;
    };

    const Dir defaultDir = baseRtl ? Dir::RTL : Dir::LTR;
    std::vector<Run> runs;

    auto classifyChar = [&](std::size_t idx) -> Dir {
        const char32_t cp = shapedLine[idx];
        if (isArabicCodepoint(cp)) {
            return Dir::RTL;
        }
        if (isLtrStrongOrDigit(cp)) {
            return Dir::LTR;
        }
        if (isNeutralOrCommonPunct(cp)) {
            // Attach punctuation/spaces between two LTR tokens to LTR (e.g. "256 MB", "v1.0", "OMNI00001")
            const bool prevLtr = (!runs.empty() && runs.back().dir == Dir::LTR);
            if (prevLtr) {
                for (std::size_t j = idx + 1; j < shapedLine.size(); ++j) {
                    if (isLtrStrongOrDigit(shapedLine[j])) {
                        return Dir::LTR;
                    }
                    if (isArabicCodepoint(shapedLine[j])) {
                        break;
                    }
                    if (!isNeutralOrCommonPunct(shapedLine[j])) {
                        break;
                    }
                }
            }
            return defaultDir;
        }
        return defaultDir;
    };

    for (std::size_t i = 0; i < shapedLine.size(); ++i) {
        const Dir d = classifyChar(i);
        if (runs.empty() || runs.back().dir != d) {
            runs.push_back(Run{d, {}});
        }
        runs.back().text.push_back(shapedLine[i]);
    }

    std::u32string visual;
    visual.reserve(shapedLine.size());

    if (baseRtl) {
        // Visual order for RTL line: iterate runs from end to start, reverse RTL runs
        for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
            if (it->dir == Dir::RTL) {
                for (auto chIt = it->text.rbegin(); chIt != it->text.rend(); ++chIt) {
                    visual.push_back(mirrorBracket(*chIt));
                }
            } else {
                visual.append(it->text);
            }
        }
    } else {
        // Visual order for LTR line: iterate runs left-to-right, reverse embedded RTL runs
        for (const auto& run : runs) {
            if (run.dir == Dir::RTL) {
                for (auto chIt = run.text.rbegin(); chIt != run.text.rend(); ++chIt) {
                    visual.push_back(mirrorBracket(*chIt));
                }
            } else {
                visual.append(run.text);
            }
        }
    }

    return visual;
}

} // namespace

std::u32string ArabicShaper::utf8ToUtf32(std::string_view utf8) {
    std::u32string out;
    out.reserve(utf8.size());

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
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3 < utf8.size()) {
            cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) |
                 (static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 1]) & 0x3FU) << 12U) |
                 (static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 2]) & 0x3FU) << 6U) |
                 static_cast<char32_t>(static_cast<unsigned char>(utf8[i + 3]) & 0x3FU);
            i += 4;
        } else {
            i += 1;
        }
        out.push_back(cp);
    }
    return out;
}

std::string ArabicShaper::utf32ToUtf8(const std::u32string& utf32) {
    std::string out;
    out.reserve(utf32.size() * 2U);

    for (char32_t cp : utf32) {
        if (cp <= 0x7FU) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFU) {
            out.push_back(static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else if (cp <= 0xFFFFU) {
            out.push_back(static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        }
    }
    return out;
}

bool ArabicShaper::containsArabic(std::string_view utf8Input) noexcept {
    const std::u32string u32 = utf8ToUtf32(utf8Input);
    for (char32_t cp : u32) {
        if (isArabicCodepoint(cp)) {
            return true;
        }
    }
    return false;
}

std::string ArabicShaper::shapeContextualUtf8(std::string_view utf8Input) {
    if (utf8Input.empty()) {
        return {};
    }
    const std::u32string decoded = utf8ToUtf32(utf8Input);
    return utf32ToUtf8(shapeUtf32(decoded));
}

std::string ArabicShaper::shapeAndReorderForRender(std::string_view utf8Input, bool baseRtl) {
    if (utf8Input.empty()) {
        return {};
    }

    const std::u32string decoded = utf8ToUtf32(utf8Input);
    bool hasArabic = false;
    for (char32_t cp : decoded) {
        if (isArabicCodepoint(cp)) {
            hasArabic = true;
            break;
        }
    }
    if (!hasArabic) {
        return std::string(utf8Input);
    }

    const std::u32string shaped = shapeUtf32(decoded);

    // Split by newlines and reorder each line individually
    std::u32string result;
    result.reserve(shaped.size());

    std::size_t start = 0;
    while (start <= shaped.size()) {
        const std::size_t nl = shaped.find(U'\n', start);
        const std::size_t len = (nl == std::u32string::npos) ? (shaped.size() - start) : (nl - start);
        const std::u32string line = shaped.substr(start, len);
        result.append(reorderLineBidi(line, baseRtl));
        if (nl == std::u32string::npos) {
            break;
        }
        result.push_back(U'\n');
        start = nl + 1U;
    }

    return utf32ToUtf8(result);
}

} // namespace omnilib::ui
