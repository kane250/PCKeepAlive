; KeepAlive 安装脚本 (NSIS)
; 在项目根目录运行: wine makensis.exe installer\KeepAlive.nsi

Name "KeepAlive"
OutFile "KeepAlive-Setup.exe"
InstallDir "$PROGRAMFILES\KeepAlive"
RequestExecutionLevel user
ShowInstDetails show
ShowUnInstDetails show

Page instfiles

Section "KeepAlive" SecKeepAlive
    SectionIn RO
    SetOutPath $INSTDIR
    File "dist\KeepAlive.exe"

    CreateShortCut "$DESKTOP\KeepAlive.lnk" "$INSTDIR\KeepAlive.exe"

    CreateDirectory "$SMPROGRAMS\KeepAlive"
    CreateShortCut "$SMPROGRAMS\KeepAlive\KeepAlive.lnk" "$INSTDIR\KeepAlive.exe"
    CreateShortCut "$SMPROGRAMS\KeepAlive\卸载 KeepAlive.lnk" "$INSTDIR\uninst.exe"

    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\KeepAlive" "DisplayName" "KeepAlive"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\KeepAlive" "UninstallString" "$INSTDIR\uninst.exe"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\KeepAlive" "DisplayVersion" "1.2.2"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\KeepAlive" "Publisher" "kane250"

    WriteUninstaller "$INSTDIR\uninst.exe"
SectionEnd

Section "Uninstall"
    Delete "$INSTDIR\KeepAlive.exe"
    Delete "$INSTDIR\uninst.exe"
    RMDir "$INSTDIR"

    Delete "$DESKTOP\KeepAlive.lnk"
    Delete "$SMPROGRAMS\KeepAlive\KeepAlive.lnk"
    Delete "$SMPROGRAMS\KeepAlive\卸载 KeepAlive.lnk"
    RMDir "$SMPROGRAMS\KeepAlive"

    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\KeepAlive"
SectionEnd
