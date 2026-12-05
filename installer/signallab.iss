; SignalLab Windows installer (Inno Setup 6). Built by scripts\installer.cmd:
;   ISCC /DVersion=<x.y.z> /DSourceDir=<dist\SignalLab-x.y.z-win64> /DDataDir=<dist\installer-data> installer\signallab.iss
; Installs for the current user by default (no administrator rights); the first page offers
; "for all users" too. The QNX SDP and VirtualBox are not part of it: the tutorial installs them.

#ifndef Version
  #error Pass /DVersion=x.y.z
#endif
#ifndef SourceDir
  #error Pass /DSourceDir=<package folder>
#endif
#ifndef DataDir
  #error Pass /DDataDir=<demo data folder>
#endif

[Setup]
AppId={{8E3C6F2A-5B7D-4C1E-9A2F-3D6B8C1E7F40}
AppName=SignalLab
AppVersion={#Version}
AppVerName=SignalLab {#Version}
AppPublisher=SignalLab
AppComments=Design signal-processing and AI pipelines on Windows, run them in real time on QNX 8.0
DefaultDirName={autopf}\SignalLab
DefaultGroupName=SignalLab
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\dist
OutputBaseFilename=SignalLab-{#Version}-setup
SetupIconFile=..\apps\studio\resources\signallab.ico
UninstallDisplayIcon={app}\signallab-studio.exe
UninstallDisplayName=SignalLab {#Version}
#ifndef LicenseFile
  #define LicenseFile "..\LICENSE"
#endif
LicenseFile={#LicenseFile}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[InstallDelete]
; files of an older version that this one no longer has
Type: filesandordirs; Name: "{app}\examples"
Type: filesandordirs; Name: "{app}\docs"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion
; Demo data of the Plant 07 tutorials (NASA IMS excerpt, SKAB valve1/1 with its licence)
Source: "{#DataDir}\*"; DestDir: "{app}\examples\data"; Flags: recursesubdirs createallsubdirs ignoreversion
; The QNX components' licence terms (BlackBerry's Exhibit B EULA)
Source: "..\installer\QNX_EULA.txt"; DestDir: "{app}\licenses"; Flags: ignoreversion

[Icons]
Name: "{group}\SignalLab Studio"; Filename: "{app}\signallab-studio.exe"; WorkingDir: "{app}"
Name: "{group}\SignalLab README"; Filename: "{app}\README.md"
Name: "{group}\Uninstall SignalLab"; Filename: "{uninstallexe}"
Name: "{autodesktop}\SignalLab Studio"; Filename: "{app}\signallab-studio.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\signallab-studio.exe"; Description: "Start SignalLab Studio"; Flags: nowait postinstall skipifsilent
