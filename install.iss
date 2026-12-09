; ============================================================
; memoc 安装包脚本 (Inno Setup 6)
; 用法：装好 Inno Setup 6 后，运行本目录的「一键打包安装包.bat」
;       或直接: ISCC.exe install.iss
; 产物：installer\memoc-Setup.exe
;
; 打包口径（2026-11-03 修订）：
;   ① 程序运行资源 = 交付根 {#BuildDir}（build\release，由 scripts\build.ps1 产出）
;      —— 将来改交付目录只需改这一行。
;   ② 运行配置     = **入库真源**（src\.memoc\ 与 src\storage\...\）
;      🔴 不能从交付根取 .memoc：交付目录的 .memoc 已被程序运行期写入
;         （registry.db 里存明文 API Key、workspace、trash、用户 skills），
;         递归收进去会把开发机状态与**密钥**打进安装包。
;   ③ 安装目录必须**用户可写**：程序的数据根 = <exeDir>\.memoc\workspace、
;      日志根 = <exeDir>\logs（src\storage\product\register\paths\paths.cpp:51-60）
;      ⇒ 装到 {autopf}（C:\Program Files）时普通用户写不了 ⇒ 程序起不来。
;      故默认装到 {localappdata}\Programs\memoc，且安装不要求管理员权限。
;   ④ 桌面快捷方式用 {userdesktop}（当前用户桌面）：{commondesktop}（公共桌面）
;      只有管理员能写，而本包是 lowest 权限 ⇒ 写它会报
;      「IPersistFile::Save failed, code 0x80070005（拒绝访问）」。
;
; 测试包（验证闸门用，与正式包隔离，避免动到用户已装的正式版）：
;   验证闸门把本文件复制成 install_test_<tag>.iss 并把 TestTag 替换成唯一串，
;   再用 ISCC /DTestBuild=1 编它 ⇒ AppId=memoc-test-<tag>、装到 ...\memoc-test-<tag>。
;   🔴 AppId 与目录**必须带唯一 tag**：并发跑闸门时（同一台机器两个会话），
;      同 AppId 的第二个安装会把第一个当"旧版本"卸载掉 ⇒ 互相拆台。
;   🔴 ISPP 会**解析** #ifdef 为假的分支（只是不执行里面的 #define），所以 TestTag
;      必须**总有定义**，否则 `{#TestTag}` 会报 "Unknown constant"。
;   正式包 AppId 固定 = memoc（= Inno 默认，注册表键 memoc_is1）⇒ 正式包升级时
;      能识别已装的旧版并替换，不会并存两份。
; ============================================================

#define BuildDir "build\release"
#define TestTag "default"

[Setup]
; 🔴 这里用「节内 #ifdef + 符号直接引用」而不是「#define 一个中间常量再引用」：
;    ISPP **不支持在 #define 的值里嵌套 {#...}**（实测报 Unknown constant "#A"）。
;    所以 TestTag 必须直接写在这里，且总要有定义（默认 "default"）。
#ifdef TestBuild
AppId=memoc-test-{#TestTag}
DefaultDirName={localappdata}\Programs\memoc-test-{#TestTag}
OutputBaseFilename=memoc-test-Setup-{#TestTag}
#else
AppId=memoc
DefaultDirName={localappdata}\Programs\memoc
OutputBaseFilename=memoc-Setup
#endif
AppName=memoc
AppVersion=1.34.4
AppPublisher=ProcGroup
AppVerName=memoc 1.34.4
DefaultGroupName=memoc
OutputDir=installer
SetupIconFile=app.ico
Compression=lzma2
SolidCompression=yes
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
UninstallDisplayIcon={app}\memoc.exe
WizardStyle=modern

; ------- 运行必需文件 -------
[Files]
; exe：memoc.exe（主程序）+ node.exe（子进程宿主）+ ag.exe / agent_cli.exe / memoc_cu.exe
Source: "{#BuildDir}\*.exe";   DestDir: "{app}"; Flags: ignoreversion
; dll：libcef / chrome_elf / dxcompiler / dxil / vk_swiftshader / vulkan-1 / libssl-3-x64 / libcrypto-3-x64 / memoc_grep
Source: "{#BuildDir}\*.dll";   DestDir: "{app}"; Flags: ignoreversion
; CEF 数据：v8_context_snapshot.bin / icudtl.dat / resources.pak / chrome_*_percent.pak
Source: "{#BuildDir}\*.bin";   DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\*.dat";   DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\*.pak";   DestDir: "{app}"; Flags: ignoreversion
; json：vk_swiftshader_icd.json（排除交付目录里的运行残留 agent_cli_result.json）
Source: "{#BuildDir}\*.json";  DestDir: "{app}"; Flags: ignoreversion; Excludes: "agent_cli_result.json"
; crashpad 配置：缺了它崩溃 dump 不按约定落盘
Source: "{#BuildDir}\crash_reporter.cfg"; DestDir: "{app}"; Flags: ignoreversion
; OCR 运行时（computer_ocr 进程内跑 ONNX Runtime，**无 Python 依赖**）：
;   sidecar 运行时动态加载 <app>\onnxruntime\onnxruntime.dll（load-dynamic，无编译期依赖），
;   模型在 <app>\onnxruntime\models\，版式 profile 在 <app>\ocr_profiles\。
;   缺任一件都只在调用时报「[ocr_ort_missing] / [ocr_models_missing]」。
;   源 = 交付目录（vendor\onnxruntime + external\computeruse\profiles），
;   部署实现 = scripts\build_deploy.ps1 §5.0c3。
Source: "{#BuildDir}\onnxruntime\*"; DestDir: "{app}\onnxruntime"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#BuildDir}\ocr_profiles\*"; DestDir: "{app}\ocr_profiles"; Flags: ignoreversion recursesubdirs createallsubdirs
; 内置运行时种子（vendor\ → <exeDir>\runtime\<lang>\<ver>\）：
;   「语言与版本」页把这里的版本标为「内置」（口径见 src\.memoc\runtime_catalog.yaml 的 builtin_seed）。
;   源清单 = scripts\runtime_seeds.json，部署实现 = scripts\build_deploy.ps1 §5.0d。
Source: "{#BuildDir}\runtime\*"; DestDir: "{app}\runtime"; Flags: ignoreversion recursesubdirs createallsubdirs
; 许可与第三方归属（Apache-2.0 第 4(a) 条：再分发须附许可副本）
Source: "LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "NOTICE"; DestDir: "{app}"; Flags: ignoreversion
; 运行配置：取**入库真源**，不取交付目录（交付目录的 .memoc 已被运行期写入，含明文 API Key）
;   agent\*.yaml：Agent 定义（新增 agent 只需往 src\.memoc\agent 放 yaml，不用改本脚本）
Source: "src\.memoc\runtime_catalog.yaml"; DestDir: "{app}\.memoc"; Flags: ignoreversion
Source: "src\.memoc\agent\*.yaml"; DestDir: "{app}\.memoc\agent"; Flags: ignoreversion
;   落库路由表：真源在 src\storage\product\bridge\event_sink\（不在 src\.memoc 下）
Source: "src\storage\product\bridge\event_sink\event_to_store.yaml"; DestDir: "{app}\.memoc\bridge"; Flags: ignoreversion
; 前端页面（CEF 以 file:// 加载 <exeDir>\dist\index.html）
Source: "{#BuildDir}\dist\*";  DestDir: "{app}\dist";    Flags: ignoreversion recursesubdirs createallsubdirs
; CEF 语言包（必须，缺失会导致 CEF 初始化失败无法启动）
Source: "{#BuildDir}\locales\*"; DestDir: "{app}\locales"; Flags: ignoreversion recursesubdirs createallsubdirs

; ------- 卸载时清理运行期残留（只清可重建的缓存与日志）-------
;   程序运行期会在 {app} 下新建：cefdata\（CEF 用户数据/缓存）、logs\（运行日志）、
;   .memoc\workspace\（**用户数据**：会话 / 项目库 / 运行时环境登记）。
;   卸载器只按安装清单删文件 ⇒ 运行期新增的这三处会留下。
;   这里只删前两处（可重建、无价值）；.memoc\workspace 里的用户数据**保留**，
;   重装后原样可用；要彻底清空请手动删该目录。
[UninstallDelete]
Type: filesandordirs; Name: "{app}\cefdata"
Type: filesandordirs; Name: "{app}\logs"

; ------- 快捷方式 -------
[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加任务:"; Flags: unchecked

[Icons]
; 🔴 桌面快捷方式必须用 {userdesktop}（当前用户桌面），**不能**用 {commondesktop}
;    （C:\Users\Public\Desktop）：公共桌面只有管理员能写，而本包是
;    PrivilegesRequired=lowest（非管理员）⇒ 2026-11-03 真机安装到这一步直接报
;    「IPersistFile::Save failed, code 0x80070005（拒绝访问）」并中断安装。
;    {group} 在 lowest 下会自动落到用户级开始菜单（{userprograms}），不需要管理员。
Name: "{group}\memoc"; Filename: "{app}\memoc.exe"
Name: "{group}\卸载 memoc"; Filename: "{uninstallexe}"
Name: "{userdesktop}\memoc"; Filename: "{app}\memoc.exe"; Tasks: desktopicon

; ------- 安装完成后运行 -------
[Run]
Filename: "{app}\memoc.exe"; Description: "运行 memoc"; Flags: nowait postinstall skipifsilent
