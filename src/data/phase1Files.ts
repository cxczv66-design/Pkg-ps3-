import readmeRaw from '../../README.md?raw';
import makefileRaw from '../../Makefile?raw';
import sfoRaw from '../../sfo.xml?raw';
import workflowRaw from '../../.github/workflows/build.yml?raw';
import configHppRaw from '../../include/core/ConfigManager.hpp?raw';
import configCppRaw from '../../source/core/ConfigManager.cpp?raw';
import threadPoolHppRaw from '../../include/core/ThreadPool.hpp?raw';
import threadPoolCppRaw from '../../source/core/ThreadPool.cpp?raw';
import loggerHppRaw from '../../include/core/Logger.hpp?raw';
import loggerCppRaw from '../../source/core/Logger.cpp?raw';
import eventBusHppRaw from '../../include/core/EventBus.hpp?raw';
import mainCppRaw from '../../source/main.cpp?raw';
import catalogTypesHppRaw from '../../include/store/CatalogTypes.hpp?raw';
import repoManagerHppRaw from '../../include/store/RepoManager.hpp?raw';
import repoManagerCppRaw from '../../source/store/RepoManager.cpp?raw';
import pkgInspectorHppRaw from '../../include/store/PkgInspector.hpp?raw';
import pkgInspectorCppRaw from '../../source/store/PkgInspector.cpp?raw';
import downloadManagerHppRaw from '../../include/network/DownloadManager.hpp?raw';
import downloadManagerCppRaw from '../../source/network/DownloadManager.cpp?raw';
import fileManagerHppRaw from '../../include/fs/FileManager.hpp?raw';
import fileManagerCppRaw from '../../source/fs/FileManager.cpp?raw';
import archiveManagerHppRaw from '../../include/fs/ArchiveManager.hpp?raw';
import archiveManagerCppRaw from '../../source/fs/ArchiveManager.cpp?raw';
import sfoParserHppRaw from '../../include/fs/SfoParser.hpp?raw';
import sfoParserCppRaw from '../../source/fs/SfoParser.cpp?raw';
import textEditorHppRaw from '../../include/fs/TextEditor.hpp?raw';
import textEditorCppRaw from '../../source/fs/TextEditor.cpp?raw';
import imageViewerHppRaw from '../../include/fs/ImageViewer.hpp?raw';
import imageViewerCppRaw from '../../source/fs/ImageViewer.cpp?raw';
import storageCleanerHppRaw from '../../include/fs/StorageCleaner.hpp?raw';
import storageCleanerCppRaw from '../../source/fs/StorageCleaner.cpp?raw';
import thermalManagerHppRaw from '../../include/hardware/ThermalManager.hpp?raw';
import thermalManagerCppRaw from '../../source/hardware/ThermalManager.cpp?raw';
import systemAnalyzerHppRaw from '../../include/hardware/SystemAnalyzer.hpp?raw';
import systemAnalyzerCppRaw from '../../source/hardware/SystemAnalyzer.cpp?raw';
import controllerTesterHppRaw from '../../include/hardware/ControllerTester.hpp?raw';
import controllerTesterCppRaw from '../../source/hardware/ControllerTester.cpp?raw';
import networkDiagHppRaw from '../../include/hardware/NetworkDiag.hpp?raw';
import networkDiagCppRaw from '../../source/hardware/NetworkDiag.cpp?raw';
import powerManagerHppRaw from '../../include/hardware/PowerManager.hpp?raw';
import powerManagerCppRaw from '../../source/hardware/PowerManager.cpp?raw';
import uiModuleHppRaw from '../../include/ui/UiModule.hpp?raw';
import arabicShaperHppRaw from '../../include/ui/ArabicShaper.hpp?raw';
import arabicShaperCppRaw from '../../source/ui/ArabicShaper.cpp?raw';
import themeEngineHppRaw from '../../include/ui/ThemeEngine.hpp?raw';
import themeEngineCppRaw from '../../source/ui/ThemeEngine.cpp?raw';
import textureCacheHppRaw from '../../include/ui/TextureCache.hpp?raw';
import textureCacheCppRaw from '../../source/ui/TextureCache.cpp?raw';
import systemOskHppRaw from '../../include/ui/SystemOSK.hpp?raw';
import systemOskCppRaw from '../../source/ui/SystemOSK.cpp?raw';
import soundEngineHppRaw from '../../include/ui/SoundEngine.hpp?raw';
import soundEngineCppRaw from '../../source/ui/SoundEngine.cpp?raw';
import rendererHppRaw from '../../include/ui/Renderer.hpp?raw';
import rendererCppRaw from '../../source/ui/Renderer.cpp?raw';
import uiManagerHppRaw from '../../include/ui/UIManager.hpp?raw';
import uiManagerCppRaw from '../../source/ui/UIManager.cpp?raw';
import networkModuleHppRaw from '../../include/network/NetworkModule.hpp?raw';
import ftpServerHppRaw from '../../include/network/FtpServer.hpp?raw';
import ftpServerCppRaw from '../../source/network/FtpServer.cpp?raw';
import httpServerHppRaw from '../../include/network/HttpServer.hpp?raw';
import httpServerCppRaw from '../../source/network/HttpServer.cpp?raw';
import feedManagerHppRaw from '../../include/network/FeedManager.hpp?raw';
import feedManagerCppRaw from '../../source/network/FeedManager.cpp?raw';
import backupModuleHppRaw from '../../include/backup/BackupModule.hpp?raw';
import backupManagerHppRaw from '../../include/backup/BackupManager.hpp?raw';
import backupManagerCppRaw from '../../source/backup/BackupManager.cpp?raw';
import gameVerifierHppRaw from '../../include/backup/GameVerifier.hpp?raw';
import gameVerifierCppRaw from '../../source/backup/GameVerifier.cpp?raw';
import reportExporterHppRaw from '../../include/backup/ReportExporter.hpp?raw';
import reportExporterCppRaw from '../../source/backup/ReportExporter.cpp?raw';

export interface ProjectFileEntry {
  path: string;
  category: 'build' | 'header' | 'source' | 'docs';
  language: 'cpp' | 'makefile' | 'yaml' | 'xml' | 'markdown';
  summaryAr: string;
  content: string;
}

export const PHASE1_FILES: ProjectFileEntry[] = [
  {
    path: 'include/network/NetworkModule.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: ملف التجميع الرئيسي لوحدة التحميل وخوادم الشبكة والأخبار',
    content: networkModuleHppRaw,
  },
  {
    path: 'include/network/FtpServer.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: خادم FTP غير حاجب عبر sys/net/socket.h ومنفذ 2121 الافتراضي',
    content: ftpServerHppRaw,
  },
  {
    path: 'source/network/FtpServer.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: تطبيق أوامر PASV/LIST/RETR/STOR/DELE/MKD/RMD/RNFR/RNTO مع حماية dev_flash',
    content: ftpServerCppRaw,
  },
  {
    path: 'include/network/HttpServer.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: خادم HTTP مصغر على المنفذ 8080 ولوحة تحكم الويب ورفع الحزم',
    content: httpServerHppRaw,
  },
  {
    path: 'source/network/HttpServer.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: GET / و GET /api/status و POST /upload لتدفق .pkg إلى /dev_hdd0/packages/',
    content: httpServerCppRaw,
  },
  {
    path: 'include/network/FeedManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: قارئ خلاصات RSS/Atom/JSON ومزامنة حزمة الإعدادات الشخصية',
    content: feedManagerHppRaw,
  },
  {
    path: 'source/network/FeedManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: تحليل XML/CDATA و JSON عبر libcurl وتصدير/استيراد config و favorites و repos',
    content: feedManagerCppRaw,
  },
  {
    path: 'include/backup/BackupModule.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: ملف التجميع الرئيسي لوحدة النسخ الاحتياطي وفحص الألعاب والتقارير',
    content: backupModuleHppRaw,
  },
  {
    path: 'include/backup/BackupManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: نسخ واستعادة Savedata و Trophy لكل حساب PS3 مع دعم الضغط ZIP',
    content: backupManagerHppRaw,
  },
  {
    path: 'source/backup/BackupManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: فحص /dev_hdd0/home وقراءة PARAM.SFO والنسخ إلى OMNI_BACKUP مع ArchiveManager',
    content: backupManagerCppRaw,
  },
  {
    path: 'include/backup/GameVerifier.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: فاحص مجلدات GAMES وملفات PS3ISO ومنظف حزم PKG التالفة والمكررة',
    content: gameVerifierHppRaw,
  },
  {
    path: 'source/backup/GameVerifier.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: التحقق من PARAM.SFO و EBOOT.BIN وتوقيع ISO9660 CD001 عند 0x8000 وتنظيف PKG',
    content: gameVerifierCppRaw,
  },
  {
    path: 'include/backup/ReportExporter.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 6: مصدر تقارير التشخيص الشاملة بصيغتي JSON و TXT',
    content: reportExporterHppRaw,
  },
  {
    path: 'source/backup/ReportExporter.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 6: تجميع بيانات العتاد والألعاب والنسخ في omnilib_report.json و omnilib_report.txt',
    content: reportExporterCppRaw,
  },
  {
    path: 'include/ui/UiModule.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: ملف التجميع الرئيسي لوحدة الواجهة الرسومية 60FPS',
    content: uiModuleHppRaw,
  },
  {
    path: 'include/ui/ArabicShaper.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: معالج تشكيل الحروف العربية (Contextual Shaping) وترتيب Bidi RTL',
    content: arabicShaperHppRaw,
  },
  {
    path: 'source/ui/ArabicShaper.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: جداول الأشكال المتصلة وربط لا/لأ/لإ/لآ وحماية مقاطع LTR والأرقام',
    content: arabicShaperCppRaw,
  },
  {
    path: 'include/ui/ThemeEngine.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: محرك الثيمات المدمجة والمخصصة عبر theme.json والوضع الليلي',
    content: themeEngineHppRaw,
  },
  {
    path: 'source/ui/ThemeEngine.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: ثيمات XMB Classic Blue و AMOLED Dark و Cyber Neon و Crimson Pro',
    content: themeEngineCppRaw,
  },
  {
    path: 'include/ui/TextureCache.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: كاش الأغلفة الثنائي (قرص + RAM LRU) بحراسة Strict Main-Thread',
    content: textureCacheHppRaw,
  },
  {
    path: 'source/ui/TextureCache.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: تحميل الخلفية عبر ThreadPool والرفع والتفريغ حصرياً على الخيط الرئيسي',
    content: textureCacheCppRaw,
  },
  {
    path: 'include/ui/SystemOSK.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: لوحة مفاتيح PS3 OSK الأصلية مع لوحة مدمجة بديلة بالعربية والإنجليزية',
    content: systemOskHppRaw,
  },
  {
    path: 'source/ui/SystemOSK.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: استدعاء sysutil/osk.h وتحويل UTF-16 ودعم DualShock 3 للوحة البديلة',
    content: systemOskCppRaw,
  },
  {
    path: 'include/ui/SoundEngine.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: محرك المؤثرات الصوتية عبر SDL2_mixer المرتبط بـ ConfigManager',
    content: soundEngineHppRaw,
  },
  {
    path: 'source/ui/SoundEngine.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: تشغيل أصوات التنقل والتأكيد والتنبيه من USRDIR/sfx بالتحكم بالصوت والكتم',
    content: soundEngineCppRaw,
  },
  {
    path: 'include/ui/Renderer.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: محرك الرسم 60FPS، الأمواج، النصوص العربية، الإشعارات، ومعتم الشاشة',
    content: rendererHppRaw,
  },
  {
    path: 'source/ui/Renderer.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: فضاء 1280x720، موجات XMB، كاش نصوص LRU، وتعتيم الخمول التلقائي',
    content: rendererCppRaw,
  },
  {
    path: 'include/ui/UIManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 5: مدير الشاشات الخمس (Store, Downloads, Files, Hardware, Settings)',
    content: uiManagerHppRaw,
  },
  {
    path: 'source/ui/UIManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 5: ربط EventBus بالتوست والأصوات والتنقل بـ L1/R1 وعرض المتجر بـ 3 أنماط',
    content: uiManagerCppRaw,
  },
  {
    path: 'include/hardware/ThermalManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 4: مراقب حرارة CELL/RSX والتحكم بالمروحة مع حراسة HEN/CFW',
    content: thermalManagerHppRaw,
  },
  {
    path: 'source/hardware/ThermalManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 4: syscall 383 للـ CFW + بديل webMAN MOD HTTP الآمن، منحنى ديناميكي وتنبيهات 75C',
    content: thermalManagerCppRaw,
  },
  {
    path: 'include/hardware/SystemAnalyzer.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 4: محلل ذاكرة 256MB وخريطة القرص وإصدار النظام وإخفاء IDPS/PSID',
    content: systemAnalyzerHppRaw,
  },
  {
    path: 'source/hardware/SystemAnalyzer.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 4: استعلام الذاكرة، حجم مجلدات GAMES/PS3ISO/game، وكشف CFW/HEN',
    content: systemAnalyzerCppRaw,
  },
  {
    path: 'include/hardware/ControllerTester.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 4: فاحص DualShock 3 وحساسية الضغط وانحراف العصي و Sixaxis والاهتزاز',
    content: controllerTesterHppRaw,
  },
  {
    path: 'source/hardware/ControllerTester.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 4: قراءة ioPadGetData وتقييم Stick Drift وتشغيل محركات ioPadSetActDirect',
    content: controllerTesterCppRaw,
  },
  {
    path: 'include/hardware/NetworkDiag.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 4: مشخّص الشبكة (Wi-Fi/Ethernet, IP, RSSI) واختبار Latency',
    content: networkDiagHppRaw,
  },
  {
    path: 'source/hardware/NetworkDiag.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 4: استخراج netCtlGetInfo وقياس زمن استجابة المستودعات بالخلفية',
    content: networkDiagCppRaw,
  },
  {
    path: 'include/hardware/PowerManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 4: مدير أوامر الطاقة (Soft/Hard Reboot, Shutdown, Exit to XMB)',
    content: powerManagerHppRaw,
  },
  {
    path: 'source/hardware/PowerManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 4: تأكيد المستخدم وحفظ ConfigManager/Logger ثم syscall 379 أو webMAN',
    content: powerManagerCppRaw,
  },
  {
    path: 'include/fs/FileManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: مستكشف الملفات الثنائي وكاشف وسائط PS3 وعمليات sysFs المتكررة',
    content: fileManagerHppRaw,
  },
  {
    path: 'source/fs/FileManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: لوحتا Left/Right، نسخ/نقل بالخلفية، حماية dev_flash، وتجميع FAT32 .666xx',
    content: fileManagerCppRaw,
  },
  {
    path: 'include/fs/ArchiveManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: محرك ضغط وفك ضغط ZIP و TAR.GZ المتوافق مع ThreadPool',
    content: archiveManagerHppRaw,
  },
  {
    path: 'source/fs/ArchiveManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: قارئ وكاتب ZIP (Deflate/Store) ومستخرج TAR.GZ عبر zlib و USTAR',
    content: archiveManagerCppRaw,
  },
  {
    path: 'include/fs/SfoParser.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: قارئ ومحرر ملفات PARAM.SFO الثنائية لمعرفات وتنسيقات PS3',
    content: sfoParserHppRaw,
  },
  {
    path: 'source/fs/SfoParser.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: تحليل توقيع 0x00505346 بتحويل Endian آمن وحفظ ذري',
    content: sfoParserCppRaw,
  },
  {
    path: 'include/fs/TextEditor.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: محرر نصوص وإعدادات مقسم بالأسطر لحماية ذاكرة 256MB',
    content: textEditorHppRaw,
  },
  {
    path: 'source/fs/TextEditor.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: فهرسة الأسطر بمقاطع 64KB وتحميل نافذة الأسطر لملفات CFG/JSON/LOG',
    content: textEditorCppRaw,
  },
  {
    path: 'include/fs/ImageViewer.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: عارض صور PNG/JPG/BMP متوافق مع RSX وتكبير وتحريك بالأنالوج',
    content: imageViewerHppRaw,
  },
  {
    path: 'source/fs/ImageViewer.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: تحميل SDL2_image وإدارة نسيج RSX والتحكم بالـ Zoom والـ Pan',
    content: imageViewerCppRaw,
  },
  {
    path: 'include/fs/StorageCleaner.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 3: منظف الملفات المؤقتة والحزم التالفة والملفات المكررة',
    content: storageCleanerHppRaw,
  },
  {
    path: 'source/fs/StorageCleaner.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 3: فحص tmp و cache و .part ومقارنة التكرار ببصمة FNV-1a 64KB',
    content: storageCleanerCppRaw,
  },
  {
    path: 'include/store/CatalogTypes.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 2: هياكل CatalogItem و RepoSource والفئات والتوافق والتحديثات',
    content: catalogTypesHppRaw,
  },
  {
    path: 'include/store/RepoManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 2: واجهة المستودعات والكاش والبحث والمفضلة وفحص PARAM.SFO',
    content: repoManagerHppRaw,
  },
  {
    path: 'source/store/RepoManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 2: جلب JSON عبر libcurl، تحليل cJSON، كاش أوفلاين، وكاشف التحديثات',
    content: repoManagerCppRaw,
  },
  {
    path: 'include/store/PkgInspector.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 2: واجهة فاحص ترويسة ملفات PKG (أول 256 بايت)',
    content: pkgInspectorHppRaw,
  },
  {
    path: 'source/store/PkgInspector.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 2: التحقق من توقيع 0x7FPKG واستخراج Content ID و Title ID والسلامة',
    content: pkgInspectorCppRaw,
  },
  {
    path: 'include/network/DownloadManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 2: طابور التحميل، Pause/Resume، محدد السرعة، والمرايا',
    content: downloadManagerHppRaw,
  },
  {
    path: 'source/network/DownloadManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 2: libcurl Range، إعادة المحاولة، تحقق SHA-256، تقسيم FAT32، وتحديثات 250ms',
    content: downloadManagerCppRaw,
  },
  {
    path: 'include/core/ConfigManager.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 1: واجهة مدير الإعدادات المتزامن وحفظها في USRDIR/config.json',
    content: configHppRaw,
  },
  {
    path: 'source/core/ConfigManager.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 1: تطبيق cJSON والكتابة الذرية عبر sysFsOpen/sysFsRename',
    content: configCppRaw,
  },
  {
    path: 'include/core/ThreadPool.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 1: واجهة مجمع الخيوط المتوافق مع sysThreadCreate و sysMutex',
    content: threadPoolHppRaw,
  },
  {
    path: 'source/core/ThreadPool.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 1: إدارة خيوط PPU وحجم المكدس 128KB وقفل sysCond',
    content: threadPoolCppRaw,
  },
  {
    path: 'include/core/Logger.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 1: واجهة مسجل الأحداث الدوار ومستويات التتبع ووحدات الماكرو',
    content: loggerHppRaw,
  },
  {
    path: 'source/core/Logger.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'المرحلة 1: الكتابة الآمنة إلى omnilib.log مع تدوير تلقائي عند 512KB',
    content: loggerCppRaw,
  },
  {
    path: 'include/core/EventBus.hpp',
    category: 'header',
    language: 'cpp',
    summaryAr: 'المرحلة 1: ناقل أحداث Pub/Sub فوري ومؤجل لربط الوحدات السبع دون تداخل',
    content: eventBusHppRaw,
  },
  {
    path: 'source/main.cpp',
    category: 'source',
    language: 'cpp',
    summaryAr: 'نقطة البداية: تهيئة PSL1GHT و RepoManager و DownloadManager وحلقة 60FPS',
    content: mainCppRaw,
  },
  {
    path: 'Makefile',
    category: 'build',
    language: 'makefile',
    summaryAr: 'ملف البناء C++17 وربط SDL2 و libcurl و mbedTLS و zlib و cJSON لإخراج .pkg',
    content: makefileRaw,
  },
  {
    path: '.github/workflows/build.yml',
    category: 'build',
    language: 'yaml',
    summaryAr: 'مسار GitHub Actions لبناء المشروع عبر حزمة ps3dev/ps3dev الرسمية على ubuntu-latest',
    content: workflowRaw,
  },
  {
    path: 'sfo.xml',
    category: 'build',
    language: 'xml',
    summaryAr: 'واصف حزمة PS3 الرسمي لمعرف OMNI00001',
    content: sfoRaw,
  },
  {
    path: 'README.md',
    category: 'docs',
    language: 'markdown',
    summaryAr: 'توثيق الهيكل الكامل والوحدات السبع الـ 54 ميزة',
    content: readmeRaw,
  },
];
