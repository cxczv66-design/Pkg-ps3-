import { useState } from 'react';
import { ArrowLeft, FolderTree, Layers } from 'lucide-react';
import { SUBSYSTEM_MODULES, getTotalFeatureCount, type SubsystemModule } from '../utils/projectIndex';

interface OverviewSectionProps {
  onOpenFiles: (categoryFilter?: 'all' | 'build' | 'header' | 'source' | 'docs') => void;
}

export function OverviewSection({ onOpenFiles }: OverviewSectionProps) {
  const [filter, setFilter] = useState<'all' | 'phase1_4' | 'phase5_6'>('all');
  const [selectedModule, setSelectedModule] = useState<SubsystemModule>(SUBSYSTEM_MODULES[0]);

  const filteredModules = SUBSYSTEM_MODULES.filter((mod) => {
    if (filter === 'all') return true;
    if (filter === 'phase1_4') return mod.phase <= 4;
    return mod.phase >= 5;
  });

  const totalFeatures = getTotalFeatureCount();

  return (
    <div className="space-y-10">
      {/* Hero Summary */}
      <section className="grid grid-cols-1 lg:grid-cols-12 gap-8 items-stretch border-b border-slate-800/80 pb-10">
        <div className="lg:col-span-8 space-y-5">
          <div className="flex flex-wrap items-center gap-2 text-xs text-slate-400">
            <span>Title ID: OMNI00001</span>
            <span aria-hidden="true">·</span>
            <span>PSL1GHT C++17</span>
            <span aria-hidden="true">·</span>
            <span>المرحلة 6 مكتملة · المنظومة جاهزة بالكامل (54 ميزة)</span>
          </div>

          <h1 className="text-3xl sm:text-4xl font-bold tracking-tight text-slate-50 leading-tight max-w-2xl">
            منظومة OmniLib XMB Pro
          </h1>

          <p className="text-base text-slate-300 leading-relaxed max-w-2xl">
            بيئة عمل متكاملة لبناء حزمة PlayStation 3 Homebrew (
            <span className="font-mono text-slate-200" dir="ltr">OmniLibPro.pkg</span>) عبر سلسلة أدوات{' '}
            <span className="font-mono text-slate-200" dir="ltr">ps3dev/psl1ght</span>. تم تنفيذ النواة الأساسية بالكامل مع إدارة صارمة لذاكرة الجهاز (
            <span className="font-mono text-slate-200" dir="ltr">256MB XDR RAM</span>) ودعم أصيل للخيوط والملفات عبر{' '}
            <span className="font-mono text-slate-200" dir="ltr">sysThread</span> و{' '}
            <span className="font-mono text-slate-200" dir="ltr">sysFs</span>.
          </p>

          <div className="flex flex-wrap items-center gap-4 pt-2">
            <button
              type="button"
              onClick={() => onOpenFiles('all')}
              className="inline-flex items-center gap-2 px-5 py-2.5 text-sm font-semibold text-white bg-blue-600 hover:bg-blue-500 rounded-lg transition-colors whitespace-nowrap shrink-0 cursor-pointer"
            >
              <span>استعراض ملفات المشروع (70 ملفاً)</span>
              <ArrowLeft className="w-4 h-4" aria-hidden="true" />
            </button>
            <button
              type="button"
              onClick={() => onOpenFiles('build')}
              className="inline-flex items-center gap-2 px-5 py-2.5 text-sm font-medium text-slate-200 bg-slate-900 hover:bg-slate-800 border border-slate-700 rounded-lg transition-colors whitespace-nowrap shrink-0 cursor-pointer"
            >
              <span>فحص Makefile و CI</span>
            </button>
          </div>
        </div>

        {/* Key Specs Strip */}
        <div className="lg:col-span-4 min-w-0 bg-[#111827] border border-slate-800 rounded-xl p-6 flex flex-col justify-between">
          <div className="space-y-4">
            <h2 className="text-sm font-semibold text-slate-200">محددات البناء المستهدفة</h2>
            <dl className="grid grid-cols-2 gap-4 text-sm">
              <div>
                <dt className="text-xs text-slate-400">الوحدات المستقلة</dt>
                <dd className="text-xl font-semibold text-slate-100 tabular-nums mt-0.5">7 وحدات</dd>
              </div>
              <div>
                <dt className="text-xs text-slate-400">إجمالي الميزات</dt>
                <dd className="text-xl font-semibold text-slate-100 tabular-nums mt-0.5">{totalFeatures} ميزة</dd>
              </div>
              <div>
                <dt className="text-xs text-slate-400">سقف الذاكرة</dt>
                <dd className="text-xl font-semibold text-slate-100 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">256 MB</span>
                </dd>
              </div>
              <div>
                <dt className="text-xs text-slate-400">معدل العرض</dt>
                <dd className="text-xl font-semibold text-slate-100 tabular-nums mt-0.5">
                  <span dir="ltr" className="inline-block">60 FPS</span>
                </dd>
              </div>
            </dl>
          </div>

          <div className="pt-5 mt-5 border-t border-slate-800 text-xs text-slate-400 space-y-3">
            <div className="flex flex-col gap-1">
              <span>ملف الإعدادات (USRDIR Config)</span>
              <span className="font-mono text-slate-300 break-all" dir="ltr">
                /dev_hdd0/game/OMNI00001/USRDIR/config.json
              </span>
            </div>
            <div className="flex flex-col gap-1">
              <span>سجل التشغيل (Runtime Log)</span>
              <span className="font-mono text-slate-300 break-all" dir="ltr">
                /dev_hdd0/game/OMNI00001/USRDIR/omnilib.log
              </span>
            </div>
          </div>
        </div>
      </section>

      {/* Modules Filter & Master-Detail Grid */}
      <section className="space-y-6">
        <div className="flex flex-col sm:flex-row sm:items-center sm:justify-between gap-4">
          <div className="space-y-1">
            <h2 className="text-xl font-semibold text-slate-100">خريطة المنظومة والوحدات السبع</h2>
            <p className="text-sm text-slate-400">
              اختر أي وحدة لمراجعة مسؤولياتها والمكتبات المرتبطة بها في سلسلة ps3toolchain.
            </p>
          </div>

          <div className="inline-flex items-center gap-1 p-1 bg-slate-900 border border-slate-800 rounded-lg self-start">
            <button
              type="button"
              onClick={() => setFilter('all')}
              className={`px-3 py-1.5 text-xs font-medium rounded-md transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                filter === 'all' ? 'bg-blue-600 text-white' : 'text-slate-400 hover:text-slate-100'
              }`}
            >
              الكل ({SUBSYSTEM_MODULES.length})
            </button>
            <button
              type="button"
              onClick={() => setFilter('phase1_4')}
              className={`px-3 py-1.5 text-xs font-medium rounded-md transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                filter === 'phase1_4' ? 'bg-blue-600 text-white' : 'text-slate-400 hover:text-slate-100'
              }`}
            >
              النواة والعتاد (1–4)
            </button>
            <button
              type="button"
              onClick={() => setFilter('phase5_6')}
              className={`px-3 py-1.5 text-xs font-medium rounded-md transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                filter === 'phase5_6' ? 'bg-blue-600 text-white' : 'text-slate-400 hover:text-slate-100'
              }`}
            >
              الواجهة والشبكة والنسخ (5–6)
            </button>
          </div>
        </div>

        <div className="grid grid-cols-1 lg:grid-cols-12 gap-6 items-start">
          {/* Module List */}
          <div className="lg:col-span-5 min-w-0 space-y-2.5">
            {filteredModules.map((mod) => {
              const isSelected = selectedModule.id === mod.id;
              return (
                <button
                  key={mod.id}
                  type="button"
                  onClick={() => setSelectedModule(mod)}
                  className={`w-full text-right p-4 rounded-xl border transition-colors cursor-pointer ${
                    isSelected
                      ? 'bg-[#162033] border-blue-500/70 text-slate-50'
                      : 'bg-[#111827] border-slate-800 text-slate-300 hover:border-slate-700'
                  }`}
                >
                  <div className="flex items-center justify-between gap-3">
                    <span className="text-base font-semibold">
                      {mod.index}. {mod.titleAr}
                    </span>
                    <span className="text-xs font-mono text-slate-400 tabular-nums shrink-0">
                      {mod.phaseStatus === 'completed'
                        ? `المرحلة ${mod.phase} · جاهز`
                        : `المرحلة ${mod.phase} · ${mod.featureCount} ميزات`}
                    </span>
                  </div>
                  <div className="mt-1.5 flex items-center gap-2 text-xs text-slate-400">
                    <span className="font-mono" dir="ltr">{mod.titleEn}</span>
                    <span aria-hidden="true">·</span>
                    <span className="font-mono truncate" dir="ltr">{mod.folder}</span>
                  </div>
                </button>
              );
            })}
          </div>

          {/* Selected Module Details */}
          <div className="lg:col-span-7 min-w-0 bg-[#111827] border border-slate-800 rounded-xl p-6 space-y-6">
            <div className="flex flex-wrap items-start justify-between gap-4 border-b border-slate-800 pb-5">
              <div className="space-y-1.5">
                <div className="flex items-center gap-2 text-xs text-slate-400">
                  <Layers className="w-3.5 h-3.5 text-blue-400" aria-hidden="true" />
                  <span>{selectedModule.phaseStatus === 'completed' ? 'مكتمل ومبني بالكامل' : `مجدول للمرحلة ${selectedModule.phase}`}</span>
                  <span aria-hidden="true">·</span>
                  <span className="font-mono" dir="ltr">{selectedModule.folder}</span>
                </div>
                <h3 className="text-xl font-bold text-slate-50">
                  {selectedModule.index}. {selectedModule.titleAr}
                </h3>
              </div>
              <span className="text-sm font-mono text-slate-300 tabular-nums" dir="ltr">
                {selectedModule.titleEn}
              </span>
            </div>

            <p className="text-sm text-slate-300 leading-relaxed">{selectedModule.summaryAr}</p>

            <div className="space-y-3">
              <h4 className="text-xs font-semibold text-slate-400">المكونات والمهام المعمارية</h4>
              <ul className="space-y-2">
                {selectedModule.features.map((feat, idx) => (
                  <li key={idx} className="flex items-start gap-3 text-sm text-slate-200 py-1.5 border-b border-slate-800/60 last:border-0">
                    <span className="font-mono text-xs text-slate-500 tabular-nums pt-0.5">
                      {String(idx + 1).padStart(2, '0')}
                    </span>
                    <span>{feat}</span>
                  </li>
                ))}
              </ul>
            </div>

            <div className="pt-2 flex flex-wrap items-center justify-between gap-4 border-t border-slate-800">
              <div className="flex items-center gap-2 text-xs text-slate-400">
                <FolderTree className="w-3.5 h-3.5 text-slate-400" aria-hidden="true" />
                <span>الاعتماديات:</span>
                <span className="font-mono text-slate-200" dir="ltr">
                  {selectedModule.dependencies.join(' · ')}
                </span>
              </div>
              {selectedModule.phaseStatus === 'completed' && (
                <button
                  type="button"
                  onClick={() => onOpenFiles('header')}
                  className="text-xs font-semibold text-blue-400 hover:text-blue-300 transition-colors cursor-pointer"
                >
                  فتح ملفات النواة ←
                </button>
              )}
            </div>
          </div>
        </div>
      </section>
    </div>
  );
}
