import { useMemo, useState } from 'react';
import { Check, Copy, Download, FileCode2, Search } from 'lucide-react';
import { PHASE1_FILES, type ProjectFileEntry } from '../data/phase1Files';

interface SourceExplorerProps {
  initialCategory?: 'all' | 'build' | 'header' | 'source' | 'docs';
}

export function SourceExplorer({ initialCategory = 'all' }: SourceExplorerProps) {
  const [category, setCategory] = useState<'all' | 'build' | 'header' | 'source' | 'docs'>(initialCategory);
  const [searchQuery, setSearchQuery] = useState('');
  const [selectedPath, setSelectedPath] = useState<string>(PHASE1_FILES[0].path);
  const [copiedPath, setCopiedPath] = useState<string | null>(null);

  const visibleFiles = useMemo(() => {
    const q = searchQuery.trim().toLowerCase();
    return PHASE1_FILES.filter((file) => {
      if (category !== 'all' && file.category !== category) {
        return false;
      }
      if (!q) return true;
      return (
        file.path.toLowerCase().includes(q) ||
        file.summaryAr.toLowerCase().includes(q) ||
        file.content.toLowerCase().includes(q)
      );
    });
  }, [category, searchQuery]);

  const activeFile: ProjectFileEntry = useMemo(() => {
    const found = visibleFiles.find((f) => f.path === selectedPath);
    return found ?? visibleFiles[0] ?? PHASE1_FILES[0];
  }, [visibleFiles, selectedPath]);

  const codeLines = useMemo(() => activeFile.content.split('\n'), [activeFile.content]);

  const handleCopy = async () => {
    try {
      await navigator.clipboard.writeText(activeFile.content);
      setCopiedPath(activeFile.path);
      setTimeout(() => setCopiedPath(null), 2000);
    } catch {
      setCopiedPath(null);
    }
  };

  const handleDownload = () => {
    const blob = new Blob([activeFile.content], { type: 'text/plain;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a');
    link.href = url;
    link.download = activeFile.path.split('/').pop() ?? 'file.txt';
    document.body.appendChild(link);
    link.click();
    document.body.removeChild(link);
    URL.revokeObjectURL(url);
  };

  return (
    <div className="space-y-6">
      {/* Toolbar */}
      <div className="flex flex-col md:flex-row md:items-center justify-between gap-4 border-b border-slate-800 pb-5">
        <div className="relative flex-1 max-w-md">
          <label htmlFor="file-search-input" className="sr-only">
            البحث داخل الملفات والشيفرة المصدرية
          </label>
          <Search className="w-4 h-4 text-slate-400 absolute right-3.5 top-1/2 -translate-y-1/2 pointer-events-none" aria-hidden="true" />
          <input
            id="file-search-input"
            type="search"
            value={searchQuery}
            onChange={(e) => setSearchQuery(e.target.value)}
            placeholder="ابحث في المسارات أو الشيفرة (مثل sysFs, cJSON, ThreadPool)..."
            className="w-full bg-[#111827] border border-slate-800 focus:border-blue-500 rounded-lg pr-10 pl-4 py-2 text-sm text-slate-100 placeholder:text-slate-500 outline-none transition-colors"
          />
        </div>

        <div className="inline-flex flex-wrap items-center gap-1 p-1 bg-slate-900 border border-slate-800 rounded-lg">
          {(
            [
              { id: 'all', label: `الكل (${PHASE1_FILES.length})` },
              { id: 'header', label: 'الترويسات (.hpp)' },
              { id: 'source', label: 'التطبيق (.cpp)' },
              { id: 'build', label: 'البناء و CI' },
              { id: 'docs', label: 'التوثيق' },
            ] as const
          ).map((tab) => (
            <button
              key={tab.id}
              type="button"
              onClick={() => setCategory(tab.id)}
              className={`px-3 py-1.5 text-xs font-medium rounded-md transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                category === tab.id ? 'bg-blue-600 text-white' : 'text-slate-400 hover:text-slate-100'
              }`}
            >
              {tab.label}
            </button>
          ))}
        </div>
      </div>

      {/* Master-Detail File Explorer */}
      <div className="grid grid-cols-1 lg:grid-cols-12 gap-6 items-start">
        {/* File Tree */}
        <aside className="lg:col-span-4 min-w-0 bg-[#111827] border border-slate-800 rounded-xl overflow-hidden">
          <div className="px-4 py-3 border-b border-slate-800 flex items-center justify-between text-xs text-slate-400">
            <span>ملفات المشروع (المراحل 1–6)</span>
            <span className="font-mono tabular-nums">{visibleFiles.length} ملف</span>
          </div>

          {visibleFiles.length === 0 ? (
            <div className="p-6 text-center space-y-3">
              <p className="text-sm text-slate-400">لم يتم العثور على ملفات مطابقة لعبارة البحث.</p>
              <button
                type="button"
                onClick={() => {
                  setSearchQuery('');
                  setCategory('all');
                }}
                className="px-3 py-1.5 text-xs font-medium text-blue-400 hover:text-blue-300 border border-slate-700 rounded-md cursor-pointer"
              >
                إعادة ضبط الفلتر
              </button>
            </div>
          ) : (
            <ul className="divide-y divide-slate-800/70">
              {visibleFiles.map((file) => {
                const isSelected = activeFile.path === file.path;
                const lineCount = file.content.split('\n').length;
                return (
                  <li key={file.path}>
                    <button
                      type="button"
                      onClick={() => setSelectedPath(file.path)}
                      className={`w-full text-right px-4 py-3 transition-colors cursor-pointer ${
                        isSelected ? 'bg-[#162033]' : 'hover:bg-slate-900/70'
                      }`}
                    >
                      <div className="flex items-center justify-between gap-2">
                        <span
                          className={`font-mono text-xs truncate ${
                            isSelected ? 'text-blue-400 font-semibold' : 'text-slate-200'
                          }`}
                          dir="ltr"
                        >
                          {file.path}
                        </span>
                        <span className="font-mono text-[11px] text-slate-500 tabular-nums shrink-0">
                          {lineCount} L
                        </span>
                      </div>
                      <p className="mt-1 text-xs text-slate-400 line-clamp-1">{file.summaryAr}</p>
                    </button>
                  </li>
                );
              })}
            </ul>
          )}
        </aside>

        {/* Code Viewer */}
        <section className="lg:col-span-8 min-w-0 bg-[#0b101b] border border-slate-800 rounded-xl overflow-hidden">
          <div className="px-5 py-3.5 bg-[#111827] border-b border-slate-800 flex flex-wrap items-center justify-between gap-3">
            <div className="flex items-center gap-2.5 min-w-0">
              <FileCode2 className="w-4 h-4 text-blue-400 shrink-0" aria-hidden="true" />
              <span className="font-mono text-sm font-medium text-slate-100 truncate" dir="ltr">
                {activeFile.path}
              </span>
              <span className="text-xs text-slate-500 font-mono tabular-nums shrink-0">
                · {codeLines.length} سطر
              </span>
            </div>

            <div className="flex items-center gap-2 shrink-0">
              <button
                type="button"
                onClick={handleCopy}
                aria-label={`نسخ محتوى ${activeFile.path}`}
                className="inline-flex items-center gap-1.5 px-3 py-1.5 text-xs font-medium text-slate-200 bg-slate-800 hover:bg-slate-700 rounded-md transition-colors whitespace-nowrap cursor-pointer"
              >
                {copiedPath === activeFile.path ? (
                  <>
                    <Check className="w-3.5 h-3.5 text-emerald-400" aria-hidden="true" />
                    <span>تم النسخ</span>
                  </>
                ) : (
                  <>
                    <Copy className="w-3.5 h-3.5" aria-hidden="true" />
                    <span>نسخ</span>
                  </>
                )}
              </button>
              <button
                type="button"
                onClick={handleDownload}
                aria-label={`تنزيل ${activeFile.path}`}
                className="inline-flex items-center gap-1.5 px-3 py-1.5 text-xs font-medium text-white bg-blue-600 hover:bg-blue-500 rounded-md transition-colors whitespace-nowrap cursor-pointer"
              >
                <Download className="w-3.5 h-3.5" aria-hidden="true" />
                <span>تنزيل</span>
              </button>
            </div>
          </div>

          <div className="px-5 py-2.5 bg-[#0f1623] border-b border-slate-800/70 text-xs text-slate-400">
            {activeFile.summaryAr}
          </div>

          <div className="overflow-x-auto max-h-[640px] overflow-y-auto" dir="ltr">
            <table className="w-full border-collapse text-xs font-mono leading-6">
              <tbody>
                {codeLines.map((line, index) => (
                  <tr key={index} className="hover:bg-slate-900/60">
                    <td className="select-none text-right pr-4 pl-3 py-0 text-slate-600 border-r border-slate-800/80 w-12 align-top tabular-nums">
                      {index + 1}
                    </td>
                    <td className="px-4 py-0 text-slate-200 whitespace-pre align-top">
                      {line.length > 0 ? line : ' '}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </section>
      </div>
    </div>
  );
}
