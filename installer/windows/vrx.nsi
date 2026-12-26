; SPDX-License-Identifier: GPL-2.0-only
; One installer: the app and, with consent, the adapter driver. Built by tools/dev.py package windows, which sets
; VERSION, SOURCE (the ready folder), OUT, FILES (the list of files from that folder) and, if a purchased certificate exists, SIGN.
;
; /S          silent, without the driver
; /S /DRIVER  silent, with the driver: whoever types the command gives the consent

Unicode true
ManifestDPIAware true
ManifestSupportedOS Win10
RequestExecutionLevel admin
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include MUI2.nsh
!include nsDialogs.nsh
!include LogicLib.nsh
!include WinVer.nsh
!include x64.nsh
!include FileFunc.nsh
!include "${FILES}"

Name "VRX 5.8 Monitor"
OutFile "${OUT}"
InstallDir "$PROGRAMFILES64\VRX"
BrandingText " "
ShowInstDetails nevershow
ShowUninstDetails nevershow
VIProductVersion "${VERSION}.0"
VIAddVersionKey ProductName "VRX 5.8 Monitor"
VIAddVersionKey FileDescription "VRX 5.8 Monitor setup"
VIAddVersionKey FileVersion "${VERSION}"
VIAddVersionKey ProductVersion "${VERSION}"
VIAddVersionKey LegalCopyright "GPL-2.0-only"
!ifdef SIGN
    !finalize '${SIGN} "%1"'
    !uninstfinalize '${SIGN} "%1"'
!endif

!define UNINSTALL "Software\Microsoft\Windows\CurrentVersion\Uninstall\VRX"
; tools/setup/codes.h
!define DONE 0
!define REPLUG 4
!define NEEDED_NETWORK 11

Var Driver     ; 1: install the driver
Var Access     ; the answer of vrx-setup check
Var Choice

!define MUI_ICON "..\..\app\platform\windows\app.ico"
!define MUI_UNICON "..\..\app\platform\windows\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP "side.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP_STRETCH AspectFitHeight
Page custom DriverPage DriverLeave
!define MUI_INSTFILESPAGE_FINISHHEADER_TEXT "$(Installed)"
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "$(Installed)"
!define MUI_FINISHPAGE_TEXT "$(FinishText)"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "$(RunNow)"
!define MUI_FINISHPAGE_RUN_FUNCTION RunApp
!insertmacro MUI_PAGE_FINISH
!define MUI_UNCONFIRMPAGE_TEXT_TOP "$(UninstallText)"
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
; Texts of each language: text\<language>.nsh. A new language is a new file and a line here; without any one text the installer does not build
!macro Language name
    !insertmacro MUI_LANGUAGE "${name}"
    !include "text\${name}.nsh"
!macroend
!insertmacro Language English      ; first language: for all other systems
!insertmacro Language Bulgarian
!insertmacro Language Croatian
!insertmacro Language Czech
!insertmacro Language Danish
!insertmacro Language Dutch
!insertmacro Language Estonian
!insertmacro Language Finnish
!insertmacro Language French
!insertmacro Language German
!insertmacro Language Greek
!insertmacro Language Hungarian
!insertmacro Language Italian
!insertmacro Language Latvian
!insertmacro Language Lithuanian
!insertmacro Language Polish
!insertmacro Language Portuguese
!insertmacro Language Romanian
!insertmacro Language Slovak
!insertmacro Language Slovenian
!insertmacro Language Spanish
!insertmacro Language Swedish
!insertmacro Language Ukrainian

; NSIS compares only the language group, and Croatian shares it with Serbian and Bosnian. For them the app takes English
!macro OnlyCroatian
    ${If} $LANGUAGE == ${LANG_CROATIAN}
        System::Call "kernel32::GetUserDefaultUILanguage() i .r0"
        ${If} $0 <> ${LANG_CROATIAN}
        ${AndIf} $0 <> 4122    ; Croatian in Bosnia and Herzegovina
            StrCpy $LANGUAGE ${LANG_ENGLISH}
        ${EndIf}
    ${EndIf}
!macroend

; A running program holds its file: then it cannot be opened for writing
!macro WaitClosed un
Function ${un}WaitClosed
    again:
    IfFileExists "$INSTDIR\vrx.exe" 0 closed
    ClearErrors
    FileOpen $0 "$INSTDIR\vrx.exe" a
    IfErrors 0 free
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(Running)" /SD IDCANCEL IDRETRY again
    SetErrorLevel 1
    Quit
    free:
    FileClose $0
    closed:
FunctionEnd
!macroend
!insertmacro WaitClosed ""
!insertmacro WaitClosed "un."

Function .onInit
    !insertmacro OnlyCroatian
    SetRegView 64
    SetShellVarContext all
    ${IfNot} ${AtLeastWin10}
    ${OrIfNot} ${AtLeastBuild} 17763
    ${OrIfNot} ${IsNativeAMD64}
        MessageBox MB_OK|MB_ICONSTOP "$(TooOld)" /SD IDOK
        SetErrorLevel 1
        Quit
    ${EndIf}
    ; Access may already be there: then there is nothing to ask
    InitPluginsDir
    SetOutPath "$PLUGINSDIR\setup"
    File "${SOURCE}\vrx-setup.exe"
    SetOutPath "$PLUGINSDIR\setup\driver"
    File "${SOURCE}\driver\*.*"
    SetOutPath "$PLUGINSDIR"
    nsExec::Exec '"$PLUGINSDIR\setup\vrx-setup.exe" check'
    Pop $Access
    StrCpy $Driver 0
    ${If} ${Silent}
        ${GetParameters} $0
        ClearErrors
        ${GetOptions} $0 "/DRIVER" $1
        ${IfNot} ${Errors}
            StrCpy $Driver 1
        ${EndIf}
    ${EndIf}
FunctionEnd

Function DriverPage
    ${If} $Access == ${DONE}
        Abort    ; the page is skipped
    ${EndIf}
    !insertmacro MUI_HEADER_TEXT "$(DriverTitle)" "$(DriverSubtitle)"
    nsDialogs::Create 1018
    Pop $0
    ${NSD_CreateLabel} 0 0 100% 76u "$(DriverText)"
    Pop $0
    ${If} $Access == ${NEEDED_NETWORK}
        ${NSD_CreateLabel} 0 78u 100% 20u "$(DriverNetwork)"
        Pop $0
        CreateFont $1 "$(^Font)" "$(^FontSize)" 700
        SendMessage $0 ${WM_SETFONT} $1 1
    ${EndIf}
    ${NSD_CreateRadioButton} 0 102u 100% 12u "$(DriverYes)"
    Pop $Choice
    ${NSD_CreateRadioButton} 0 118u 100% 12u "$(DriverNo)"
    Pop $0
    ${NSD_Check} $Choice
    nsDialogs::Show
FunctionEnd
Function DriverLeave
    ${NSD_GetState} $Choice $Driver
FunctionEnd

Section
    Call WaitClosed
    ; Files of the previous version are removed by its own uninstaller: the driver and the settings stay
    ${If} ${FileExists} "$INSTDIR\uninstall.exe"
        ExecWait '"$INSTDIR\uninstall.exe" /S /UPDATE _?=$INSTDIR'
    ${EndIf}
    !insertmacro InstallFiles
    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\uninstall.exe"
    CreateShortcut "$SMPROGRAMS\VRX 5.8 Monitor.lnk" "$INSTDIR\vrx.exe"
    Delete "$SMPROGRAMS\VRX.lnk"    ; the shortcut used to be called this
    WriteRegStr HKLM "${UNINSTALL}" "DisplayName" "VRX 5.8 Monitor"
    WriteRegStr HKLM "${UNINSTALL}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKLM "${UNINSTALL}" "Publisher" "VRX"
    WriteRegStr HKLM "${UNINSTALL}" "DisplayIcon" "$INSTDIR\vrx.exe"
    WriteRegStr HKLM "${UNINSTALL}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${UNINSTALL}" "UninstallString" '"$INSTDIR\uninstall.exe"'
    WriteRegStr HKLM "${UNINSTALL}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
    WriteRegDWORD HKLM "${UNINSTALL}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINSTALL}" "NoRepair" 1
    ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
    WriteRegDWORD HKLM "${UNINSTALL}" "EstimatedSize" $0

    ${If} $Driver == 1
        DetailPrint "$(DriverWorking)"
        nsExec::ExecToLog '"$INSTDIR\vrx-setup.exe" install'
        Pop $0
        ${If} $0 == ${REPLUG}
            MessageBox MB_OK|MB_ICONINFORMATION "$(Replug)" /SD IDOK
        ${ElseIf} $0 != ${DONE}
            MessageBox MB_OK|MB_ICONEXCLAMATION "$(DriverFailed)" /SD IDOK
            SetErrorLevel 3    ; only the driver
        ${EndIf}
    ${EndIf}
SectionEnd

; The installer has administrator rights, while the app does not need them: Explorer launches it
Function RunApp
    Exec '"$WINDIR\explorer.exe" "$INSTDIR\vrx.exe"'
FunctionEnd

Function un.onInit
    !insertmacro OnlyCroatian
    SetRegView 64
    SetShellVarContext all
FunctionEnd

Section Uninstall
    Call un.WaitClosed
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/UPDATE" $1
    ${If} ${Errors}    ; a real removal, not an upgrade
        nsExec::ExecToLog '"$INSTDIR\vrx-setup.exe" remove'
        Pop $0
        ${If} $0 == ${REPLUG}
            MessageBox MB_OK|MB_ICONINFORMATION "$(Replug)" /SD IDOK
        ${ElseIf} $0 != ${DONE}
            MessageBox MB_OK|MB_ICONSTOP "$(DriverStays)" /SD IDOK
            SetErrorLevel 3
            Quit    ; vrx-setup.exe must stay: without it the driver cannot be removed
        ${EndIf}
        Delete "$SMPROGRAMS\VRX 5.8 Monitor.lnk"
        DeleteRegKey HKLM "${UNINSTALL}"
    ${EndIf}
    !insertmacro RemoveFiles    ; only our own files; the folder disappears if nothing else is left in it
    Delete "$INSTDIR\uninstall.exe"
    RMDir "$INSTDIR"
SectionEnd
