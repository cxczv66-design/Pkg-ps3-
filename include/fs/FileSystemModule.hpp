#pragma once

#include "fs/FileManager.hpp"
#include "fs/ArchiveManager.hpp"
#include "fs/SfoParser.hpp"
#include "fs/TextEditor.hpp"
#include "fs/ImageViewer.hpp"
#include "fs/StorageCleaner.hpp"

// Phase 3 Complete: Module 3 — Dual-Pane File Explorer, ZIP/TAR.GZ, PARAM.SFO, Text Editor, Image Viewer, Cleaner
namespace omnilib::fs {
struct ModuleDescriptor {
    static constexpr const char* kName = "File Explorer & Archive";
    static constexpr int kImplementedFeatures = 9;
};
} // namespace omnilib::fs
