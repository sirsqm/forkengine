!include "MUI2.nsh"

!ifndef FE_STAGE
  !error "FE_STAGE must point to the installed editor payload"
!endif
!ifndef FE_OUTPUT
  !error "FE_OUTPUT must name the installer"
!endif
!ifndef FE_VERSION
  !error "FE_VERSION must be provided"
!endif

Name "Fork Engine ${FE_VERSION}"
OutFile "${FE_OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\Fork Engine"
RequestExecutionLevel user
Unicode True
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section "Fork Engine"
  SetOutPath "$INSTDIR"
  File /r "${FE_STAGE}\*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ForkEngine" "DisplayName" "Fork Engine"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ForkEngine" "DisplayVersion" "${FE_VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ForkEngine" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  CreateDirectory "$SMPROGRAMS\Fork Engine"
  CreateShortcut "$SMPROGRAMS\Fork Engine\Fork Engine.lnk" "$INSTDIR\fork_editor_shell.exe"
  CreateShortcut "$SMPROGRAMS\Fork Engine\Uninstall.lnk" "$INSTDIR\Uninstall.exe"
SectionEnd

Section "Uninstall"
  Delete "$SMPROGRAMS\Fork Engine\Fork Engine.lnk"
  Delete "$SMPROGRAMS\Fork Engine\Uninstall.lnk"
  RMDir "$SMPROGRAMS\Fork Engine"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ForkEngine"
  ; Remove only the installed payload. Leave other files in the chosen directory.
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.dll"
  RMDir /r "$INSTDIR\templates"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
