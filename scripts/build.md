# build.md —— memoc 构建脚本的操作契约

> 对应脚本：`scripts/build.ps1`（Windows 唯一构建入口）、`scripts/build.sh`（Linux 唯一构建入口，见 §七）。
> 本文件是它的**操作契约**：目录契约 / 用法 / Target 语义 / 待办清单。
> **编译参数与源清单不在脚本里复述** —— 唯一真源 = 仓库根 `CMakeLists.txt` + `cmake\*.cmake`。

---

## 一、脚本职责

本脚本只做 4 件事：

1. **webui 前端**：Vite 构建 `webui\` -> `webui\dist`
2. **环境准备**：`vcvars64` + Windows SDK 兜底（受限环境下 `reg.exe` 探测失败时补齐 INCLUDE/LIB/PATH）
3. **编译**：`cmake configure` + `build`（`--config <Config> --target <按 Target 选>`）
4. **部署**：把产物与运行时依赖拷到交付目录 `build\<config>\`
   —— 实现拆到 `scripts/build_deploy.ps1`（点源执行，共享主脚本变量作用域）

> 🔴 **只改前端时用 `scripts\build_web.ps1`**（见 §三）：它只做「①前端 + dist 同步到
> `build\release\dist` 与 `build\debug\dist`」，不碰 C++ 编译与 exe 部署。

### 运行时配置真源

- **多 Agent 定义**的唯一真源 = `src\.memoc\agent\*.yaml`（保留不迁移），
  **每次编译都整体覆盖**到 `build\<config>\.memoc\`。
- **模型信息**真源 = registry.db 的 `providers` / `models` 表
  （v1.14.0 起：settings.json 已删除，不再有任何以文件形态存在的模型表）。
- 其余全部运行参数 / 界面设定的真源 = registry.db 的
  `base_config` / `agent_config` 表（键清单 = `src\storage\config_defaults.h`）。

---

## 二、目录契约

`build\` 下只有这两类目录 + 一个 logs：

```
build\release\            Release 交付目录（memoc.exe / *.dll / node.exe / dist / logs）
build\release\.memoc\     Release 运行时配置目录（agent\ / workspace\）
build\release\cmake\      Release 构建树（CMAKE_HOME_DIRECTORY = 仓库根；产物在 cmake\Release\）
build\debug\              Debug   交付目录
build\debug\.memoc\       Debug   运行时配置目录（agent\ / workspace\）
build\debug\cmake\        Debug   构建树
```

- 交付目录只放"能直接拷走运行"的东西；构建树（CMakeCache / *.vcxproj / CMakeFiles）全在
  `<config>\cmake\` 下，可整目录删除重建，绝不影响交付物。
- 🔴 **两个交付目录都由 `buildall.bat` 维护**（它编 Release + Debug 两轮）。
  只编 Release 时 `build\debug\memoc.exe` 会一直是旧文件 ⇒ **跑 debug 那份 exe = 跑旧程序**
  （2026-10-20 实测：`build\debug\memoc.exe` 落后 11 天，而 `build\debug\cmake\Debug\memoc.exe`
  是新的 ⇒ 差距全在「部署」这一步）。要确认自己跑的是哪份，看文件时间戳。
- 运行时文件配置真源 = `src\.memoc\`（入库；部署见 §5.0，与 Target 无关，每次都跑）。
- 程序侧读的是 `<exeDir>\.memoc\`（目录名常量 = `agent::kRuntimeConfigDirName`，
  `src\utils\support\settings.h`；读取点 = `agent_cli.cpp` / `ag.cpp` / `midware\agent_config_support.cpp`）：

  | 源（入库真源） | 交付位置 | 说明 |
  |---|---|---|
  | `src\.memoc\agent\*.yaml` | `build\<config>\.memoc\agent\*.yaml` | Agent 定义（🔴 用户拍板：保留不迁移）；`agent_config` 表的 `agent.agent.default_main_agent` 指向它 |
  | `src\.memoc\workspace\` | `build\<config>\.memoc\workspace\` | 本地工作目录（当前未被程序读取，见待办 T7） |

  🔴 `src\.memoc\settings.json` 已于 v1.14.0 删除：模型信息一律从 registry.db 的
  `providers`/`models` 两张表读（映射实现 = `src\storage\model_catalog.h`）。

- **agent yaml 两处都必须是当次的**（清单按目录 glob，新增 agent 不用改脚本 / CMake）：
  | 落点 | 谁负责 | 触发时机 |
  |---|---|---|
  | `build\<config>\cmake\<Config>\.memoc\agent\` | `cmake\deploy_runtime_assets.cmake`（挂在 target 依赖上，不是 POST_BUILD） | 每次编译该 target 都跑 ⇒ 只改 yaml 不重编代码也同步 |
  | `build\<config>\.memoc\agent\`（交付目录） | `build_deploy.ps1` §5.0（逐份 `Copy-Verified`，比 SHA256） | 每次 `build.ps1` 部署段 |
  🔴 别把 cmake 侧改回 POST_BUILD：POST_BUILD 只在**重新链接**时触发，改了 prompt / 白名单
  却没改代码 ⇒ 产物目录里一直是旧 yaml ⇒ 表现为「改的东西没生效」，排查时极难对上。

---

## 三、用法

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1               # Release 全量
powershell ... -File scripts\build.ps1 -Config Debug                                # Debug 全量
powershell ... -File scripts\build.ps1 -Target memoc                                # 只主程序
powershell ... -File scripts\build.ps1 -Target ag                                   # 只 ag + agent_cli
powershell ... -File scripts\build.ps1 -Clean                                       # 清构建树重配
powershell ... -File scripts\build.ps1 -SkipWeb                                     # 跳过前端
```

入口包装（与 `scripts\build.ps1` 同目录）：`buildall.bat` / `buildmemoc.bat` / `buildag.bat`。

**只构建前端**（`scripts\build_web.ps1`）：只改前端时不必全量编译 C++。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build_web.ps1              # 构建前端 + 同步 release/debug
powershell ... -File scripts\build_web.ps1 -Targets release                          # 只同步 release
powershell ... -File scripts\build_web.ps1 -SkipWeb                                  # 不跑 Vite，只同步已有 dist
```

| 脚本 | 行为 |
|---|---|
| `build_web.ps1` | 跑 Vite（`webui\dist`）⇒ **覆盖式**同步到 `build\release\dist` 与 `build\debug\dist`（两个交付目录都刷）；同步前按**路径前缀**结束占用该交付目录的 `memoc.exe` / `node.exe`（CEF 正加载 `dist\index.html`，不结束会撞「另一个程序正在使用此文件」）；同步后校验 `index.html` 在位且交付目录不旧于源（与 L0-a 同一口径）。`-SkipWeb` 只同步不构建；`-Targets` 选目标目录 |

| 包装 | 行为 |
|---|---|
| `buildall.bat` | **默认只编 Release 一轮**（`build\release\*`）—— 快，日常开发够用。`buildall.bat -Config Debug` 只编 Debug（`build\debug\*`）。`buildall.bat -Both` 编**两轮**（Release + Debug，第二轮带 `-SkipWeb` 复用第一轮的前端）—— 两份交付目录都要是当次的用它。`-Both` 与 `-Config` **互斥**，同时给会报错退出。`-SkipWeb` 跳过前端构建，`-Clean` 清构建树重配 |
| `buildmemoc.bat` | 只主程序 `memoc.exe` |
| `buildag.bat` | 只 `ag.exe` + `agent_cli.exe` |

> 🔴 **`-SkipWeb` 的语义 = 跳过 Vite 构建，不等于跳过 dist 部署**。
> 只要 `webui\dist` 存在就照常部署到交付目录 —— 否则 `buildall` 的第二轮（`-SkipWeb`）
> 会让 `build\debug\dist` 永远不存在、且 `build\release\dist` 比 `webui\dist` 旧
> ⇒ 一键回归的 **L0-a「交付目录落后于源」直接红**。

> 🔴 **三个 .bat 一律保持纯 ASCII**（无中文、无全角符号）。
> cmd.exe 读 .bat 用的是**当前 OEM 代码页**（中文 Windows = 936）；`chcp 65001` 之后的行才按 UTF-8 读，
> 而**中文的 UTF-8 字节被按 GBK 误解码时，某些字节对会变成 shell 元字符**（`|` `^` `\`）
> ⇒ 整个批处理被撕成碎片，报 `'xx' 不是内部或外部命令` / `命令语法不正确`。
> 中文说明放本文件，不放 .bat。
> 另：.bat 必须是 **CRLF** 行尾（LF-only 的 .bat 里 `goto :label` 会因标签偏移算错而找不到标签）。
>
> 🔴 **.bat 里判参数用 `findstr`，不要用 `find`**。
> Windows 的 `find` **没有 `/i` 开关**（它的开关是 `/V` `/C` `/N` `/OFF`）⇒ `find /i "xxx"` 每次都往
> stderr 打 `FIND: Parameter format not correct`，而且**errorlevel 仍是 0**
> ⇒ 后面 `if not errorlevel 1` 恒为真 ⇒ **参数检测全部失效**（`-SkipWeb` / `-Config` 都测不出来）。
> 正确写法（`findstr` 的 `/i` 大小写不敏感 + `/c:` 把以 `-` 开头的串当**字面量**）：
>
> ```bat
> echo %*|findstr /i /c:"-SkipWeb">nul
> if not errorlevel 1 set "SKIPWEB="
> ```
>
> 匹配 ⇒ errorlevel 0，不匹配 ⇒ 1，且**不往 stderr 打任何东西**。
> ⚠ 别写成 `findstr /i "-SkipWeb"`（缺 `/c:`）—— `-` 开头的串会被 findstr 当成开关，
> 报 `FINDSTR: Bad command line`。
>
> 🔴 **`.bat` 的 `echo` 行里不能有裸 `|`** —— cmd 会把它当管道分隔符 ⇒ 后半段被当成命令执行
> ⇒ 报 `'xx' 不是内部或外部命令`。要竖线就写 `^|` 或干脆换别的分隔符。
>
> 🔴 **成功路径结尾要显式 `exit /b 0`** —— `findstr` 探测在「没匹配」时留下 errorlevel=1，
> 而 `echo` / `pause` / `rem` **都不会重置 errorlevel** ⇒ 不写的话脚本构建成功也返回退出码 1。
>
> 🔴 **构建完看「[交付 exe]」那一行**（绝对路径 + 字节数 + 时间戳）——
> 「跑起来还是旧的」这类问题的第一现场就是「我跑的到底是哪一份」。

> 🔴 **构建日志重定向到文件时是 UTF-8**：用 `Get-Content -Encoding UTF8` 读。
> （`Get-Content` 默认按 OEM 代码页 936 读 ⇒ 中文全是乱码，看着像脚本输出坏了，其实文件本身没问题。
> 交互式直接看控制台不受影响 —— `buildall.bat` 里的 `chcp 65001` 就是为此。）
>
> 🔴 **exe 的修改时间 = 「最后一次真实链接」的时刻，不是「最后一次构建」的时刻。**
> MSBuild 判定 up-to-date 时**不重新链接** ⇒ 源码没变，exe 的时间戳就一直不动
> ⇒ **单看时间戳会误判成「没编译 / 还是旧的」**。
> 构建脚本现在每次都会打一行说明事实：
>
> ```
> [链接] 本次**已重新链接**：exe 重新产出（内容与时间戳都已更新）
> [链接] 本次**未重新链接**：C++ 源码无变化 ⇒ MSBuild 判定 up-to-date ⇒ exe 逐字节相同，
>        时间戳停在**最后一次真实链接**的时刻 —— 这是正常的，不等于没编译、也不是旧程序
> ```
>
> 另：**exe 只承载 C++**。改前端（`webui/src`）不会动 exe，动的是 `build\<config>\dist\`（每次 buildall 都刷新）。
> 要同时验「C++ 与前端都是当次的」，跑 `test/scripts/verify_release_exe.py`（含 SHA256 核对 + 真跑起来验新键）。

### 交付必须「拷完即校验」

`build_deploy.ps1` 里所有 exe / node.exe 的部署走 `Copy-Verified`：
拷完比 **SHA256**，源/目标不一致**直接抛错**。

理由（2026-10-20 修）：原脚本「复制成功与否一律报 `[ok] 交付`」⇒
**部署没生效时人完全看不出来**（目标被占用、路径写错、拷的是旧文件），
表现就是「跑完 buildall 启动 memoc.exe，还是旧的」。

### 运行时内置种子：已有就跳过解压/复制

`build_deploy.ps1` §5.0d 把 `vendor\` 的种子落到 `<exeDir>\runtime\<lang>\<ver>\`
（清单真源 = `scripts\runtime_seeds.json`；实现 = `scripts\runtime_seed.ps1`）。

🔴 **幂等**：目标目录里已经是「当前这份源」解出来的内容 ⇒ **跳过解压/复制**
（不删目录、不重拷 ⇒ 不会打断正在运行的程序，也不会白白重解 ~285MB）。

判据 = `<版本目录>\.memoc-seed` 里记的**源指纹** + **载荷完整性**：

| 项 | 口径 |
|---|---|
| 源指纹 | `kind=zip` ⇒ zip 文件的长度 + 修改时间；`kind=dir` ⇒ 递归文件数 + 总字节 + 最新修改时间 |
| 载荷完整性 | 目标目录的文件数 / 字节数**不少于**部署时记录的值（允许运行时新增文件，如 python 的 `__pycache__`） |
| 种子附件 | 由 `seed.assets` 单独管（源变了就单独刷新），**不计入**载荷统计 |
| 重新落地的触发 | 源指纹变了 / `.memoc-seed` 缺失或损坏 / 载荷缺了（被人删过） |

> 🔴 标记文件 `.memoc-seed` 与 `.size` 同级；`.size` 是界面「体积」的数据源（后端按名读），
> `.memoc-seed` 只有构建脚本读 ⇒ 不影响程序侧。
> 实测（真实 vendor 源）：第一轮落地 ~20.4 s，第二轮跳过 ~0.2 s。

### 杀进程只杀「自己交付目录里的」

`build.ps1` §2 按 **ExecutablePath 前缀 = 本交付目录** 过滤，杀 `memoc.exe` / `ag.exe` /
`agent_cli.exe` / **`node.exe`**。

- 不用 `taskkill /IM`（按镜像名全杀）—— 那会连**用户正在跑的正式实例**和**并发跑的测试沙箱**
  （`tmp\sbx_*`）一起杀掉。
- 必须连 **`node.exe`** 一起杀 —— app 除主程序外还拉起 CEF 的 JS 运行时 `node.exe`（交付目录里那份），
  它是**子进程**：主程序被强杀后它还活着 ⇒ 一直锁住 `build\<config>\node.exe`
  ⇒ 部署时 `Copy-Item` 撞「另一个程序正在使用此文件」⇒ 构建失败 / 部署到一半。

---

## 四、Target 语义

| Target | 含义 |
|---|---|
| `all` | 全量：`memoc` 主程序 + `ag` / `agent_cli`（含前端与部署） |
| `memoc` | 主程序 `memoc.exe`（含前端与运行时依赖部署） |
| `ag` | `ag.exe` + `agent_cli.exe`（`ag` 是 `agent_cli` 的壳，两者必须成对） |

🔴 2026-10-19：`tui` / `mcp_server` / `agent_tui` / `memoc-tui` 目标已随 apps 精简删除，
对应的 `-Target tui` 与 `buildtui.bat` 一并移除。

---

## 五、待办（已按默认口径实现，待拍板）

| 编号 | 事项 | 当前口径 |
|---|---|---|
| T1 | `settings.json` 迁入 `src\.memoc\` | ✅ 已完成并终结：v1.14.0 删除 settings.json，模型信息改由 registry.db 的 providers/models 提供 |
| T2 | Target=ag 不部署运行时文件 | 现状：§5.0 与 Target 无关，`-Target ag` 也会带上 `agent\` |
| T4 | `src\.memoc\workspace\` 是空目录，git 不跟踪空目录 | 后果：全新 clone 后该目录不存在，§5.0 也就不会创建 `build\<config>\.memoc\workspace\`。当前不改（程序侧 project_dir 为空时按 `<exeDir>\workspace\default` 兜底，会自行创建）。若需要它一定存在：往 `src\.memoc\workspace\` 放一个 `.gitkeep` |
| T7 | project_dir / 历史记录的落点 = `<exeDir>\workspace\default`（未搬进 `.memoc\`） | 现状：project_dir 未配置时兜底 `<exeDir>\workspace\default`，于是 `src\.memoc\workspace\` 被复制进交付目录后无人读取（空目录）。**默认口径：不动** project_dir（它决定 history.jsonl / sessions 的落点，属产品行为，改了要另行确认）。若要一并搬：`agent_config_support.cpp` 的 `computeProjectCandidate` + `resolveAndEnsureProjectDir` 两处 `"workspace/default"` 改成 `".memoc/workspace/default"`（2 处 1 行） |
| T5 | 交付目录里的 `.memoc\agent\*.yaml` 是"覆盖式"同步，源里删掉的 yaml 不会在交付目录里被清掉 | 默认口径：不删（见 §5.0 注释）。要完全一致就手动删 `build\<config>\.memoc\agent\` 后重编 |
| T6 | 交付目录残留 settings.json 的旧密钥 | ✅ 已终结：v1.14.0 删除 settings.json 与其中明文 apikey |
| T8 | 交付根残留旧布局文件 | 旧布局把 config.yaml / settings.json / agent\ 直接放在 `build\<config>\` 根。改成 `.memoc\` 后那些文件已无人读，但本脚本不主动删。需要时手工删 `build\<config>\{config.yaml,settings.json,agent\}` |
| T9 | 交付目录残留的 `.memoc\settings.json`（v1.14.0 起自动清） | 现状：§5.0 的清理段已在每次部署时删除 `.memoc\settings.json`（与 config*.yaml 同列） |

---

## 六、安装包（Inno Setup）打包口径

入口 = 仓库根 `一键打包安装包.bat` → `scripts\build.ps1`（Release）→ `ISCC.exe install.iss` → 产物
`installer\memoc-Setup.exe`。打包定义真源 = 仓库根 `install.iss`（**逐条列清单，不逐个文件名**）。

| 内容 | 来源 | 为什么这么取 |
|---|---|---|
| 程序运行资源（exe / dll / bin / dat / pak / json / `dist\` / `locales\`） | 交付根 `{#BuildDir}` = `build\release` | 交付目录本身就是"能直接拷走运行"的完整集合 |
| **内置运行时种子**（`runtime\<lang>\<ver>\`） | 交付根 `{#BuildDir}\runtime` | = **vendor 内容**（node.zip / python / PortableGit，由 `runtime_seeds.json` + `build_deploy.ps1` §5.0d 落地）；「语言与版本」页把它标为"内置" |
| crashpad 配置 `crash_reporter.cfg` | 交付根 | 缺了崩溃 dump 不按约定落盘 |
| **运行配置**（`runtime_catalog.yaml` / `agent\*.yaml` / `bridge\event_to_store.yaml`） | **入库真源** `src\.memoc\` + `src\storage\...\event_sink\` | 🔴 **不能从交付根取 `.memoc`**：交付目录的 `.memoc` 已被程序运行期写入（`registry.db` 里存**明文 API Key**、`workspace`、`trash`、用户 skills）⇒ 递归收进去 = 把开发机状态与密钥打进安装包 |
| 卸载清理 | `[UninstallDelete]` 只删 `cefdata\` + `logs\` | 这两处是运行期生成的纯缓存/日志；`.memoc\workspace`（**用户数据**：会话 / 项目库）**有意保留**，重装后可续用 |

🔴 **安装目录必须用户可写**：程序数据根 = `<exeDir>\.memoc\workspace`、日志根 = `<exeDir>\logs`
（`src\storage\product\register\paths\paths.cpp`）⇒ 装到 `{autopf}`（`C:\Program Files`）时普通用户
写不了 ⇒ 程序起不来。故默认 `DefaultDirName={localappdata}\Programs\memoc` + `PrivilegesRequired=lowest`。

🔴 **快捷方式也必须用户级**：`PrivilegesRequired=lowest` 下 `{commondesktop}`（`C:\Users\Public\Desktop`）
写不了（只有管理员能写）⇒ 2026-11-03 真机安装就卡在"创建快捷方式"这一步，报
`IPersistFile::Save failed, code 0x80070005（拒绝访问）`。故桌面图标用 `{userdesktop}`（当前用户桌面）；
`{group}` 在 lowest 下会自动落到用户级开始菜单，不需要管理员。

🔴 **AppId 固定写死 = `memoc`**（= Inno 默认值，注册表键 `memoc_is1`）：显式写出来是为了**升级链稳定**
—— 改 `AppName` 会让 Inno 把它当另一个产品 ⇒ 新旧两个版本并存两份。正式包与验证用的测试包靠
`/DTestBuild` 区分（测试包 AppId=`memoc-test`、装到 `...\memoc-test`），否则验证脚本装正式包时会把
本机已装的正式版**当旧版本卸载掉**。

验证闸门 = `test/scripts/verify_installer.ps1`（编测试包 → 装 → 查包内容 → 真启动一次 → 卸载查残留，见 `test/index.md` 第三节）。

### 打包前的杀软闸门（Defender 误报）

2026-11-04 事故：`D:\tools\memoc\memoc.exe` 被 Defender 判 `Behavior:Win32/Persistence.A!ml`
（`Behavior:` = 运行时行为判定，`!ml` = ML 模型）并隔离删除，卸载注册键被一并清掉。
判定资源 =「未签名 exe + 一次拉起约 10 个子进程（CEF / node.exe / agent_cli）+ 托盘常驻 + `UNINSTALL\memoc_is1`」，
属典型误报；近 3 天全机只有这一条威胁记录。

同一个二进制不同构建结果不同（11-04 05:42 的 `memoc.exe` 被隔离，16:04 重建的同源码产物通过）⇒ 判定不可预测，
不能靠"重建碰运气"。

入口 `一键打包安装包.bat` 在 `build.ps1` 之后、`ISCC` 之前强制跑 `scripts\check_release_av.ps1`：
逐个读交付 exe（触发实时扫描）→ 被拦即 `[FAIL]` 并中止打包，同时打印 `sign=` 与 `unsigned` 计数。

判定口径：`BLOCKED`（读到 `ERROR_VIRUS_INFECTED` 或异常消息含 virus）算失败；`UNREADABLE`（文件被占用等）只算 `[WARN]`，
不阻塞 —— 早期版本把"读不了"一律当失败，结果正版签名的 `node.exe` 也被判红。

🔴 闸门 ≠ 免疫：它只代表**本机这一个 Defender 库版本**的判定；用户机器库更新后仍可能命中。真正治本的两件事：

1. **Authenticode 代码签名**：签自家产物 `memoc.exe` / `ag.exe` / `agent_cli.exe` / `memoc_cu.exe` 及 `Setup.exe`
   （`node.exe` 是 Node 官方签名，`sign=Valid`，不用重签）；`install.iss` 用 `SignTool=` + `SignedUninstaller=yes`。
   未签名二进制是 ML 判定的主因。
2. **向微软提交误报**（WDSI filesubmission，选 developer / false positive）：对具体 hash 生效，每次新构建要重提。

🔴 **禁止在安装器里自动给 Defender 加排除项**。两个独立原因：
① 本机 `IsTamperProtected=True` 时脚本/注册表加排除会被拦，只有 GUI 能加，且安装器 `PrivilegesRequired=lowest` 本来就没有管理员权限；
② "程序给自己加杀软白名单" = AV exclusion abuse，是微软重点打击的行为，会把"误报"升级成更重的恶意判定。

---

## 七、Linux 构建（`scripts/build.sh`）

Windows 用 `scripts\build.ps1`，Linux 用 `scripts/build.sh`（唯一入口，同一个仓库、同一套源清单）。
两者做的是同样 4 件事：① 前端 dist ② `cmake configure` ③ 编译 ④ 部署到交付目录（拷完即校验）。

### 目录契约

```
build/linux/Release/          Release 交付目录（memoc / ag / agent_cli / libcef.so / dist / .memoc / locales）
build/linux/Release/cmake/    Release 构建树（可整目录删掉重配）
build/linux/Debug/            Debug 交付目录
build/linux/Debug/cmake/      Debug 构建树
```

交付目录与 Windows 同构、可直接 `cp -r` 拷走运行；`libcef.so` 靠 `-Wl,-rpath,$ORIGIN` 与可执行文件同目录加载。

### 用法

```bash
scripts/build.sh                     # Release：前端 + 编译 memoc + 部署
scripts/build.sh -c Debug            # Debug
scripts/build.sh -t ag               # 只 ag + agent_cli（不部署 CEF 运行时与 dist）
scripts/build.sh -t all              # memoc + ag + agent_cli
scripts/build.sh --no-web            # 跳过 Vite（复用已有 webui/dist）
scripts/build.sh --no-deploy         # 只编译不部署
scripts/build.sh -C                  # 清构建树重配
scripts/build.sh --cef-dir <目录>    # 显式指定 CEF Linux 二进制根目录
```

### CEF 根目录怎么定

探测顺序：`--cef-dir` > `$CEF_DIR_LINUX` > 仓库根 `.cef-linux` > `$HOME/cef/cef_binary_*_linux64` > `$HOME/cef`。
判据是**同时有** `Release/libcef.so` 与 `build/libcef_dll_wrapper/libcef_dll_wrapper.a`；
一个都没有时脚本直接 `[FAIL]` 并列 4 条"该改哪一格"的做法，不猜也不退化成静默跳过：
vcpkg/CEF 这类外部依赖找不到而静默继续，事后表现为一片 `undefined reference`，代价比早失败高得多。

版本要与 `include/cef_version.h` 的 `CEF_VERSION` 对上；`CMakeCache.txt` 里的变量名是 **`CEF_DIR`**
（`cmake/memoc_platform.cmake`），不是 `CEF_DIR_LINUX` —— 手工 configure 时别写错。

### 部署了什么

| 来源 | 落点 | 说明 |
|---|---|---|
| `<构建树>/memoc` `ag` `agent_cli` | `<config>/` | SHA256 拷完即校验，不一致 `[FAIL]` 退出 |
| `CEF/Release/{libcef.so, chrome-sandbox, libvk_swiftshader.so, libvulkan.so.1, vk_swiftshader_icd.json, v8_context_snapshot.bin}` | `<config>/` | 动态库必须与可执行文件同目录（rpath `$ORIGIN`） |
| `CEF/Resources/{icudtl.dat, *.pak, locales/}` | `<config>/` | 缺了 CEF 起不来 / 中文界面乱码 |
| `webui/dist` | `<config>/dist` | 程序按 `<exeDir>/dist/index.html` 加载 |
| `src/.memoc/.` | `<config>/.memoc/` | agent yaml 逐份校验；`config*.yaml` / `settings.json` 已退役，部署后主动删 |
| `src/storage/product/bridge/event_sink/event_to_store.yaml` | `<config>/.memoc/bridge/` | 缺了落库事件全退化成 oplog 告警 |

### 交付体积与运行期依赖

交付目录 **1.6 GB**，大头是 `libcef.so` 1.4 GB（官方发行版带调试信息未 strip；实测
`strip --strip-unneeded` 后 272 MB，与 Windows 的 `libcef.dll` 276 MB 相当）。
当前脚本**不做** strip —— 要做得先把 strip 过的 `libcef.so` 拷到交付目录、跑一遍
`test/scripts/linux_smoke.sh` 确认界面真渲染，再进脚本。

运行期要哪些系统库、最低发行版、显示环境与字体要求，见
`doc/product/official/app/platform_support.md` §一 1.3（含一条装齐的 `apt` 命令与 `ldd` 自查法）。

### Linux 与 Windows 的差异（写代码时要照这个分叉）

| 项 | Windows | Linux |
|---|---|---|
| node 运行时 | 交付目录自带 `node.exe`（按 exeDir 定位） | 走系统 `PATH` 里的 `node`，交付目录不带 |
| 托盘（隐藏到托盘 / 右键菜单） | `Shell_NotifyIcon` 实现 | **不提供**（`window_tray.cpp` 整体 `#ifdef _WIN32`） |
| `computer_*` 桌面自动化 | `memoc_cu.exe` 侧车（UI Automation） | **不提供**，工具调用返回"仅 Windows 实现，Linux 需接入 AT-SPI" |
| 子进程 | Job Object + 命名管道 | 进程组（`setsid`）+ Unix socket |
| 主窗 | Win32 子窗嵌 CEF | GTK3 顶层窗 + X11 |

两个 Linux 特有的**必须**（缺任一条都是全白窗，且日志里看不出原因）：

1. **GTK 顶层窗必须用默认 24 位 X visual**（`useDefaultX11Visual()`，`src/window/webview_window.cpp`）。
   GTK 3.15.1+ 默认挑 32 位 ARGB visual，而 CEF 子窗口按 24 位建 ⇒ X 建窗失败、整窗空白。
2. **`gtk_main()` 里必须挂定时器泵 CEF**（`g_timeout_add(10, PumpCefLoop, ...)` 调 `CefDoWork()`）。
   `gtk_main` 不泵 CEF 的消息循环 ⇒ 浏览器进程起来了但一帧都不渲染。

### 无显示环境（CI / 测试机）怎么跑

```bash
Xvfb :99 -screen 0 1600x1000x24 -nolisten tcp &
export DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11
cd build/linux/Release && ./memoc
```

判定"界面真的渲染出来了"不能只看进程活着（空白窗也是活着）：按像素统计看 `unique_colors`
（空白窗恒为 1 色、stddev≈0），或用 CDP 读页面真实状态（`http://127.0.0.1:9222/json/list` 拿
`dist/index.html`、`root` 子节点数、`innerText`、未捕获异常）。
永久测试脚本 = `test/scripts/linux_smoke.sh`（见 `test/index.md`）。

