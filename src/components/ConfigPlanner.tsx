import { useMemo, useState } from 'react';
import { Check, Copy, RotateCcw } from 'lucide-react';
import {
  DEFAULT_SIMULATOR_CONFIG,
  calculatePs3MemoryBudget,
  clampConfig,
  serializeSimulatorConfigJson,
  type SimulatorConfig,
} from '../utils/projectIndex';

export function ConfigPlanner() {
  const [config, setConfig] = useState<SimulatorConfig>(DEFAULT_SIMULATOR_CONFIG);
  const [copiedJson, setCopiedJson] = useState(false);

  const safeConfig = useMemo(() => clampConfig(config), [config]);
  const memoryReport = useMemo(() => calculatePs3MemoryBudget(safeConfig), [safeConfig]);
  const jsonOutput = useMemo(() => serializeSimulatorConfigJson(safeConfig), [safeConfig]);

  const handleCopyJson = async () => {
    try {
      await navigator.clipboard.writeText(jsonOutput);
      setCopiedJson(true);
      setTimeout(() => setCopiedJson(false), 2000);
    } catch {
      setCopiedJson(false);
    }
  };

  return (
    <div className="space-y-8">
      <div className="flex flex-col sm:flex-row sm:items-center justify-between gap-4 border-b border-slate-800 pb-5">
        <div className="space-y-1 min-w-0">
          <h2 className="text-xl font-semibold text-slate-100">
            مخطط إعدادات ConfigManager وميزانية 256MB RAM
          </h2>
          <p className="text-sm text-slate-400 break-words">
            اضبط معاملات التشغيل وتحقق من التزامها بحدود{' '}
            <span className="font-mono text-slate-300 break-all" dir="ltr">
              ConfigManager::clampAndValidateLocked
            </span>{' '}
            وذاكرة XDR.
          </p>
        </div>

        <button
          type="button"
          onClick={() => setConfig(DEFAULT_SIMULATOR_CONFIG)}
          className="inline-flex items-center gap-2 px-4 py-2 text-xs font-medium text-slate-200 bg-slate-900 hover:bg-slate-800 border border-slate-700 rounded-lg transition-colors self-start cursor-pointer"
        >
          <RotateCcw className="w-3.5 h-3.5" aria-hidden="true" />
          <span>استعادة الافتراضي</span>
        </button>
      </div>

      <div className="grid grid-cols-1 lg:grid-cols-12 gap-6 items-start">
        {/* Controls */}
        <div className="lg:col-span-5 min-w-0 bg-[#111827] border border-slate-800 rounded-xl p-6 space-y-5">
          <div className="grid grid-cols-1 sm:grid-cols-2 gap-4">
            <div className="space-y-1.5">
              <label htmlFor="cfg-language" className="block text-xs font-medium text-slate-300">
                لغة الواجهة (RTL/LTR)
              </label>
              <select
                id="cfg-language"
                value={safeConfig.language}
                onChange={(e) =>
                  setConfig((prev) => ({ ...prev, language: e.target.value as 'ar' | 'en' }))
                }
                className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-2 text-sm text-slate-100 outline-none focus:border-blue-500"
              >
                <option value="ar">العربية (RTL)</option>
                <option value="en">English (LTR)</option>
              </select>
            </div>

            <div className="space-y-1.5">
              <label htmlFor="cfg-theme" className="block text-xs font-medium text-slate-300">
                الثيم النشط
              </label>
              <select
                id="cfg-theme"
                value={safeConfig.theme}
                onChange={(e) =>
                  setConfig((prev) => ({
                    ...prev,
                    theme: e.target.value as SimulatorConfig['theme'],
                  }))
                }
                className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-2 text-sm text-slate-100 outline-none focus:border-blue-500"
              >
                <option value="xmb_obsidian">xmb_obsidian</option>
                <option value="xmb_crimson">xmb_crimson</option>
                <option value="xmb_midnight">xmb_midnight</option>
              </select>
            </div>
          </div>

          <div className="space-y-1.5">
            <label htmlFor="cfg-fan-mode" className="block text-xs font-medium text-slate-300">
              وضع التحكم بالمروحة (Syscon / Dynamic / Manual)
            </label>
            <select
              id="cfg-fan-mode"
              value={safeConfig.fanMode}
              onChange={(e) =>
                setConfig((prev) => ({
                  ...prev,
                  fanMode: e.target.value as SimulatorConfig['fanMode'],
                }))
              }
              className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-2 text-sm text-slate-100 outline-none focus:border-blue-500"
            >
              <option value="dynamic">dynamic (تبريد ديناميكي)</option>
              <option value="manual">manual (سرعة ثابتة)</option>
              <option value="syscon">syscon (تحكم النظام الأصلي)</option>
            </select>
          </div>

          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <label htmlFor="cfg-fan-speed" className="font-medium text-slate-300">
                سرعة المروحة اليدوية (20%–95%)
              </label>
              <span className="font-mono text-blue-400 tabular-nums">{safeConfig.manualFanSpeedPercent}%</span>
            </div>
            <input
              id="cfg-fan-speed"
              type="range"
              min={20}
              max={95}
              value={safeConfig.manualFanSpeedPercent}
              onChange={(e) =>
                setConfig((prev) => ({ ...prev, manualFanSpeedPercent: Number(e.target.value) }))
              }
              className="w-full accent-blue-500"
            />
          </div>

          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <label htmlFor="cfg-workers" className="font-medium text-slate-300">
                خيوط ThreadPool (1–6 خيوط × 128KB)
              </label>
              <span className="font-mono text-blue-400 tabular-nums">{safeConfig.workerThreads} خيوط</span>
            </div>
            <input
              id="cfg-workers"
              type="range"
              min={1}
              max={6}
              value={safeConfig.workerThreads}
              onChange={(e) =>
                setConfig((prev) => ({ ...prev, workerThreads: Number(e.target.value) }))
              }
              className="w-full accent-blue-500"
            />
          </div>

          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <label htmlFor="cfg-downloads" className="font-medium text-slate-300">
                التحميلات المتزامنة القصوى (1–4)
              </label>
              <span className="font-mono text-blue-400 tabular-nums">{safeConfig.maxConcurrentDownloads} مهام</span>
            </div>
            <input
              id="cfg-downloads"
              type="range"
              min={1}
              max={4}
              value={safeConfig.maxConcurrentDownloads}
              onChange={(e) =>
                setConfig((prev) => ({ ...prev, maxConcurrentDownloads: Number(e.target.value) }))
              }
              className="w-full accent-blue-500"
            />
          </div>

          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <label htmlFor="cfg-bandwidth" className="font-medium text-slate-300">
                محدد سرعة التحميل (0 = غير محدود)
              </label>
              <span className="font-mono text-blue-400 tabular-nums" dir="ltr">
                {safeConfig.maxDownloadSpeedKbps === 0
                  ? 'Unlimited'
                  : `${safeConfig.maxDownloadSpeedKbps} KB/s`}
              </span>
            </div>
            <input
              id="cfg-bandwidth"
              type="range"
              min={0}
              max={10240}
              step={256}
              value={safeConfig.maxDownloadSpeedKbps}
              onChange={(e) =>
                setConfig((prev) => ({ ...prev, maxDownloadSpeedKbps: Number(e.target.value) }))
              }
              className="w-full accent-blue-500"
            />
          </div>

          <div className="grid grid-cols-2 gap-4 pt-2 border-t border-slate-800">
            <div className="space-y-1.5">
              <label htmlFor="cfg-ftp-port" className="block text-xs font-medium text-slate-300">
                منفذ FTP
              </label>
              <input
                id="cfg-ftp-port"
                type="number"
                min={1}
                max={65535}
                value={safeConfig.ftpPort}
                onChange={(e) =>
                  setConfig((prev) => ({ ...prev, ftpPort: Number(e.target.value) }))
                }
                className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-2 text-sm font-mono text-slate-100 outline-none focus:border-blue-500"
              />
            </div>

            <div className="space-y-1.5">
              <label htmlFor="cfg-http-port" className="block text-xs font-medium text-slate-300">
                منفذ HTTP
              </label>
              <input
                id="cfg-http-port"
                type="number"
                min={1}
                max={65535}
                value={safeConfig.httpPort}
                onChange={(e) =>
                  setConfig((prev) => ({ ...prev, httpPort: Number(e.target.value) }))
                }
                className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-2 text-sm font-mono text-slate-100 outline-none focus:border-blue-500"
              />
            </div>
          </div>

          <div className="pt-2 space-y-3">
            <label className="flex items-center gap-3 text-sm text-slate-200 cursor-pointer">
              <input
                type="checkbox"
                checked={safeConfig.proxyEnabled}
                onChange={(e) =>
                  setConfig((prev) => ({ ...prev, proxyEnabled: e.target.checked }))
                }
                className="w-4 h-4 accent-blue-500 rounded"
              />
              <span>تفعيل خادم البروكسي للتحميلات والمستودعات</span>
            </label>

            {safeConfig.proxyEnabled && (
              <div className="grid grid-cols-3 gap-3">
                <div className="col-span-2 space-y-1">
                  <label htmlFor="cfg-proxy-host" className="block text-xs text-slate-400">
                    عنوان البروكسي
                  </label>
                  <input
                    id="cfg-proxy-host"
                    type="text"
                    value={safeConfig.proxyHost}
                    onChange={(e) =>
                      setConfig((prev) => ({ ...prev, proxyHost: e.target.value }))
                    }
                    placeholder="192.168.1.10"
                    dir="ltr"
                    className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-1.5 text-xs font-mono text-slate-100 outline-none focus:border-blue-500"
                  />
                </div>
                <div className="space-y-1">
                  <label htmlFor="cfg-proxy-port" className="block text-xs text-slate-400">
                    المنفذ
                  </label>
                  <input
                    id="cfg-proxy-port"
                    type="number"
                    value={safeConfig.proxyPort}
                    onChange={(e) =>
                      setConfig((prev) => ({ ...prev, proxyPort: Number(e.target.value) }))
                    }
                    dir="ltr"
                    className="w-full bg-[#090d16] border border-slate-700 rounded-lg px-3 py-1.5 text-xs font-mono text-slate-100 outline-none focus:border-blue-500"
                  />
                </div>
              </div>
            )}
          </div>
        </div>

        {/* RAM Budget + JSON Output */}
        <div className="lg:col-span-7 min-w-0 space-y-6">
          <div className="bg-[#111827] border border-slate-800 rounded-xl p-6 space-y-4">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <h3 className="text-sm font-semibold text-slate-200">تقدير استهلاك ذاكرة XDR RAM</h3>
              <span className="font-mono text-xs text-slate-400 tabular-nums" dir="ltr">
                {memoryReport.availableHomebrewMb} MB / {memoryReport.totalPs3XdrRamMb} MB
              </span>
            </div>

            <div className="grid grid-cols-2 sm:grid-cols-4 gap-4 pt-2">
              <div>
                <div className="text-xs text-slate-400">مكدس الخيوط</div>
                <div className="text-base font-mono font-semibold text-slate-100 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">{memoryReport.workerThreadStacksKb} KB</span>
                </div>
              </div>
              <div>
                <div className="text-xs text-slate-400">حواجز التحميل</div>
                <div className="text-base font-mono font-semibold text-slate-100 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">{memoryReport.downloadBuffersKb} KB</span>
                </div>
              </div>
              <div>
                <div className="text-xs text-slate-400">الاستهلاك المقدر</div>
                <div className="text-base font-mono font-semibold text-blue-400 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">{memoryReport.estimatedUsedMb} MB</span>
                </div>
              </div>
              <div>
                <div className="text-xs text-slate-400">الهامش الحر المتبقي</div>
                <div className="text-base font-mono font-semibold text-emerald-400 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">{memoryReport.headroomMb} MB</span>
                </div>
              </div>
            </div>
          </div>

          <div className="bg-[#0b101b] border border-slate-800 rounded-xl overflow-hidden">
            <div className="px-5 py-3 bg-[#111827] border-b border-slate-800 flex flex-wrap items-center justify-between gap-2">
              <span className="font-mono text-xs text-slate-300 truncate max-w-full" dir="ltr">
                /dev_hdd0/game/OMNI00001/USRDIR/config.json
              </span>
              <button
                type="button"
                onClick={handleCopyJson}
                className="inline-flex items-center gap-1.5 px-3 py-1.5 text-xs font-medium text-slate-200 bg-slate-800 hover:bg-slate-700 rounded-md transition-colors cursor-pointer shrink-0"
              >
                {copiedJson ? (
                  <>
                    <Check className="w-3.5 h-3.5 text-emerald-400" aria-hidden="true" />
                    <span>تم نسخ JSON</span>
                  </>
                ) : (
                  <>
                    <Copy className="w-3.5 h-3.5" aria-hidden="true" />
                    <span>نسخ JSON</span>
                  </>
                )}
              </button>
            </div>
            <pre className="p-5 text-xs font-mono text-slate-200 overflow-x-auto leading-6" dir="ltr">
              {jsonOutput}
            </pre>
          </div>
        </div>
      </div>
    </div>
  );
}
