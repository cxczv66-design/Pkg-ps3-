#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace omnilib::fs {

struct TextEditorMetadata {
    std::string file_path;
    std::size_t total_lines{0};
    std::uint64_t file_size_bytes{0};
    std::size_t window_start_line{0};
    std::size_t window_line_count{0};
    bool dirty{false};
    bool uses_crlf{false};
};

class TextEditor final {
public:
    static constexpr std::size_t kIoChunkBytes   = 64ULL * 1024ULL; // 64 KB PS3 read/write cap
    static constexpr std::size_t kDefaultPageSize = 48;             // Fits cleanly on 720p/1080p XMB view

    TextEditor() = default;
    ~TextEditor() = default;

    static bool isSupportedExtension(const std::string& filePath) noexcept;

    bool openFile(const std::string& filePath);
    void close();

    // Windowed loading for 256MB XDR RAM safety
    std::vector<std::string> loadPage(std::size_t startLine, std::size_t maxLines = kDefaultPageSize);
    bool getLine(std::size_t lineIndex, std::string& outLine) const;

    // Line editing operations (suitable for DualShock 3 + OSK line-by-line editing)
    bool setLine(std::size_t lineIndex, const std::string& newText);
    bool insertLine(std::size_t lineIndex, const std::string& text);
    bool deleteLine(std::size_t lineIndex);

    bool save();
    bool saveAs(const std::string& targetPath);

    TextEditorMetadata getMetadata() const;
    bool isOpen() const noexcept { return m_open; }
    bool isDirty() const noexcept { return m_dirty; }
    std::size_t lineCount() const noexcept { return m_lines.size(); }
    const std::string& lastError() const noexcept { return m_lastError; }

private:
    struct LineSlot {
        std::uint64_t fileOffset{0};
        std::uint32_t byteLength{0};
        bool modified{false};
        std::string text;
    };

    bool readOriginalSlice(std::uint64_t offset, std::uint32_t length, std::string& outText) const;

    std::string m_filePath;
    std::vector<LineSlot> m_lines;
    std::uint64_t m_fileSizeBytes{0};
    std::size_t m_windowStart{0};
    std::size_t m_windowCount{0};
    bool m_usesCrlf{false};
    bool m_open{false};
    bool m_dirty{false};
    std::string m_lastError;
};

} // namespace omnilib::fs
