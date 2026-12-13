export type ModuleId =
  | 'core'
  | 'store'
  | 'download'
  | 'fs'
  | 'hardware'
  | 'ui'
  | 'servers'
  | 'backup';

export interface SubsystemModule {
  id: ModuleId;
  index: string;
  titleAr: string;
  titleEn: string;
  folder: string;
  phase: number;
  phaseStatus: 'completed' | 'planned';
  featureCount: number;
  summaryAr: string;
  features: string[];
  dependencies: string[];
}

export const SUBSYSTEM_MODULES: SubsystemModule[] = [
  {
    id: 'core',
    index: '00',
    titleAr: 'نواة النظام والبناء',
    titleEn: 'Core Runtime & CI',
    folder: 'include/core · source/core',
    phase: 1,
    phaseStatus: 'completed',
    featureCount: 0,
    summaryAr: 'التأسيس المعماري: إدارة الإعدادات ذرياً، مجمع خيوط PSL1GHT، مسجل الأحداث الدوار، وناقل الأحداث الداخلي.',
    features: [
      'ConfigManager عبر cJSON و sysFs في USRDIR/config.json',
      'ThreadPool متوافق مع sysThreadCreate و sysMutex و sysCond',
      'Logger دوار (512KB) يكتب إلى USRDIR/omnilib.log',
      'EventBus بنمط Pub/Sub فوري ومؤجل لربط الوحدات السبع',
      'Makefile بمعيار C++17 وربط SDL2/CURL/mbedTLS/zlib/cJSON',
      'GitHub Actions CI عبر حزمة ps3dev/ps3dev الرسمية لإخراج OmniLibPro.pkg',
    ],
    dependencies: ['PSL1GHT', 'cJSON', 'SDL2', 'sysFs'],
  },
  {
    id: 'store',
    index: '01',
    titleAr: 'المتجر والمستودعات',
    titleEn: 'Store & Repositories',
    folder: 'include/store · source/store',
    phase: 2,
    phaseStatus: 'completed',
    featureCount: 8,
    summaryAr: 'منظومة استعراض وتحديث الحزم من مستودعات متعددة مع كاش أوفلاين، مفضلة، قوائم مخصصة، وفحص PARAM.SFO.',
    features: [
      'دعم المستودعات المتعددة (repos.json + cJSON)',
      'كاش أوفلاين محلي تحت USRDIR/cache',
      'بحث فوري غير حساس لحالة الأحرف (Title / Description / Title ID)',
      'فلترة حسب القسم والتوافق (HEN/CFW/Both) والحجم',
      'المفضلة والقوائم المخصصة وسجل التحميلات',
      'كاشف التحديثات عبر قراءة PARAM.SFO الثنائية',
      'فاحص ترويسة PKG (أول 256 بايت وتوقيع 0x7FPKG)',
      'تجهيز الحزم والتحقق قبل التثبيت',
    ],
    dependencies: ['libcurl', 'cJSON', 'EventBus'],
  },
  {
    id: 'download',
    index: '02',
    titleAr: 'محرك التحميل المتقدم',
    titleEn: 'Download Engine',
    folder: 'include/network · source/network',
    phase: 2,
    phaseStatus: 'completed',
    featureCount: 8,
    summaryAr: 'محرك تنزيل متوازي يدعم Pause/Resume عبر Range، محدد السرعة، المرايا، تحقق SHA-256، وتقسيم FAT32.',
    features: [
      'طابور تحميل غير محدود (std::deque) محمي بـ Mutex عبر ThreadPool',
      'إيقاف مؤقت واستئناف حقيقي عبر CURLOPT_RESUME_FROM_LARGE',
      'محدد السرعة عبر CURLOPT_MAX_RECV_SPEED_LARGE',
      'إعادة المحاولة التلقائية (3 مرات) + التحويل التلقائي للمرايا',
      'التحقق من بصمة SHA-256 عبر mbedTLS + فحص PKG',
      'تقسيم ملفات FAT32 (>4GB) بصيغة .666xx',
      'Streaming Buffers بحجم 64KB لحماية الذاكرة',
      'تحديثات السرعة و ETA عبر EventBus كل 250ms',
    ],
    dependencies: ['libcurl', 'mbedtls', 'ThreadPool'],
  },
  {
    id: 'fs',
    index: '03',
    titleAr: 'مستكشف الملفات والأرشيف',
    titleEn: 'File Explorer & Archive',
    folder: 'include/fs · source/fs',
    phase: 3,
    phaseStatus: 'completed',
    featureCount: 9,
    summaryAr: 'متصفح ملفات مزدوج اللوحات عبر sysFs مع فك وضغط ZIP و TAR.GZ ومحرر PARAM.SFO ومحرر نصوص وعارض صور ومنظف التخزين.',
    features: [
      'متصفح مزدوج اللوحات (LeftPane / RightPane) مع كشف dev_hdd0 و dev_usb و dev_bdvd',
      'نسخ ونقل وحذف متكرر بالخلفية عبر ThreadPool وحماية صارمة لمسارات dev_flash',
      'إعادة تجميع ملفات FAT32 المقسمة (.66600+) تلقائياً عند النقل إلى القرص الداخلي',
      'فك ضغط ZIP (Deflate/Store) و TAR.GZ (USTAR) وضغط المجلدات إلى ZIP عبر zlib',
      'قارئ ومحرر PARAM.SFO ثنائي بتحويل Endian آمن لمعالجات Cell Big-Endian',
      'محرر نصوص CFG/JSON/XML/INI/LOG بنظام صفحات الأسطر ومخازن 64KB',
      'عارض صور PNG/JPG/BMP عبر SDL2_image و RSX مع Zoom و Pan بالأنالوج',
      'منظف ذكي لمخلفات tmp و cache و .part و PKG التالفة والملفات المكررة',
      'تقارير المساحات الحرة وصلاحيات sysFs عبر EventBus',
    ],
    dependencies: ['sysFs', 'zlib', 'SDL2_image'],
  },
  {
    id: 'hardware',
    index: '04',
    titleAr: 'مراقب العتاد',
    titleEn: 'Hardware Monitor',
    folder: 'include/hardware · source/hardware',
    phase: 4,
    phaseStatus: 'completed',
    featureCount: 8,
    summaryAr: 'مراقبة حرارة CELL/RSX باستراتيجية CFW/HEN المزدوجة، التحكم اليدوي والديناميكي بالمروحة، فحص DualShock 3، تحليل الذاكرة والتخزين، تشخيص الشبكة، وأوامر الطاقة الآمنة.',
    features: [
      'قراءة CELL و RSX (°C/°F) عبر syscall 383 على CFW و webMAN HTTP الآمن على HEN',
      'التحكم اليدوي بالمروحة (25%-95%) أو الديناميكي التلقائي تحت هدف ConfigManager',
      'بث تنبيه ThermalWarning عبر EventBus فور تجاوز 75°C',
      'مراقبة XDR RAM 256MB وخريطة استهلاك مجلدات /dev_hdd0 بالخلفية',
      'كشف إصدار الفيرموير ونوع التعديل (CFW/HEN) وإخفاء IDPS/PSID تلقائياً',
      'فاحص DualShock 3: الأزرار التناظرية، انحراف العصي، Sixaxis، ومحركي الاهتزاز',
      'مشخّص الشبكة (netCtlGetInfo: Wi-Fi/Ethernet, IP, RSSI) وقياس Latency',
      'مدير الطاقة المؤكدة (Soft/Hard Reboot, Shutdown, Exit to XMB) مع حفظ الحالة',
    ],
    dependencies: ['lv2', 'libcurl', 'netctl', 'io'],
  },
  {
    id: 'ui',
    index: '05',
    titleAr: 'محرك الواجهة 60FPS',
    titleEn: 'UI Engine 60FPS',
    folder: 'include/ui · source/ui',
    phase: 5,
    phaseStatus: 'completed',
    featureCount: 8,
    summaryAr: 'واجهة XMB بسرعة 60FPS (1280x720 / 1080p) مع أمواج متحركة، تشكيل عربي RTL كامل، ثيمات JSON، كاش أغلفة LRU آمن للخيوط، أصوات SDL2_mixer، ولوحة مفاتيح PS3 OSK.',
    features: [
      'معالج ArabicShaper لتشكيل الحروف وربط لا/لأ/لإ/لآ وعكس RTL مع حماية الأرقام و LTR',
      'محرك ThemeEngine لـ 4 ثيمات (XMB Classic Blue, AMOLED Dark, Cyber Neon, Crimson Pro) + theme.json',
      'كاش TextureCache ثنائي (قرص + RAM LRU بسقف 45 صورة/40MB) مع رفع SDL_Texture حصرياً على الخيط الرئيسي',
      'تكامل PS3 SystemOSK الأصلي عبر sysutil/osk.h مع لوحة مفاتيح بديلة مدمجة عربية/إنجليزية',
      'محرك SoundEngine عبر SDL2_mixer لأصوات التنقل والتنبيهات مع الكتم ومستوى الصوت في ConfigManager',
      'محرك Renderer بدقة 1280x720 وأمواج XMB وتدرج الألوان ومعتم الشاشة التلقائي عند الخمول',
      'مدير UIManager لـ 5 شاشات (Store بـ 3 أنماط، Downloads، Files مع TextEditor/ImageViewer، Hardware، Settings)',
      'نظام إشعارات Toast Notifications لحظي مربوط بـ EventBus (اكتمال التحميل وتحذيرات الحرارة)',
    ],
    dependencies: ['SDL2', 'SDL2_ttf', 'SDL2_mixer', 'sysutil/osk'],
  },
  {
    id: 'servers',
    index: '06',
    titleAr: 'خوادم الشبكة والأخبار',
    titleEn: 'Network Servers & Feeds',
    folder: 'include/network · source/network',
    phase: 6,
    phaseStatus: 'completed',
    featureCount: 6,
    summaryAr: 'خادم FTP غير حاجب (2121) وخادم HTTP مصغر (8080) لرفع حزم PKG عبر المتصفح وقارئ RSS/Atom ومزامنة الملف الشخصي.',
    features: [
      'FtpServer غير حاجب: USER/PASS/SYST/FEAT/PWD/CWD/PASV/LIST/RETR/STOR/DELE/MKD/RNFR/RNTO',
      'نقل 64KB متدفق وحماية مسارات النظام الحساسة (dev_flash) مع بث الحالة عبر EventBus',
      'HttpServer على المنفذ 8080 مع لوحة ويب متجاوبة وواجهة GET /api/status لحالة العتاد والطابور',
      'استقبال POST /upload (multipart/raw) وتدفق حزم .pkg مباشرة إلى /dev_hdd0/packages/',
      'FeedManager لجلب وتحليل خلاصات RSS/Atom XML و JSON مع تنظيف CDATA وكيانات XML',
      'تصدير واستيراد حزمة الملف الشخصي (config.json, favorites.json, repos.json) وإيقاف آمن للمقابس',
    ],
    dependencies: ['net', 'ThreadPool', 'libcurl', 'cJSON'],
  },
  {
    id: 'backup',
    index: '07',
    titleAr: 'النسخ الاحتياطي وإدارة الألعاب',
    titleEn: 'Backup, Verifier & Reports',
    folder: 'include/backup · source/backup',
    phase: 6,
    phaseStatus: 'completed',
    featureCount: 7,
    summaryAr: 'نسخ واستعادة Savedata و Trophy، فحص سلامة ألعاب GAMES و PS3ISO، تنظيف حزم PKG التالفة، وتصدير تقارير JSON/TXT.',
    features: [
      'BackupManager: فحص حسابات /dev_hdd0/home وقراءة عناوين Savedata و Trophy من PARAM.SFO',
      'نسخ احتياطي إلى /dev_usb000/OMNI_BACKUP/ مع خيار الضغط .zip عبر ArchiveManager',
      'استعادة انتقائية آمنة للتخزينات والجوائز مع التحقق من المستخدم المستهدف',
      'GameVerifier: التحقق من مجلدات JB (/dev_hdd0/GAMES: PARAM.SFO + EBOOT.BIN)',
      'التحقق من ملفات /dev_hdd0/PS3ISO عبر فحص توقيع ISO9660 CD001 عند الإزاحة 0x8000',
      'فحص وتنظيم /dev_hdd0/packages/ وإزالة الحزم التالفة والمكررة عبر PkgInspector',
      'ReportExporter لتوليد تقارير omnilib_report.json و omnilib_report.txt الشاملة',
    ],
    dependencies: ['sysFs', 'zlib', 'cJSON', 'SfoParser'],
  },
];

export interface SimulatorConfig {
  language: 'ar' | 'en';
  theme: 'xmb_obsidian' | 'xmb_crimson' | 'xmb_midnight';
  fanMode: 'syscon' | 'manual' | 'dynamic';
  manualFanSpeedPercent: number;
  targetMaxTempC: number;
  workerThreads: number;
  maxConcurrentDownloads: number;
  maxDownloadSpeedKbps: number;
  ftpPort: number;
  httpPort: number;
  ftpAutoStart: boolean;
  httpAutoStart: boolean;
  proxyEnabled: boolean;
  proxyHost: string;
  proxyPort: number;
}

export const DEFAULT_SIMULATOR_CONFIG: SimulatorConfig = {
  language: 'ar',
  theme: 'xmb_obsidian',
  fanMode: 'dynamic',
  manualFanSpeedPercent: 40,
  targetMaxTempC: 68,
  workerThreads: 3,
  maxConcurrentDownloads: 2,
  maxDownloadSpeedKbps: 0,
  ftpPort: 2121,
  httpPort: 8080,
  ftpAutoStart: false,
  httpAutoStart: false,
  proxyEnabled: false,
  proxyHost: '',
  proxyPort: 8080,
};

export function clampConfig(input: SimulatorConfig): SimulatorConfig {
  return {
    ...input,
    manualFanSpeedPercent: Math.min(95, Math.max(20, Math.round(input.manualFanSpeedPercent))),
    targetMaxTempC: Math.min(80, Math.max(55, Math.round(input.targetMaxTempC))),
    workerThreads: Math.min(6, Math.max(1, Math.round(input.workerThreads))),
    maxConcurrentDownloads: Math.min(4, Math.max(1, Math.round(input.maxConcurrentDownloads))),
    maxDownloadSpeedKbps: Math.max(0, Math.round(input.maxDownloadSpeedKbps)),
    ftpPort: input.ftpPort >= 1 && input.ftpPort <= 65535 ? Math.round(input.ftpPort) : 2121,
    httpPort: input.httpPort >= 1 && input.httpPort <= 65535 ? Math.round(input.httpPort) : 8080,
    proxyPort: input.proxyPort >= 1 && input.proxyPort <= 65535 ? Math.round(input.proxyPort) : 8080,
  };
}

export interface MemoryBudgetReport {
  totalPs3XdrRamMb: number;
  osReservedMb: number;
  availableHomebrewMb: number;
  mainThreadStackKb: number;
  workerThreadStacksKb: number;
  downloadBuffersKb: number;
  loggerAndEventBusKb: number;
  sdlAndUiCacheMb: number;
  estimatedUsedMb: number;
  headroomMb: number;
}

export function calculatePs3MemoryBudget(config: SimulatorConfig): MemoryBudgetReport {
  const safe = clampConfig(config);
  const totalPs3XdrRamMb = 256;
  const osReservedMb = 44; // GameOS / LV2 kernel footprint
  const availableHomebrewMb = totalPs3XdrRamMb - osReservedMb;

  const mainThreadStackKb = 1024; // SYS_PROCESS_PARAM(1001, 0x100000)
  const workerThreadStacksKb = safe.workerThreads * 128; // ThreadPool::kDefaultStackSize
  const downloadBuffersKb = safe.maxConcurrentDownloads * 64; // 64KB curl stream ring
  const loggerAndEventBusKb = 640; // 512KB log cap + ring + 256 queued events
  const sdlAndUiCacheMb = 24; // Framebuffers + LRU textures + FreeType glyphs

  const coreRuntimeMb =
    (mainThreadStackKb + workerThreadStacksKb + downloadBuffersKb + loggerAndEventBusKb) / 1024;
  const estimatedUsedMb = Number((coreRuntimeMb + sdlAndUiCacheMb).toFixed(2));
  const headroomMb = Number((availableHomebrewMb - estimatedUsedMb).toFixed(2));

  return {
    totalPs3XdrRamMb,
    osReservedMb,
    availableHomebrewMb,
    mainThreadStackKb,
    workerThreadStacksKb,
    downloadBuffersKb,
    loggerAndEventBusKb,
    sdlAndUiCacheMb,
    estimatedUsedMb,
    headroomMb,
  };
}

export function serializeSimulatorConfigJson(config: SimulatorConfig): string {
  const safe = clampConfig(config);
  return JSON.stringify(
    {
      schemaVersion: 1,
      language: safe.language,
      theme: safe.theme,
      rtlEnabled: safe.language === 'ar',
      hardware: {
        fanMode: safe.fanMode,
        manualFanSpeedPercent: safe.manualFanSpeedPercent,
        targetMaxTempC: safe.targetMaxTempC,
      },
      proxy: {
        enabled: safe.proxyEnabled,
        host: safe.proxyHost,
        port: safe.proxyPort,
        username: '',
        password: '',
      },
      network: {
        ftpPort: safe.ftpPort,
        httpPort: safe.httpPort,
        ftpAutoStart: safe.ftpAutoStart,
        httpAutoStart: safe.httpAutoStart,
      },
      downloads: {
        downloadDir: '/dev_hdd0/packages',
        fat32SplitSizeBytes: 4294901760,
        maxConcurrentDownloads: safe.maxConcurrentDownloads,
        maxDownloadSpeedKbps: safe.maxDownloadSpeedKbps,
        workerThreads: safe.workerThreads,
      },
      repositories: [
        {
          id: 'official_hb',
          name: 'OmniLib Official Homebrew',
          url: 'https://example.invalid/omnilib/repo.json',
          enabled: true,
        },
        {
          id: 'community_tools',
          name: 'PS3 Utilities Mirror',
          url: 'https://example.invalid/omnilib/tools.json',
          enabled: true,
        },
      ],
      rssFeeds: ['https://example.invalid/omnilib/news.rss'],
    },
    null,
    2
  );
}

export function getTotalFeatureCount(): number {
  return SUBSYSTEM_MODULES.reduce((sum, mod) => sum + mod.featureCount, 0);
}
