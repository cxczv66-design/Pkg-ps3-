#include "hardware/SystemAnalyzer.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "fs/FileManager.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <malloc.h>

#ifdef __lv2ppu__
#include <ppu-lv2.h>
#include <sys/file.h>
#include <sys/memory.h>
#include <sys/statvfs.h>
#else
#include <sys/statvfs.h>
#include <unistd.h>
#endif

namespace omnilib::hardware {

namespace {

constexpr const char* kSysTag = "SystemAnalyzer";

bool pathExistsSys(const char* path) noexcept {
    omnilib::fs::FileEntry st;
    return omnilib::fs::FileManager::statPath(path, st);
}

bool readSmallTextFile(const char* path, std::string& outText) {
    outText.clear();
#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(path, SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }
    char buf[1024]{};
    u64 got = 0;
    if (sysFsRead(fd, buf, sizeof(buf) - 1, &got) == 0 && got > 0) {
        outText.assign(buf, static_cast<std::size_t>(got));
    }
    sysFsClose(fd);
    return !outText.empty();
#else
    FILE* fp = std::fopen(path, "rb");
    if (fp == nullptr) {
        return false;
    }
    char buf[1024]{};
    const std::size_t got = std::fread(buf, 1, sizeof(buf) - 1, fp);
    std::fclose(fp);
    if (got > 0) {
        outText.assign(buf, got);
    }
    return !outText.empty();
#endif
}

std::uint64_t steadySeconds() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count()
    );
}

#ifdef __lv2ppu__
inline s32 lv2GetConsoleId(u8* idps16) noexcept {
    // Syscall 870: sys_ss_get_console_id (safe CFW inspection only)
    lv2syscall1(870, reinterpret_cast<u64>(idps16));
    return_to_user_prog(s32);
}

inline s32 lv2GetOpenPsid(u8* psid16) noexcept {
    // Syscall 872: sys_ss_get_open_psid
    lv2syscall1(872, reinterpret_cast<u64>(psid16));
    return_to_user_prog(s32);
}

std::string bytesToHex(const u8* buf, std::size_t len) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(buf[i] >> 4U) & 0x0FU]);
        out.push_back(kHex[buf[i] & 0x0FU]);
    }
    return out;
}
#endif

} // namespace

SystemAnalyzer::SystemAnalyzer()
    : m_bootTimestampSec(steadySeconds()) {
#ifdef __lv2ppu__
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NON_RECURSIVE;
    if (sysMutexCreate(&m_mutex, &attr) == 0) {
        m_mutexCreated = true;
    }
#endif
}

SystemAnalyzer::~SystemAnalyzer() {
    requestCancelStorageScan();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void SystemAnalyzer::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void SystemAnalyzer::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::string SystemAnalyzer::maskIdentifier(const std::string& rawHex) {
    if (rawHex.empty()) {
        return "****-****-****-****";
    }
    if (rawHex.size() <= 8) {
        return std::string(rawHex.size(), '*');
    }
    std::string masked = rawHex;
    // Keep only first 6 and last 4 characters visible; mask sensitive console/account fields
    const std::size_t keepFront = std::min<std::size_t>(6U, masked.size() / 4U);
    const std::size_t keepBack  = std::min<std::size_t>(4U, masked.size() / 4U);
    for (std::size_t i = keepFront; i + keepBack < masked.size(); ++i) {
        masked[i] = '*';
    }
    return masked;
}

std::string SystemAnalyzer::parseVersionTxt(const std::string& content) {
    if (content.empty()) {
        return "Unknown";
    }
    const std::size_t relPos = content.find("release:");
    if (relPos != std::string::npos) {
        std::size_t start = relPos + 8U;
        while (start < content.size() && content[start] == '0') {
            ++start;
        }
        std::size_t end = content.find(':', start);
        if (end == std::string::npos) {
            end = content.find('\n', start);
        }
        std::string ver = content.substr(start, (end == std::string::npos) ? std::string::npos : (end - start));
        while (!ver.empty() && (ver.back() == '\r' || ver.back() == '\n' || ver.back() == ' ')) {
            ver.pop_back();
        }
        // Normalize e.g. "4.9100" -> "4.91"
        const std::size_t dot = ver.find('.');
        if (dot != std::string::npos && ver.size() > dot + 3U &&
            ver[dot + 3] == '0' && ver.back() == '0') {
            ver = ver.substr(0, dot + 3U);
        }
        if (!ver.empty()) {
            return ver;
        }
    }

    std::string line = content;
    const std::size_t nl = line.find_first_of("\r\n");
    if (nl != std::string::npos) {
        line.resize(nl);
    }
    return line.empty() ? "Unknown" : line;
}

const char* SystemAnalyzer::exploitTypeToString(ExploitType type) noexcept {
    switch (type) {
        case ExploitType::CFW: return "CFW (Custom Firmware)";
        case ExploitType::HEN: return "PS3HEN (Hybrid Firmware)";
        default:               return "Unknown / Standard";
    }
}

ExploitType SystemAnalyzer::detectExploitType() const noexcept {
    if (pathExistsSys("/dev_hdd0/HENplugin.sprx") ||
        pathExistsSys("/dev_flash/hen/HENplugin.sprx") ||
        pathExistsSys("/dev_rewrite/hen/HENplugin.sprx")) {
        return ExploitType::HEN;
    }

    if (pathExistsSys("/dev_flash/sys/internal/sys_init_osd.self") ||
        pathExistsSys("/dev_hdd0/boot_plugins.txt") ||
        pathExistsSys("/dev_flash/vsh/module/cobra.self")) {
        return ExploitType::CFW;
    }

#ifdef __lv2ppu__
    // Non-destructive check: on CFW/Cobra kernels, dev_blind or Cobra version exists
    if (pathExistsSys("/dev_blind")) {
        return ExploitType::CFW;
    }
#endif
    return ExploitType::Unknown;
}

MemorySnapshot SystemAnalyzer::sampleMemory() const {
    MemorySnapshot snap;

#ifdef __lv2ppu__
    struct Lv2UserMemInfo {
        u32 total_user_memory;
        u32 available_user_memory;
    } memInfo{};
    lv2syscall1(352, reinterpret_cast<u64>(&memInfo));
    const s32 memRc = return_to_user_prog(s32);
    if (memRc == 0 && memInfo.total_user_memory > 0) {
        snap.user_total_bytes     = static_cast<std::uint64_t>(memInfo.total_user_memory);
        snap.user_available_bytes = static_cast<std::uint64_t>(memInfo.available_user_memory);
        snap.user_used_bytes      = (snap.user_total_bytes >= snap.user_available_bytes)
                                    ? (snap.user_total_bytes - snap.user_available_bytes)
                                    : 0ULL;
    }
#else
    snap.user_total_bytes = 212ULL * 1024ULL * 1024ULL; // 256MB minus ~44MB GameOS overhead
#endif

    // Note: mallinfo/mallinfo2 tracks C/C++ heap usage inside the homebrew address space
#if !defined(__lv2ppu__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    const struct mallinfo2 mi = mallinfo2();
    snap.heap_allocated_bytes = static_cast<std::uint64_t>(mi.uordblks);
    snap.heap_free_bytes      = static_cast<std::uint64_t>(mi.fordblks);
#else
    const struct mallinfo mi = mallinfo();
    snap.heap_allocated_bytes = static_cast<std::uint64_t>(std::max(0, mi.uordblks));
    snap.heap_free_bytes      = static_cast<std::uint64_t>(std::max(0, mi.fordblks));
#endif

#ifndef __lv2ppu__
    snap.user_used_bytes = snap.heap_allocated_bytes;
    snap.user_available_bytes = (snap.user_total_bytes >= snap.user_used_bytes)
        ? (snap.user_total_bytes - snap.user_used_bytes)
        : 0ULL;
#endif

    if (snap.user_total_bytes > 0) {
        snap.used_percent = static_cast<float>(
            (static_cast<double>(snap.user_used_bytes) * 100.0) / static_cast<double>(snap.user_total_bytes)
        );
    }

    auto telem = std::make_shared<omnilib::core::TelemetryEventPayload>();
    telem->freeRamKb = static_cast<std::uint32_t>(snap.user_available_bytes / 1024ULL);
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::HardwareTelemetryUpdated,
        telem
    );

    return snap;
}

SystemInfoSnapshot SystemAnalyzer::inspectSystemInfo() const {
    SystemInfoSnapshot info;

    std::string versionContent;
    if (readSmallTextFile("/dev_flash/vsh/etc/version.txt", versionContent)) {
        info.firmware_version = parseVersionTxt(versionContent);
    }

    info.exploit_type  = detectExploitType();
    info.exploit_label = exploitTypeToString(info.exploit_type);

    const std::uint64_t nowSec = steadySeconds();
    info.uptime_seconds = (nowSec >= m_bootTimestampSec) ? (nowSec - m_bootTimestampSec) : 0ULL;

#ifdef __lv2ppu__
    // Safety guard: only query LV2 console ID syscalls under verified CFW to avoid HEN instability
    if (info.exploit_type == ExploitType::CFW) {
        u8 rawIdps[16]{};
        if (lv2GetConsoleId(rawIdps) == 0) {
            info.masked_idps = maskIdentifier(bytesToHex(rawIdps, sizeof(rawIdps)));
        }
        u8 rawPsid[16]{};
        if (lv2GetOpenPsid(rawPsid) == 0) {
            info.masked_psid = maskIdentifier(bytesToHex(rawPsid, sizeof(rawPsid)));
        }
    }
#endif

    return info;
}

void SystemAnalyzer::calculateFolderSizeRecursive(const std::string& dirPath,
                                                  std::uint64_t& outBytes,
                                                  std::size_t& outFiles,
                                                  const std::atomic<bool>& cancelFlag) {
    if (cancelFlag.load(std::memory_order_acquire)) {
        return;
    }
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(dirPath, entries, false)) {
        return;
    }
    for (const auto& ent : entries) {
        if (cancelFlag.load(std::memory_order_acquire)) {
            return;
        }
        if (ent.is_dir) {
            calculateFolderSizeRecursive(ent.full_path, outBytes, outFiles, cancelFlag);
        } else {
            outBytes += ent.size_bytes;
            ++outFiles;
        }
    }
}

StorageMapSnapshot SystemAnalyzer::scanStorageMap() {
    m_cancelScan.store(false, std::memory_order_release);

    StorageMapSnapshot map;

#ifdef __lv2ppu__
    u32 blockSize = 0;
    u64 freeBlocks = 0;
    if (sysFsGetFreeSize("/dev_hdd0", &blockSize, &freeBlocks) == 0) {
        map.hdd_free_bytes = static_cast<std::uint64_t>(blockSize) * static_cast<std::uint64_t>(freeBlocks);
    }
    struct statvfs vfs{};
    if (statvfs("/dev_hdd0", &vfs) == 0) {
        map.hdd_total_bytes = static_cast<std::uint64_t>(vfs.f_blocks) * static_cast<std::uint64_t>(vfs.f_frsize);
        if (map.hdd_free_bytes == 0) {
            map.hdd_free_bytes = static_cast<std::uint64_t>(vfs.f_bavail) * static_cast<std::uint64_t>(vfs.f_frsize);
        }
    }
#else
    struct statvfs vfs{};
    if (statvfs("/", &vfs) == 0) {
        map.hdd_total_bytes = static_cast<std::uint64_t>(vfs.f_blocks) * static_cast<std::uint64_t>(vfs.f_frsize);
        map.hdd_free_bytes  = static_cast<std::uint64_t>(vfs.f_bavail) * static_cast<std::uint64_t>(vfs.f_frsize);
    }
#endif
    map.hdd_used_bytes = (map.hdd_total_bytes >= map.hdd_free_bytes)
        ? (map.hdd_total_bytes - map.hdd_free_bytes)
        : 0ULL;

    struct FolderDef {
        const char* path;
        const char* label;
    };
    static constexpr FolderDef kFolders[] = {
        {"/dev_hdd0/GAMES",    "PS3 Folder Games"},
        {"/dev_hdd0/PS3ISO",   "PS3 ISO Images"},
        {"/dev_hdd0/packages", "PKG Installers"},
        {"/dev_hdd0/game",     "Installed Apps & Updates"},
        {"/dev_hdd0/theme",    "XMB Themes"}
    };

    map.main_folders.reserve(5);
    for (const auto& def : kFolders) {
        FolderUsageEntry entry;
        entry.path  = def.path;
        entry.label = def.label;
        omnilib::fs::FileEntry st;
        if (omnilib::fs::FileManager::statPath(def.path, st) && st.is_dir) {
            entry.exists = true;
            calculateFolderSizeRecursive(def.path, entry.bytes, entry.file_count, m_cancelScan);
        }
        map.main_folders.push_back(std::move(entry));
    }

    map.complete = !m_cancelScan.load(std::memory_order_acquire);

    lockMutex();
    m_cachedStorageMap = map;
    unlockMutex();

    OMNI_LOG_INFO(kSysTag, "Storage map scan %s (free=%llu MB)",
                  map.complete ? "complete" : "cancelled",
                  static_cast<unsigned long long>(map.hdd_free_bytes / (1024ULL * 1024ULL)));
    return map;
}

std::future<StorageMapSnapshot> SystemAnalyzer::scanStorageMapAsync(omnilib::core::ThreadPool& pool) {
    return pool.submit([this]() {
        return scanStorageMap();
    });
}

StorageMapSnapshot SystemAnalyzer::getCachedStorageMap() const {
    lockMutex();
    const StorageMapSnapshot copy = m_cachedStorageMap;
    unlockMutex();
    return copy;
}

void SystemAnalyzer::requestCancelStorageScan() noexcept {
    m_cancelScan.store(true, std::memory_order_release);
}

} // namespace omnilib::hardware
