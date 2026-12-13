#include "fs/TextEditor.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kEditorTag = "TextEditor";

std::string toLowerExtension(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of('/');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return {};
    }
    std::string ext = path.substr(dot + 1);
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

} // namespace

bool TextEditor::isSupportedExtension(const std::string& filePath) noexcept {
    const std::string ext = toLowerExtension(filePath);
    return ext == "txt" ||
           ext == "json" ||
           ext == "xml" ||
           ext == "cfg" ||
           ext == "ini" ||
           ext == "log";
}

bool TextEditor::openFile(const std::string& filePath) {
    const std::string pathCopy = filePath;
    close();
    if (pathCopy.empty()) {
        m_lastError = "Empty file path";
        return false;
    }

    std::vector<std::uint8_t> chunk(kIoChunkBytes);
    std::uint64_t fileSize = 0;

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(pathCopy.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) {
        m_lastError = "Cannot stat file: " + pathCopy;
        return false;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);

    s32 fd = -1;
    if (sysFsOpen(pathCopy.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        m_lastError = "Cannot open file: " + pathCopy;
        return false;
    }
#else
    struct stat st{};
    if (stat(pathCopy.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) {
        m_lastError = "Cannot stat file: " + pathCopy;
        return false;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);

    FILE* fp = std::fopen(pathCopy.c_str(), "rb");
    if (fp == nullptr) {
        m_lastError = "Cannot open file: " + pathCopy;
        return false;
    }
#endif

    std::uint64_t offset = 0;
    std::uint64_t currentLineStart = 0;
    bool prevWasCr = false;
    bool crlfDetected = false;
    bool lastCharWasNewline = false;

    while (true) {
        std::size_t got = 0;
#ifdef __lv2ppu__
        u64 readBytes = 0;
        if (sysFsRead(fd, chunk.data(), static_cast<u64>(chunk.size()), &readBytes) != 0) {
            sysFsClose(fd);
            m_lastError = "Read error while indexing file";
            return false;
        }
        got = static_cast<std::size_t>(readBytes);
#else
        got = std::fread(chunk.data(), 1, chunk.size(), fp);
        if (got == 0 && std::ferror(fp) != 0) {
            std::fclose(fp);
            m_lastError = "Read error while indexing file";
            return false;
        }
#endif
        if (got == 0) {
            break;
        }

        for (std::size_t i = 0; i < got; ++i) {
            const char ch = static_cast<char>(chunk[i]);
            const std::uint64_t absPos = offset + i;

            if (ch == '\n') {
                std::uint64_t rawEnd = absPos;
                if (prevWasCr && rawEnd > currentLineStart) {
                    --rawEnd;
                    crlfDetected = true;
                }
                LineSlot slot;
                slot.fileOffset = currentLineStart;
                slot.byteLength = static_cast<std::uint32_t>(rawEnd - currentLineStart);
                m_lines.push_back(std::move(slot));

                currentLineStart = absPos + 1;
                lastCharWasNewline = true;
            } else {
                lastCharWasNewline = false;
            }
            prevWasCr = (ch == '\r');
        }
        offset += got;
    }

#ifdef __lv2ppu__
    sysFsClose(fd);
#else
    std::fclose(fp);
#endif

    // Trailing non-empty line without trailing '\n', or empty file gets 1 empty line
    if (fileSize == 0 || !lastCharWasNewline) {
        LineSlot tail;
        tail.fileOffset = currentLineStart;
        tail.byteLength = (fileSize > currentLineStart)
            ? static_cast<std::uint32_t>(fileSize - currentLineStart)
            : 0U;
        if (prevWasCr && tail.byteLength > 0) {
            --tail.byteLength;
        }
        m_lines.push_back(std::move(tail));
    }

    m_filePath = pathCopy;
    m_fileSizeBytes = fileSize;
    m_usesCrlf = crlfDetected;
    m_open = true;
    m_dirty = false;
    m_windowStart = 0;
    m_windowCount = 0;
    m_lastError.clear();

    OMNI_LOG_INFO(kEditorTag, "Indexed %zu lines (%llu bytes) from %s",
                  m_lines.size(),
                  static_cast<unsigned long long>(m_fileSizeBytes),
                  m_filePath.c_str());
    return true;
}

void TextEditor::close() {
    m_filePath.clear();
    m_lines.clear();
    m_fileSizeBytes = 0;
    m_windowStart = 0;
    m_windowCount = 0;
    m_usesCrlf = false;
    m_open = false;
    m_dirty = false;
    m_lastError.clear();
}

bool TextEditor::readOriginalSlice(std::uint64_t offset, std::uint32_t length, std::string& outText) const {
    outText.clear();
    if (length == 0) {
        return true;
    }
    if (m_filePath.empty()) {
        return false;
    }

    outText.resize(length);

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(m_filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        outText.clear();
        return false;
    }
    u64 actualPos = 0;
    if (sysFsLseek(fd, static_cast<s64>(offset), SEEK_SET, &actualPos) != 0) {
        sysFsClose(fd);
        outText.clear();
        return false;
    }
    u64 totalRead = 0;
    while (totalRead < length) {
        u64 chunk = 0;
        if (sysFsRead(fd, &outText[totalRead], length - totalRead, &chunk) != 0 || chunk == 0) {
            break;
        }
        totalRead += chunk;
    }
    sysFsClose(fd);
    if (totalRead != length) {
        outText.clear();
        return false;
    }
    return true;
#else
    FILE* fp = std::fopen(m_filePath.c_str(), "rb");
    if (fp == nullptr) {
        outText.clear();
        return false;
    }
    if (std::fseek(fp, static_cast<long>(offset), SEEK_SET) != 0) {
        std::fclose(fp);
        outText.clear();
        return false;
    }
    const std::size_t got = std::fread(&outText[0], 1, length, fp);
    std::fclose(fp);
    if (got != length) {
        outText.clear();
        return false;
    }
    return true;
#endif
}

std::vector<std::string> TextEditor::loadPage(std::size_t startLine, std::size_t maxLines) {
    std::vector<std::string> result;
    if (!m_open || m_lines.empty() || startLine >= m_lines.size() || maxLines == 0) {
        m_windowStart = 0;
        m_windowCount = 0;
        return result;
    }

    const std::size_t endLine = std::min(m_lines.size(), startLine + maxLines);
    result.reserve(endLine - startLine);

#ifdef __lv2ppu__
    s32 fd = -1;
    bool hasDiskFile = (!m_filePath.empty() && sysFsOpen(m_filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) == 0);
#else
    FILE* fp = !m_filePath.empty() ? std::fopen(m_filePath.c_str(), "rb") : nullptr;
#endif

    for (std::size_t i = startLine; i < endLine; ++i) {
        const LineSlot& slot = m_lines[i];
        if (slot.modified) {
            result.push_back(slot.text);
            continue;
        }

        std::string lineText;
        if (slot.byteLength > 0) {
            lineText.resize(slot.byteLength);
#ifdef __lv2ppu__
            if (hasDiskFile) {
                u64 pos = 0;
                sysFsLseek(fd, static_cast<s64>(slot.fileOffset), SEEK_SET, &pos);
                u64 totalRead = 0;
                while (totalRead < slot.byteLength) {
                    u64 chunk = 0;
                    if (sysFsRead(fd, &lineText[totalRead], slot.byteLength - totalRead, &chunk) != 0 || chunk == 0) {
                        break;
                    }
                    totalRead += chunk;
                }
                lineText.resize(static_cast<std::size_t>(totalRead));
            }
#else
            if (fp != nullptr && std::fseek(fp, static_cast<long>(slot.fileOffset), SEEK_SET) == 0) {
                const std::size_t got = std::fread(&lineText[0], 1, slot.byteLength, fp);
                lineText.resize(got);
            }
#endif
        }
        result.push_back(std::move(lineText));
    }

#ifdef __lv2ppu__
    if (hasDiskFile) {
        sysFsClose(fd);
    }
#else
    if (fp != nullptr) {
        std::fclose(fp);
    }
#endif

    m_windowStart = startLine;
    m_windowCount = result.size();
    return result;
}

bool TextEditor::getLine(std::size_t lineIndex, std::string& outLine) const {
    if (!m_open || lineIndex >= m_lines.size()) {
        return false;
    }
    const LineSlot& slot = m_lines[lineIndex];
    if (slot.modified) {
        outLine = slot.text;
        return true;
    }
    return readOriginalSlice(slot.fileOffset, slot.byteLength, outLine);
}

bool TextEditor::setLine(std::size_t lineIndex, const std::string& newText) {
    if (!m_open || lineIndex >= m_lines.size()) {
        return false;
    }
    m_lines[lineIndex].modified = true;
    m_lines[lineIndex].text = newText;
    m_dirty = true;
    return true;
}

bool TextEditor::insertLine(std::size_t lineIndex, const std::string& text) {
    if (!m_open || lineIndex > m_lines.size()) {
        return false;
    }
    LineSlot added;
    added.modified = true;
    added.text = text;
    m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(lineIndex), std::move(added));
    m_dirty = true;
    return true;
}

bool TextEditor::deleteLine(std::size_t lineIndex) {
    if (!m_open || lineIndex >= m_lines.size()) {
        return false;
    }
    m_lines.erase(m_lines.begin() + static_cast<std::ptrdiff_t>(lineIndex));
    if (m_lines.empty()) {
        LineSlot emptySlot;
        emptySlot.modified = true;
        m_lines.push_back(std::move(emptySlot));
    }
    m_dirty = true;
    return true;
}

bool TextEditor::save() {
    if (!m_open || m_filePath.empty()) {
        m_lastError = "No open file to save";
        return false;
    }
    const std::string pathCopy = m_filePath;
    return saveAs(pathCopy);
}

bool TextEditor::saveAs(const std::string& targetPath) {
    if (!m_open || targetPath.empty()) {
        m_lastError = "Invalid target save path";
        return false;
    }

    const std::string targetCopy = targetPath;
    const std::string tmpPath = targetCopy + ".tmp";
    const std::string lineEnding = m_usesCrlf ? "\r\n" : "\n";

#ifdef __lv2ppu__
    s32 srcFd = -1;
    const bool hasSrc = (!m_filePath.empty() && sysFsOpen(m_filePath.c_str(), SYS_O_RDONLY, &srcFd, nullptr, 0) == 0);
    s32 outFd = -1;
    if (sysFsOpen(tmpPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &outFd, nullptr, 0) != 0) {
        if (hasSrc) sysFsClose(srcFd);
        m_lastError = "Cannot open temp save file: " + tmpPath;
        return false;
    }
    auto writeOut = [&](const char* data, std::size_t len) -> bool {
        std::size_t written = 0;
        while (written < len) {
            u64 chunk = 0;
            if (sysFsWrite(outFd, data + written, static_cast<u64>(len - written), &chunk) != 0 || chunk == 0) {
                return false;
            }
            written += static_cast<std::size_t>(chunk);
        }
        return true;
    };
#else
    FILE* srcFp = !m_filePath.empty() ? std::fopen(m_filePath.c_str(), "rb") : nullptr;
    FILE* outFp = std::fopen(tmpPath.c_str(), "wb");
    if (outFp == nullptr) {
        if (srcFp != nullptr) std::fclose(srcFp);
        m_lastError = "Cannot open temp save file: " + tmpPath;
        return false;
    }
    auto writeOut = [&](const char* data, std::size_t len) -> bool {
        return len == 0 || std::fwrite(data, 1, len, outFp) == len;
    };
#endif

    std::string scratch;
    bool ok = true;

    for (std::size_t i = 0; i < m_lines.size(); ++i) {
        const LineSlot& slot = m_lines[i];
        if (slot.modified) {
            if (!writeOut(slot.text.data(), slot.text.size())) {
                ok = false;
                break;
            }
        } else if (slot.byteLength > 0) {
            scratch.resize(slot.byteLength);
#ifdef __lv2ppu__
            if (!hasSrc) {
                ok = false;
                break;
            }
            u64 pos = 0;
            sysFsLseek(srcFd, static_cast<s64>(slot.fileOffset), SEEK_SET, &pos);
            u64 totalRead = 0;
            while (totalRead < slot.byteLength) {
                u64 chunk = 0;
                if (sysFsRead(srcFd, &scratch[totalRead], slot.byteLength - totalRead, &chunk) != 0 || chunk == 0) {
                    ok = false;
                    break;
                }
                totalRead += chunk;
            }
            if (!ok || !writeOut(scratch.data(), scratch.size())) {
                ok = false;
                break;
            }
#else
            if (srcFp == nullptr ||
                std::fseek(srcFp, static_cast<long>(slot.fileOffset), SEEK_SET) != 0 ||
                std::fread(&scratch[0], 1, slot.byteLength, srcFp) != slot.byteLength ||
                !writeOut(scratch.data(), scratch.size())) {
                ok = false;
                break;
            }
#endif
        }

        if (i + 1 < m_lines.size()) {
            if (!writeOut(lineEnding.data(), lineEnding.size())) {
                ok = false;
                break;
            }
        }
    }

#ifdef __lv2ppu__
    if (hasSrc) sysFsClose(srcFd);
    sysFsClose(outFd);
    if (!ok) {
        sysFsUnlink(tmpPath.c_str());
        m_lastError = "Failed writing text output";
        return false;
    }
    sysFsChmod(tmpPath.c_str(), 0666);
    sysFsUnlink(targetPath.c_str());
    if (sysFsRename(tmpPath.c_str(), targetPath.c_str()) != 0) {
        sysFsUnlink(tmpPath.c_str());
        m_lastError = "Atomic rename failed";
        return false;
    }
#else
    if (srcFp != nullptr) std::fclose(srcFp);
    std::fflush(outFp);
    std::fclose(outFp);
    if (!ok) {
        std::remove(tmpPath.c_str());
        m_lastError = "Failed writing text output";
        return false;
    }
    std::remove(targetPath.c_str());
    if (std::rename(tmpPath.c_str(), targetPath.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        m_lastError = "Atomic rename failed";
        return false;
    }
#endif

    // Re-index saved file so offsets stay clean and m_dirty resets
    const std::size_t prevWindowStart = m_windowStart;
    const std::size_t prevWindowCount = m_windowCount;
    if (openFile(targetCopy)) {
        m_windowStart = std::min(prevWindowStart, m_lines.empty() ? 0 : m_lines.size() - 1);
        m_windowCount = prevWindowCount;
    }
    OMNI_LOG_INFO(kEditorTag, "Saved file cleanly: %s", targetCopy.c_str());
    return true;
}

TextEditorMetadata TextEditor::getMetadata() const {
    TextEditorMetadata meta;
    meta.file_path = m_filePath;
    meta.total_lines = m_lines.size();
    meta.file_size_bytes = m_fileSizeBytes;
    meta.window_start_line = m_windowStart;
    meta.window_line_count = m_windowCount;
    meta.dirty = m_dirty;
    meta.uses_crlf = m_usesCrlf;
    return meta;
}

} // namespace omnilib::fs
