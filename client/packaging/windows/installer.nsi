; The Windows installer of the portable client: the package tree, unchanged,
; in a folder of the user's choice, by default the user's own programs
; folder. Per user, no administrator: the self-updater replaces the files in
; place and needs the folder writable, which a Program Files install is not.
;
; makensis -DSOURCE=<package root> -DOUTFILE=<setup.exe> -DVERSION=<display>
;          -DVERSION_CORE=<X.Y.Z> installer.nsi

!ifndef SOURCE | OUTFILE | VERSION | VERSION_CORE | APP | APP_KEY | SCHEME
    !error "SOURCE, OUTFILE, VERSION, VERSION_CORE, APP, APP_KEY and SCHEME are required"
!endif

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!define EXE "driscord_client.exe"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_KEY}"
!define PROTOCOL_KEY "Software\Classes\${SCHEME}"

Name "${APP}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\${APP}"
InstallDirRegKey HKCU "${UNINSTALL_KEY}" "InstallLocation"
BrandingText "${APP} ${VERSION}"

VIProductVersion "${VERSION_CORE}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION_CORE}.0"
VIAddVersionKey "FileDescription" "${APP} installer"
VIAddVersionKey "CompanyName" "${APP}"
VIAddVersionKey "LegalCopyright" "${APP}"

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"

Var /GLOBAL WaitPid
Var /GLOBAL RelaunchAfterInstall

!define MUI_ABORTWARNING

!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckFolder
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "Start ${APP}"
; The second check box of the page: a desktop shortcut.
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Create a desktop shortcut"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION DesktopShortcut
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; The uninstaller removes the whole folder, so a folder already in use is
; taken only when it holds an earlier Driscord.
Function CheckFolder
    IfFileExists "$INSTDIR\${EXE}" done
    FindFirst $0 $1 "$INSTDIR\*"
    loop:
        StrCmp $1 "" empty
        StrCmp $1 "." next
        StrCmp $1 ".." next
        FindClose $0
        MessageBox MB_ICONEXCLAMATION|MB_OK \
            "$INSTDIR already holds other files.$\r$\n$\r$\nChoose an empty folder, a new one, or the folder of an earlier ${APP}."
        Abort
    next:
        FindNext $0 $1
        Goto loop
    empty:
        FindClose $0
    done:
FunctionEnd

Function DesktopShortcut
    CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\${EXE}"
FunctionEnd

Function .onInit
    StrCpy $WaitPid ""
    StrCpy $RelaunchAfterInstall "0"
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/WAITPID=" $WaitPid
    ClearErrors
    ${GetOptions} $0 "/RELAUNCH" $1
    ${IfNot} ${Errors}
        StrCpy $RelaunchAfterInstall "1"
    ${EndIf}
FunctionEnd

Function .onInstSuccess
    IfSilent 0 done
    ${If} $RelaunchAfterInstall == "1"
        Exec '"$INSTDIR\${EXE}"'
    ${EndIf}
done:
FunctionEnd

Section "${APP}"
    ${If} $WaitPid != ""
        ; Wait up to 30 seconds for the exiting client to release open file handles.
        System::Call 'kernel32::OpenProcess(i 0x00100000, i 0, i $WaitPid) p .r0'
        ${If} $0 != 0
            System::Call 'kernel32::WaitForSingleObject(p r0, i 30000)'
            System::Call 'kernel32::CloseHandle(p r0)'
        ${EndIf}
        Sleep 250
    ${EndIf}
    SetOutPath "$INSTDIR"
    File /r "${SOURCE}\*"
    WriteUninstaller "$INSTDIR\uninstall.exe"
    CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\${EXE}"

    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${APP}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "${APP}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\${EXE}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
    ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "EstimatedSize" $0
SectionEnd

; The user's settings and cache stay; they live outside the folder.
Section "Uninstall"
    Delete "$SMPROGRAMS\${APP}.lnk"
    Delete "$DESKTOP\${APP}.lnk"
    IfFileExists "$INSTDIR\${EXE}" 0 +2
        RMDir /r "$INSTDIR"
    Delete "$INSTDIR\uninstall.exe"
    RMDir "$INSTDIR"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    DeleteRegKey HKCU "${PROTOCOL_KEY}"
SectionEnd
