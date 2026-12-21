Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "x64.nsh"

!define APP "GhostCut"
!define ARP "Software\Microsoft\Windows\CurrentVersion\Uninstall\GhostCutDev"
!define EXE "GhostCut.exe"
Name "${APP}"
OutFile "${OUTPUT}"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\${APP}"
InstallDirRegKey HKCU "${ARP}" "InstallLocation"
SetCompressor /SOLID lzma
SetCompressorDictSize 16
VIProductVersion "${GC_VERSION}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "FileDescription" "GhostCut x64 Setup"
VIAddVersionKey "ProductVersion" "${GC_VERSION}"
VIAddVersionKey "FileVersion" "${GC_VERSION}.0"
VIAddVersionKey "LegalCopyright" "GhostCut contributors"

!define MUI_ICON "..\App\icon.ico"
!define MUI_UNICON "..\App\icon.ico"
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckDestination
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXE}"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "$(DesktopOption)"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION AddDesktopShortcut
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"

Var PreviousDir
LangString DesktopOption ${LANG_ENGLISH} "Create desktop shortcut"
LangString DesktopOption ${LANG_SIMPCHINESE} "创建桌面快捷方式"
LangString Need64 ${LANG_ENGLISH} "GhostCut requires 64-bit Windows."
LangString Need64 ${LANG_SIMPCHINESE} "GhostCut 需要 64 位 Windows。"
LangString Occupied ${LANG_ENGLISH} "Choose a new or empty folder dedicated to GhostCut."
LangString Occupied ${LANG_SIMPCHINESE} "请选择一个新的或空的 GhostCut 专用文件夹。"
LangString MoveFirst ${LANG_ENGLISH} "GhostCut is already installed in $PreviousDir.$\r$\nUse that folder to update, or uninstall the current copy before changing drives or folders."
LangString MoveFirst ${LANG_SIMPCHINESE} "检测到已安装的 GhostCut 位于 $PreviousDir。$\r$\n使用原目录可以更新。若要换盘或更换目录，请先卸载旧版。"
LangString NotWritable ${LANG_ENGLISH} "Cannot write to this folder. Choose a folder your account can write to."
LangString NotWritable ${LANG_SIMPCHINESE} "无法写入此文件夹。请选择当前用户有写入权限的目录。"
LangString InUse ${LANG_ENGLISH} "Close GhostCut and finish any active exports, then try again."
LangString InUse ${LANG_SIMPCHINESE} "请等待导出完成并退出 GhostCut，然后重试。"
LangString BadRegistration ${LANG_ENGLISH} "This uninstaller does not match the registered GhostCut installation."
LangString BadRegistration ${LANG_SIMPCHINESE} "此卸载程序与已登记的 GhostCut 安装目录不一致。"
LangString Incomplete ${LANG_ENGLISH} "Some program files are in use or inaccessible. Close GhostCut and retry the uninstall."
LangString Incomplete ${LANG_SIMPCHINESE} "部分程序文件被占用或无法访问，请关闭 GhostCut 后重新卸载。"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_OK|MB_ICONSTOP "$(Need64)" /SD IDOK
        Abort
    ${EndIf}
FunctionEnd

; Opening for write without truncation detects a mapped executable. Never kill
; the editor, which can have unsaved edits or an ongoing export.
!macro CheckIdle FILE
    ${If} ${FileExists} "$INSTDIR\${FILE}"
        System::Call 'kernel32::CreateFileW(w "$INSTDIR\${FILE}", i 0x40000000, i 0, p 0, i 3, i 0, p 0) p.r0'
        ${If} $0 == -1
            MessageBox MB_OK|MB_ICONEXCLAMATION "$(InUse)" /SD IDOK
            SetErrorLevel 2
            Abort
        ${EndIf}
        System::Call 'kernel32::CloseHandle(p r0)'
    ${EndIf}
!macroend

Function CheckDestination
    ; The original 0.2 installer registered DisplayIcon, but not InstallLocation.
    ReadRegStr $PreviousDir HKCU "${ARP}" "InstallLocation"
    ${If} $PreviousDir == ""
        ReadRegStr $0 HKCU "${ARP}" "DisplayIcon"
        ${If} $0 != ""
            ${GetParent} "$0" $PreviousDir
        ${EndIf}
    ${EndIf}
    ${If} $PreviousDir != ""
    ${AndIf} ${FileExists} "$PreviousDir\Uninstall.exe"
        ${If} $PreviousDir != $INSTDIR
            MessageBox MB_OK|MB_ICONEXCLAMATION "$(MoveFirst)" /SD IDOK
            SetErrorLevel 2
            Abort
        ${EndIf}
        !insertmacro CheckIdle "GhostCutDev.exe"
        !insertmacro CheckIdle "${EXE}"
        !insertmacro CheckIdle "ffmpeg.exe"
        !insertmacro CheckIdle "whisper-cli.exe"
        !insertmacro CheckIdle "ffprobe.exe"
        !insertmacro CheckIdle "ghostcut-mcp.exe"
        !insertmacro CheckIdle "gc-separate.exe"
    ${Else}
        ${DirState} "$INSTDIR" $0
        ${If} $0 == 1
            MessageBox MB_OK|MB_ICONEXCLAMATION "$(Occupied)" /SD IDOK
            SetErrorLevel 2
            Abort
        ${EndIf}
    ${EndIf}
    ClearErrors
    CreateDirectory "$INSTDIR"
    GetTempFileName $0 "$INSTDIR"
    ${If} ${Errors}
        MessageBox MB_OK|MB_ICONEXCLAMATION "$(NotWritable)" /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
    Delete "$0"
    SetErrorLevel 0
FunctionEnd

Function AddDesktopShortcut
    CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\${EXE}"
    WriteRegDWORD HKCU "${ARP}" "DesktopShortcut" 1
FunctionEnd

Section "${APP}" Main
    ; Silent installs skip the directory page. Validate them too.
    Call CheckDestination
    SetOutPath "$INSTDIR"
    File /r "${STAGE}\*.*"
    ; Update the previous build in place without changing its profile or file associations.
    ReadRegStr $0 HKCU "${ARP}" "DisplayIcon"
    ${If} $0 == "$INSTDIR\GhostCutDev.exe"
        Delete "$INSTDIR\GhostCutDev.exe"
        Delete "$SMPROGRAMS\GhostCut Dev.lnk"
        ReadRegDWORD $1 HKCU "${ARP}" "DesktopShortcut"
        ${If} $1 == 1
            Delete "$DESKTOP\GhostCut Dev.lnk"
            Call AddDesktopShortcut
        ${EndIf}
    ${EndIf}
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\${EXE}"
    WriteRegStr HKCU "${ARP}" "DisplayName" "${APP}"
    WriteRegStr HKCU "${ARP}" "DisplayVersion" "${GC_VERSION}"
    WriteRegStr HKCU "${ARP}" "Publisher" "GhostCut"
    WriteRegStr HKCU "${ARP}" "URLInfoAbout" "https://github.com/freesuton/GhostCut"
    WriteRegStr HKCU "${ARP}" "URLUpdateInfo" "https://github.com/freesuton/GhostCut/releases"
    WriteRegStr HKCU "${ARP}" "DisplayIcon" "$INSTDIR\${EXE}"
    WriteRegStr HKCU "${ARP}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${ARP}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${ARP}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${ARP}" "NoModify" 1
    WriteRegDWORD HKCU "${ARP}" "NoRepair" 1
    ; Offer Open With for projects without replacing a user's chosen editor.
    WriteRegStr HKCU "Software\Classes\GhostCutDev.Project" "" "GhostCut Project"
    WriteRegStr HKCU "Software\Classes\GhostCutDev.Project\DefaultIcon" "" '"$INSTDIR\${EXE}",0'
    WriteRegStr HKCU "Software\Classes\GhostCutDev.Project\shell\open\command" "" '"$INSTDIR\${EXE}" "%1"'
    WriteRegStr HKCU "Software\Classes\.ghostcut\OpenWithProgids" "GhostCutDev.Project" ""
    WriteRegStr HKCU "Software\Classes\.room\OpenWithProgids" "GhostCutDev.Project" ""
    WriteRegStr HKCU "Software\Classes\.cutplay\OpenWithProgids" "GhostCutDev.Project" ""
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
    SectionGetSize ${Main} $0
    WriteRegDWORD HKCU "${ARP}" "EstimatedSize" $0
SectionEnd

Section "Uninstall"
    ReadRegStr $0 HKCU "${ARP}" "InstallLocation"
    ${If} $0 != $INSTDIR
        MessageBox MB_OK|MB_ICONSTOP "$(BadRegistration)" /SD IDOK
        Abort
    ${EndIf}
    !insertmacro CheckIdle "${EXE}"
    !insertmacro CheckIdle "ffmpeg.exe"
    !insertmacro CheckIdle "whisper-cli.exe"
    !insertmacro CheckIdle "ffprobe.exe"
    !insertmacro CheckIdle "ghostcut-mcp.exe"
    !insertmacro CheckIdle "gc-separate.exe"
    ClearErrors
    !include "${UNINSTALL_FILES}"
    ${If} ${Errors}
        MessageBox MB_OK|MB_ICONEXCLAMATION "$(Incomplete)" /SD IDOK
        Abort
    ${EndIf}
    Delete "$SMPROGRAMS\${APP}.lnk"
    ReadRegDWORD $0 HKCU "${ARP}" "DesktopShortcut"
    ${If} $0 == 1
        Delete "$DESKTOP\${APP}.lnk"
    ${EndIf}
    DeleteRegValue HKCU "Software\Classes\.ghostcut\OpenWithProgids" "GhostCutDev.Project"
    DeleteRegValue HKCU "Software\Classes\.room\OpenWithProgids" "GhostCutDev.Project"
    DeleteRegValue HKCU "Software\Classes\.cutplay\OpenWithProgids" "GhostCutDev.Project"
    DeleteRegKey HKCU "Software\Classes\GhostCutDev.Project"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
    DeleteRegKey HKCU "${ARP}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
SectionEnd
