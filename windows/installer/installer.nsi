; Finalcat Router for Windows. Installs for the current user, so it needs no administrator rights.
Unicode true
SetCompressor /SOLID lzma
!include MUI2.nsh
!include x64.nsh
!include WinVer.nsh

Name "Finalcat Router"
OutFile "${OUT}/Finalcat-Router-${VERSION}-Setup.exe"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\Finalcat Router"
ManifestDPIAware true
BrandingText "finalcat.sk"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Finalcat Router"
VIAddVersionKey "FileDescription" "Finalcat Router Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "CompanyName" "Finalcat"
VIAddVersionKey "LegalCopyright" "MIT License"

!define KEY "Software\Finalcat\Router"
!define UNKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Finalcat Router"
!define MUI_ICON "../res/app.ico"
!define MUI_UNICON "../res/app.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "side.bmp"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\Finalcat Router.exe"

!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Hungarian"

LangString TOO_OLD ${LANG_ENGLISH} "Finalcat Router needs 64-bit Windows 10 or later."
LangString TOO_OLD ${LANG_HUNGARIAN} "A Finalcat Routerhez 64 bites Windows 10 vagy újabb kell."
LangString RUNNING ${LANG_ENGLISH} "Finalcat Router is running. Close it, then choose Retry."
LangString RUNNING ${LANG_HUNGARIAN} "A Finalcat Router fut. Zárd be, majd válaszd az Ismét gombot."
LangString UNLINK ${LANG_ENGLISH} "Uninstall Finalcat Router"
LangString UNLINK ${LANG_HUNGARIAN} "Finalcat Router eltávolítása"

!macro WAIT_UNTIL_CLOSED
  retry:
  FindWindow $0 "FinalcatRouter"
  StrCmp $0 0 closed
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(RUNNING)" /SD IDCANCEL IDRETRY retry
    Abort
  closed:
!macroend

Function .onInit
  ReadRegStr $0 HKCU "${KEY}" "Language"
  StrCmp $0 "hu" 0 +2
    StrCpy $LANGUAGE ${LANG_HUNGARIAN}
  StrCmp $0 "en" 0 +2
    StrCpy $LANGUAGE ${LANG_ENGLISH}
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "$(TOO_OLD)" /SD IDOK
    Abort
  ${EndIf}
  !define MUI_LANGDLL_ALWAYSSHOW
  !define MUI_LANGDLL_WINDOWTITLE "Finalcat Router"
  !define MUI_LANGDLL_INFO "Choose a language / Válassz nyelvet"
  !insertmacro MUI_LANGDLL_DISPLAY
FunctionEnd

Function un.onInit
  ReadRegStr $0 HKCU "${KEY}" "Language"
  StrCpy $LANGUAGE ${LANG_ENGLISH}
  StrCmp $0 "hu" 0 +2
    StrCpy $LANGUAGE ${LANG_HUNGARIAN}
FunctionEnd

Section
  !insertmacro WAIT_UNTIL_CLOSED
  SetOutPath "$INSTDIR"
  File "${OUT}/Finalcat Router.exe"
  File /oname=LICENSE.txt "../../LICENSE"
  File "../vendor/LICENSE-vst3_c_api.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; The app takes its language from here.
  ${If} $LANGUAGE == ${LANG_HUNGARIAN}
    WriteRegStr HKCU "${KEY}" "Language" "hu"
  ${Else}
    WriteRegStr HKCU "${KEY}" "Language" "en"
  ${EndIf}

  RMDir /r "$SMPROGRAMS\Finalcat Router"
  CreateDirectory "$SMPROGRAMS\Finalcat Router"
  CreateShortcut "$SMPROGRAMS\Finalcat Router\Finalcat Router.lnk" "$INSTDIR\Finalcat Router.exe"
  CreateShortcut "$SMPROGRAMS\Finalcat Router\$(UNLINK).lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\Finalcat Router.lnk" "$INSTDIR\Finalcat Router.exe"

  WriteRegStr HKCU "${UNKEY}" "DisplayName" "Finalcat Router"
  WriteRegStr HKCU "${UNKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNKEY}" "DisplayIcon" "$INSTDIR\Finalcat Router.exe"
  WriteRegStr HKCU "${UNKEY}" "Publisher" "Finalcat"
  WriteRegStr HKCU "${UNKEY}" "URLInfoAbout" "https://finalcat.sk"
  WriteRegStr HKCU "${UNKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNKEY}" "EstimatedSize" 2048
  WriteRegDWORD HKCU "${UNKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNKEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  !insertmacro WAIT_UNTIL_CLOSED
  Delete "$INSTDIR\Finalcat Router.exe"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\LICENSE-vst3_c_api.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  RMDir /r "$SMPROGRAMS\Finalcat Router"
  Delete "$DESKTOP\Finalcat Router.lnk"
  RMDir /r "$APPDATA\Finalcat Router"
  DeleteRegKey HKCU "${UNKEY}"
  DeleteRegKey HKCU "${KEY}"
  DeleteRegKey /ifempty HKCU "Software\Finalcat"
SectionEnd
