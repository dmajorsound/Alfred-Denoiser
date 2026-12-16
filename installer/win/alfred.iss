; Alfred installer for Windows (Inno Setup 6). The version comes from the build: ISCC /DAppVer=0.27 /DFileVer=0.27_beta
#ifndef AppVer
  #define AppVer "0.56 beta"
#endif
#ifndef FileVer
  #define FileVer "0.56_beta"
#endif

[Setup]
AppId={{3F7C2D10-6A4B-4E8E-9C51-A1F0ED000027}
AppName=Alfred
AppVersion={#AppVer}
AppPublisher=dmajorsound
AppPublisherURL=https://dmajorsound.com
DefaultDirName={commoncf64}\VST3
DisableDirPage=yes
DirExistsWarning=no
DisableProgramGroupPage=yes
PrivilegesRequired=admin
OutputBaseFilename=Alfred_{#FileVer}_installer_win64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Uninstallable=yes
UninstallDisplayName=Alfred (VST3, CLAP)
UninstallFilesDir={commonappdata}\dmajorsound\Alfred
WizardStyle=modern
WizardImageFile=wizard-100.bmp,wizard-200.bmp
WizardSmallImageFile=small-100.bmp,small-200.bmp
WizardImageStretch=no
DisableWelcomePage=no

; a page with check boxes: which plug-in formats to install
[Types]
Name: "full"; Description: "Everything"
Name: "custom"; Description: "Choose what to install"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 (REAPER and most other hosts)"; Types: full custom
Name: "clap"; Description: "CLAP (REAPER, Bitwig Studio and other hosts that support CLAP)"; Types: full custom
Name: "neural"; Description: "Neural voice engine (shared by both formats; Alfred needs it to clean voices)"; Types: full custom; Flags: fixed

[Files]
Source: "welcome-icon-100.bmp"; DestDir: "{tmp}"; Flags: dontcopy
Source: "welcome-icon-200.bmp"; DestDir: "{tmp}"; Flags: dontcopy
Source: "welcome-brand-100.bmp"; DestDir: "{tmp}"; Flags: dontcopy
Source: "welcome-brand-200.bmp"; DestDir: "{tmp}"; Flags: dontcopy
Source: "..\..\build\Alfred_artefacts\Release\VST3\Alfred.vst3\*"; DestDir: "{commoncf64}\VST3\Alfred.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\..\build\Alfred_artefacts\Release\CLAP\Alfred.clap"; DestDir: "{commoncf64}\CLAP"; Components: clap; Flags: ignoreversion
; neural voice engine: the DeepFilterNet3 weights, shared by both plug-in formats
Source: "..\..\support\*"; DestDir: "{commonappdata}\dmajorsound\Alfred"; Components: neural; Flags: ignoreversion

; Why (2026-12-13, 0.55, Bernd: "real time only, remove all offline features"):
; what versions up to 0.54 installed and 0.55 no longer uses: ONNX Runtime and the Enhance models Restore and Sidon
[InstallDelete]
Type: files; Name: "{commonappdata}\dmajorsound\Alfred\onnxruntime.dll"
Type: files; Name: "{commonappdata}\dmajorsound\Alfred\restore*"
Type: files; Name: "{commonappdata}\dmajorsound\Alfred\sidon*"
Type: files; Name: "{commonappdata}\dmajorsound\Alfred\Sidon-LICENSE-MIT.txt"
Type: files; Name: "{commonappdata}\dmajorsound\Alfred\ENHANCE-NOTICES.txt"

[Messages]
WelcomeLabel1=Alfred%nA simple Denoiser at your Service
WelcomeLabel2=This installs Alfred as VST3 and CLAP plug-in into the common plug-in folders. On the next page you can choose what to install.%n%nQuit your DAW first. Afterwards, rescan your plug-ins in your DAW.

[Code]
#include "branding.iss"

procedure InitializeWizard;
begin
  BrandWelcome('Alfred - A simple Denoiser at your Service',
    'This installs Alfred as VST3 and CLAP plug-in into the common plug-in folders. On the next page you can choose what to install.' + #13#10 + #13#10 +
    'Quit your DAW first. Afterwards, rescan your plug-ins in your DAW.');
end;
