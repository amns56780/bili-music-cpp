; bilimusic NSIS installer (Modern UI 2)
;
; Build with:
;   makensis.exe /DPAYLOAD="<staging dir>" /DOUTFILE="<setup.exe>" ^
;                /DICON="<bilimusic.ico>" /DAPPVERSION="1.0.0" bilimusic.nsi
;
; Payload layout (staged by scripts/package.ps1):
;   bilimusic.exe, bilimusic.ico, assets\, vlc\, readme.txt, bilimusic.bat

Unicode true

!include "MUI2.nsh"
!include "FileFunc.nsh"

!ifndef PAYLOAD
  !error "PAYLOAD is not defined"
!endif
!ifndef OUTFILE
  !error "OUTFILE is not defined"
!endif
!ifndef ICON
  !error "ICON is not defined"
!endif
!ifndef APPVERSION
  !define APPVERSION "1.0.0"
!endif

!define APPNAME "bilimusic"
!define APPEXE "bilimusic.exe"
!define COMPANY "amns56780"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\bilimusic"
!define UNINSTALLER "uninstall.exe"
!define APPURL "https://github.com/amns56780/bili-music-cpp"

!ifndef BITMAPDIR
  !define BITMAPDIR "."
!endif

Name "${APPNAME} ${APPVERSION}"
BrandingText "${APPNAME} ${APPVERSION}  ·  Bilibili 音乐播放器"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\bilimusic"
InstallDirRegKey HKCU "${REGKEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 64
SetDatablockOptimize on
CRCCheck on
XPStyle on

VIProductVersion "${APPVERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${APPNAME}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${APPVERSION}.0"
VIAddVersionKey /LANG=2052 "FileVersion" "${APPVERSION}.0"
VIAddVersionKey /LANG=2052 "FileDescription" "${APPNAME} 安装程序"
VIAddVersionKey /LANG=2052 "CompanyName" "${COMPANY}"
VIAddVersionKey /LANG=2052 "LegalCopyright" "Copyright (C) 2026 ${COMPANY}"
VIAddVersionKey /LANG=2052 "OriginalFilename" "bilimusic-setup.exe"

Icon "${ICON}"
UninstallIcon "${ICON}"

!define MUI_ABORTWARNING
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "${BITMAPDIR}\installer-header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "${BITMAPDIR}\installer-welcome.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "${BITMAPDIR}\installer-welcome.bmp"
!define MUI_WELCOMEPAGE_TITLE "欢迎安装 ${APPNAME} ${APPVERSION}"
!define MUI_WELCOMEPAGE_TEXT "这是一个原生 C++ 的 Bilibili 音乐播放器。$\r$\n$\r$\n安装包已内置 VLC 播放内核，无需另外安装 VLC；歌单与登录信息与 Java 版共用 %USERPROFILE%\.bilimusic。$\r$\n$\r$\n安装包还附带 VB-Audio 的 VB-CABLE 虚拟声卡（捐赠制软件，www.vb-cable.com），用于 BiliMusic 内置的「游戏内放歌」；驱动不会自动安装，会在你在 BiliMusic 里确认后启动其官方安装程序，并需要管理员授权与重启。$\r$\n$\r$\n点击「下一步」继续。"
!define MUI_DIRECTORYPAGE_TEXT_TOP "请选择 ${APPNAME} 的安装位置。$\r$\n默认安装到当前用户目录，不需要管理员权限。"
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APPEXE}"
!define MUI_FINISHPAGE_RUN_TEXT "启动 ${APPNAME}"
!define MUI_FINISHPAGE_LINK "项目主页"
!define MUI_FINISHPAGE_LINK_LOCATION "${APPURL}"
!define MUI_FINISHPAGE_NOREBOOTSUPPORT
!define MUI_UNFINISHPAGE_NOAUTOCLOSE
!define MUI_UNCONFIRMPAGE_TEXT_TOP "卸载 bilimusic 会删除程序、快捷方式与卸载项。$\r$\n$\r$\n歌单与登录信息（$PROFILE\.bilimusic）默认保留，下一步会询问。$\r$\n$\r$\nVB-CABLE 虚拟声卡是 VB-Audio 的共享驱动，本卸载程序不会自动卸载它；如不再需要，请按其官方说明运行 gamevoice\vbcable\VBCABLE_Setup_x64.exe（管理员，卸载后重启）。$\r$\n$\r$\n请不要用 HiBit 等第三方工具清理本程序的「剩余项」：它会按名字误删旧开发目录、旧备份与用户数据。"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "SimpChinese"

; 覆盖安装保护：旧版还在运行时（包括缩小到托盘）会锁住 $INSTDIR\bilimusic.exe，
; 直接 File 覆盖会弹“无法打开要写入的文件”。安装向导开始前检测并提示关闭旧实例。
Function .onInit
  ; 不用 cmd /C 管道：cmd 遇到第一个引号会剥引号，之前实测会返回 1、永远判未运行。
  ; 直接 ExecToStack tasklist 输出，再用内置 StrCpy 搜索 bilimusic.exe（不依赖提示语/编码）。
  nsExec::ExecToStack '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq bilimusic.exe" /NH'
  Pop $0
  Pop $2
  StrCpy $3 0
  StrLen $4 $2
initSearch:
  IntCmp $3 $4 initCheckDone
  StrCpy $5 $2 13 $3
  StrCmp $5 "bilimusic.exe" initDetected
  IntOp $3 $3 + 1
  Goto initSearch
initDetected:
  IfSilent closeOldSilently
  MessageBox MB_YESNO|MB_ICONEXCLAMATION|MB_DEFBUTTON1 "检测到 bilimusic 正在运行。$\r$\n$\r$\n覆盖安装前需要关闭旧版（会停止当前播放，不会改歌单/设置）。$\r$\n是否关闭旧版并继续安装？$\r$\n$\r$\n选「否」将退出安装，不会改任何文件。" IDYES closeOld IDNO initCancel
initCancel:
  Abort "安装已取消：请先退出 bilimusic，再重新运行安装包。"
closeOldSilently:
closeOld:
  nsExec::Exec '"$SYSDIR\taskkill.exe" /F /T /IM bilimusic.exe'
  Pop $0
  Sleep 300
  StrCpy $1 0
initWaitLoop:
  IntOp $1 $1 + 1
  nsExec::ExecToStack '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq bilimusic.exe" /NH'
  Pop $0
  Pop $2
  StrCpy $3 0
  StrLen $4 $2
initSearchRunning:
  IntCmp $3 $4 initCheckDone
  StrCpy $5 $2 13 $3
  StrCmp $5 "bilimusic.exe" initStillRunning
  IntOp $3 $3 + 1
  Goto initSearchRunning
initStillRunning:
  IntCmp $1 15 initCloseFailed
  Sleep 200
  Goto initWaitLoop
initCloseFailed:
  MessageBox MB_OK|MB_ICONSTOP "无法关闭正在运行的 bilimusic。$\r$\n请先在任务栏托盘退出它，再重新运行安装包。"
  Abort
initCheckDone:
FunctionEnd

Section "bilimusic（必需）" SEC_MAIN
  SectionIn RO
  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD}\*"
  WriteUninstaller "$INSTDIR\${UNINSTALLER}"

  CreateDirectory "$SMPROGRAMS\bilimusic"
  CreateShortcut "$SMPROGRAMS\bilimusic\bilimusic.lnk" "$INSTDIR\${APPEXE}" "" "$INSTDIR\bilimusic.ico" 0
  CreateShortcut "$SMPROGRAMS\bilimusic\卸载 bilimusic.lnk" "$INSTDIR\${UNINSTALLER}"

  WriteRegStr HKCU "${REGKEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${APPVERSION}"
  WriteRegStr HKCU "${REGKEY}" "Publisher" "${COMPANY}"
  WriteRegStr HKCU "${REGKEY}" "DisplayIcon" "$INSTDIR\bilimusic.ico"
  WriteRegStr HKCU "${REGKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${REGKEY}" "UninstallString" '"$INSTDIR\${UNINSTALLER}"'
  WriteRegStr HKCU "${REGKEY}" "QuietUninstallString" '"$INSTDIR\${UNINSTALLER}" /S'
  WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1

  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${REGKEY}" "EstimatedSize" "$0"
SectionEnd

Section "创建桌面快捷方式" SEC_DESKTOP
  CreateShortcut "$DESKTOP\bilimusic.lnk" "$INSTDIR\${APPEXE}" "" "$INSTDIR\bilimusic.ico" 0
SectionEnd

Section "Uninstall"
  Delete "$DESKTOP\bilimusic.lnk"
  Delete "$SMPROGRAMS\bilimusic\bilimusic.lnk"
  Delete "$SMPROGRAMS\bilimusic\卸载 bilimusic.lnk"
  ; 只删 bilimusic 自己的快捷方式（含用户固定到任务栏的同名 lnk；HiBit 曾把它算残留）
  Delete "$APPDATA\Microsoft\Internet Explorer\Quick Launch\User Pinned\TaskBar\bilimusic.lnk"
  RMDir "$SMPROGRAMS\bilimusic"

  DeleteRegKey HKCU "${REGKEY}"

  IfSilent skipDataPrompt
  MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "是否同时删除歌单与登录信息（%USERPROFILE%\.bilimusic）？$\r$\n$\r$\n默认选「否」：保留歌单数据，以后重装还能继续用。" IDNO +2
  RMDir /r "$PROFILE\.bilimusic"
  skipDataPrompt:

  RMDir /r "$INSTDIR"
  ; 卸载器自身在运行时无法删除自己：写一个临时 bat，等本进程退出后删掉整个目录
  ; 清掉上次可能残留的卸载脚本（只删本程序固定文件名的临时文件）
  Delete "$TEMP\bilimusic-uninstall.bat"
  FileOpen $9 "$TEMP\bilimusic-uninstall.bat" w
  FileWrite $9 "@echo off$\r$\n"
  FileWrite $9 "ping -n 3 127.0.0.1 >nul$\r$\n"
  FileWrite $9 "rd /s /q $\"$INSTDIR$\"$\r$\n"
  FileWrite $9 "del $\"$TEMP\bilimusic-uninstall.bat$\"$\r$\n"
  FileClose $9
  ExecShell "open" "$TEMP\bilimusic-uninstall.bat" "" SW_HIDE
SectionEnd
