import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {
  DEFAULT_SIMULATOR_CONFIG,
  SUBSYSTEM_MODULES,
  calculatePs3MemoryBudget,
  clampConfig,
  getTotalFeatureCount,
  serializeSimulatorConfigJson,
} from './projectIndex';

test('7 functional modules sum to exactly 54 planned features and all 8 modules are completed', () => {
  const functionalModules = SUBSYSTEM_MODULES.filter((m) => m.id !== 'core');
  assert.equal(functionalModules.length, 7);
  assert.equal(getTotalFeatureCount(), 54);
  for (const mod of SUBSYSTEM_MODULES) {
    assert.equal(mod.phaseStatus, 'completed', `Module ${mod.id} should be completed`);
  }
});

test('clampConfig enforces PS3 safety bounds for fan speed, workers, and downloads', () => {
  const clamped = clampConfig({
    ...DEFAULT_SIMULATOR_CONFIG,
    manualFanSpeedPercent: 10,
    targetMaxTempC: 99,
    workerThreads: 12,
    maxConcurrentDownloads: 0,
    ftpPort: 0,
  });

  assert.equal(clamped.manualFanSpeedPercent, 20);
  assert.equal(clamped.targetMaxTempC, 80);
  assert.equal(clamped.workerThreads, 6);
  assert.equal(clamped.maxConcurrentDownloads, 1);
  assert.equal(clamped.ftpPort, 2121);
});

test('calculatePs3MemoryBudget keeps positive headroom inside 256MB XDR RAM', () => {
  const report = calculatePs3MemoryBudget(DEFAULT_SIMULATOR_CONFIG);
  assert.equal(report.totalPs3XdrRamMb, 256);
  assert.equal(report.workerThreadStacksKb, 3 * 128);
  assert.ok(report.headroomMb > 150, `Expected > 150 MB headroom, got ${report.headroomMb}`);
});

test('serializeSimulatorConfigJson emits valid JSON matching ConfigManager schema', () => {
  const raw = serializeSimulatorConfigJson(DEFAULT_SIMULATOR_CONFIG);
  const parsed = JSON.parse(raw);
  assert.equal(parsed.schemaVersion, 1);
  assert.equal(parsed.language, 'ar');
  assert.equal(parsed.rtlEnabled, true);
  assert.equal(parsed.hardware.fanMode, 'dynamic');
  assert.equal(parsed.downloads.downloadDir, '/dev_hdd0/packages');
});

test('All Phase 1 through Phase 6 C++17, Makefile, and CI files exist on disk without placeholder abbreviations', () => {
  const requiredPaths = [
    'README.md',
    'Makefile',
    'sfo.xml',
    '.github/workflows/build.yml',
    'include/core/ConfigManager.hpp',
    'source/core/ConfigManager.cpp',
    'include/core/ThreadPool.hpp',
    'source/core/ThreadPool.cpp',
    'include/core/Logger.hpp',
    'source/core/Logger.cpp',
    'include/core/EventBus.hpp',
    'source/main.cpp',
    'include/store/CatalogTypes.hpp',
    'include/store/RepoManager.hpp',
    'source/store/RepoManager.cpp',
    'include/store/PkgInspector.hpp',
    'source/store/PkgInspector.cpp',
    'include/network/DownloadManager.hpp',
    'source/network/DownloadManager.cpp',
    'include/fs/FileManager.hpp',
    'source/fs/FileManager.cpp',
    'include/fs/ArchiveManager.hpp',
    'source/fs/ArchiveManager.cpp',
    'include/fs/SfoParser.hpp',
    'source/fs/SfoParser.cpp',
    'include/fs/TextEditor.hpp',
    'source/fs/TextEditor.cpp',
    'include/fs/ImageViewer.hpp',
    'source/fs/ImageViewer.cpp',
    'include/fs/StorageCleaner.hpp',
    'source/fs/StorageCleaner.cpp',
    'include/hardware/ThermalManager.hpp',
    'source/hardware/ThermalManager.cpp',
    'include/hardware/SystemAnalyzer.hpp',
    'source/hardware/SystemAnalyzer.cpp',
    'include/hardware/ControllerTester.hpp',
    'source/hardware/ControllerTester.cpp',
    'include/hardware/NetworkDiag.hpp',
    'source/hardware/NetworkDiag.cpp',
    'include/hardware/PowerManager.hpp',
    'source/hardware/PowerManager.cpp',
    'include/ui/UiModule.hpp',
    'include/ui/ArabicShaper.hpp',
    'source/ui/ArabicShaper.cpp',
    'include/ui/ThemeEngine.hpp',
    'source/ui/ThemeEngine.cpp',
    'include/ui/TextureCache.hpp',
    'source/ui/TextureCache.cpp',
    'include/ui/SystemOSK.hpp',
    'source/ui/SystemOSK.cpp',
    'include/ui/SoundEngine.hpp',
    'source/ui/SoundEngine.cpp',
    'include/ui/Renderer.hpp',
    'source/ui/Renderer.cpp',
    'include/ui/UIManager.hpp',
    'source/ui/UIManager.cpp',
    'include/network/NetworkModule.hpp',
    'include/network/FtpServer.hpp',
    'source/network/FtpServer.cpp',
    'include/network/HttpServer.hpp',
    'source/network/HttpServer.cpp',
    'include/network/FeedManager.hpp',
    'source/network/FeedManager.cpp',
    'include/backup/BackupModule.hpp',
    'include/backup/BackupManager.hpp',
    'source/backup/BackupManager.cpp',
    'include/backup/GameVerifier.hpp',
    'source/backup/GameVerifier.cpp',
    'include/backup/ReportExporter.hpp',
    'source/backup/ReportExporter.cpp',
  ];

  for (const relPath of requiredPaths) {
    const abs = path.resolve(process.cwd(), relPath);
    assert.equal(fs.existsSync(abs), true, `Missing required file: ${relPath}`);
    const content = fs.readFileSync(abs, 'utf-8');
    assert.ok(content.trim().length > 100, `File unexpectedly short: ${relPath}`);
    assert.equal(
      content.includes('rest of code') || content.includes('TODO: implement'),
      false,
      `Abbreviation placeholder found in ${relPath}`
    );
  }
});
