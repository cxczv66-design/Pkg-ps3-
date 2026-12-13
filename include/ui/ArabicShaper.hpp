#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace omnilib::ui {

class ArabicShaper final {
public:
    // Converts UTF-8 Arabic text into Presentation Forms-B contextual glyphs
    // (Isolated, Initial, Medial, Final + Lam-Alef ligatures) without reordering.
    static std::string shapeContextualUtf8(std::string_view utf8Input);

    // Performs contextual shaping + bidirectional RTL reordering (keeping LTR runs & digits intact)
    // ready for direct rendering with SDL2_ttf / FreeType.
    static std::string shapeAndReorderForRender(std::string_view utf8Input, bool baseRtl = true);

    static bool containsArabic(std::string_view utf8Input) noexcept;
    static std::u32string utf8ToUtf32(std::string_view utf8);
    static std::string utf32ToUtf8(const std::u32string& utf32);
};

} // namespace omnilib::ui
