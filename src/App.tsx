/**
 * @license
 * SPDX-License-Identifier: Apache-2.0
 */

import { useState } from 'react';
import { Check, Terminal } from 'lucide-react';
import { OverviewSection } from './components/OverviewSection';
import { SourceExplorer } from './components/SourceExplorer';
import { ConfigPlanner } from './components/ConfigPlanner';

type ActiveView = 'overview' | 'files' | 'config';

export default function App() {
  const [activeView, setActiveView] = useState<ActiveView>('overview');
  const [explorerFilter, setExplorerFilter] = useState<'all' | 'build' | 'header' | 'source' | 'docs'>('all');
  const [copiedBuildCmd, setCopiedBuildCmd] = useState(false);

  const handleOpenFiles = (filter: 'all' | 'build' | 'header' | 'source' | 'docs' = 'all') => {
    setExplorerFilter(filter);
    setActiveView('files');
  };

  const handleCopyBuildCommand = async () => {
    const cmd = 'docker run --rm -v "$PWD:/build" -w /build hldtux/ps3dev make -j$(nproc) pkg';
    try {
      await navigator.clipboard.writeText(cmd);
      setCopiedBuildCmd(true);
      setTimeout(() => setCopiedBuildCmd(false), 2000);
    } catch {
      setCopiedBuildCmd(false);
    }
  };

  return (
    <div className="min-h-screen bg-[#090d16] text-slate-100 flex flex-col overflow-x-hidden">
      {/* Three-Zone Top Bar */}
      <header className="border-b border-slate-800/90 bg-[#090d16]/95 sticky top-0 z-20 backdrop-blur-sm">
        <div className="max-w-7xl mx-auto px-4 sm:px-6 h-16 flex items-center justify-between gap-3 sm:gap-8">
          {/* Zone 1: Brand Wordmark */}
          <button
            type="button"
            onClick={() => setActiveView('overview')}
            className="text-base sm:text-lg font-bold tracking-tight text-slate-50 whitespace-nowrap shrink-0 cursor-pointer"
          >
            OmniLib XMB Pro
          </button>

          {/* Zone 2: Clean Single-Line Nav Links */}
          <nav aria-label="التنقل الرئيسي" className="flex items-center gap-3 sm:gap-6 text-xs sm:text-sm font-medium">
            <button
              type="button"
              onClick={() => setActiveView('overview')}
              className={`py-1 border-b-2 transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                activeView === 'overview'
                  ? 'border-blue-500 text-slate-50'
                  : 'border-transparent text-slate-400 hover:text-slate-100'
              }`}
            >
              نظرة عامة
            </button>
            <button
              type="button"
              onClick={() => handleOpenFiles('all')}
              className={`py-1 border-b-2 transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                activeView === 'files'
                  ? 'border-blue-500 text-slate-50'
                  : 'border-transparent text-slate-400 hover:text-slate-100'
              }`}
            >
              مستعرض الملفات
            </button>
            <button
              type="button"
              onClick={() => setActiveView('config')}
              className={`py-1 border-b-2 transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                activeView === 'config'
                  ? 'border-blue-500 text-slate-50'
                  : 'border-transparent text-slate-400 hover:text-slate-100'
              }`}
            >
              الإعدادات
            </button>
          </nav>

          {/* Zone 3: Primary Action */}
          <div className="hidden sm:flex items-center shrink-0">
            <button
              type="button"
              onClick={handleCopyBuildCommand}
              className="inline-flex items-center gap-2 px-4 py-2 text-xs font-semibold text-white bg-blue-600 hover:bg-blue-500 rounded-lg transition-colors whitespace-nowrap shrink-0 cursor-pointer"
            >
              {copiedBuildCmd ? (
                <>
                  <Check className="w-3.5 h-3.5" aria-hidden="true" />
                  <span>تم نسخ أمر Docker</span>
                </>
              ) : (
                <>
                  <Terminal className="w-3.5 h-3.5" aria-hidden="true" />
                  <span>نسخ أمر بناء PKG</span>
                </>
              )}
            </button>
          </div>
        </div>
      </header>

      {/* Main Content */}
      <main className="flex-1 max-w-7xl w-full mx-auto px-4 sm:px-6 py-8 sm:py-10">
        {activeView === 'overview' && <OverviewSection onOpenFiles={handleOpenFiles} />}
        {activeView === 'files' && <SourceExplorer key={explorerFilter} initialCategory={explorerFilter} />}
        {activeView === 'config' && <ConfigPlanner />}
      </main>

      {/* Quiet Footer */}
      <footer className="border-t border-slate-800/80 py-5">
        <div className="max-w-7xl mx-auto px-4 sm:px-6 flex flex-col sm:flex-row items-center justify-between gap-2 text-xs text-slate-500">
          <span>OmniLib XMB Pro · Title ID OMNI00001 · 54 Features Ready</span>
          <span className="font-mono" dir="ltr">ppu-g++ -std=c++17 · ps3dev/ps3dev + PSL1GHT</span>
        </div>
      </footer>
    </div>
  );
}
