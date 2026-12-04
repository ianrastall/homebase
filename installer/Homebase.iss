[Setup]
AppId={{D6E9C613-567F-4D63-B6D9-32037E9DCA7B}
AppName=Homebase
AppVersion={#HomebaseVersion}
UninstallDisplayIcon={app}\OpenChessDb.exe
DefaultDirName={localappdata}\Programs\Homebase
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputBaseFilename=HomebaseSetup
SetupIconFile=..\app\resources\homebase.ico
WizardStyle=modern
SolidCompression=yes

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\Homebase"; Filename: "{app}\OpenChessDb.exe"; WorkingDir: "{app}"; AppUserModelID: "Homebase.OpenChessDb"

[Run]
Filename: "{app}\OpenChessDb.exe"; Description: "Open Homebase"; Flags: nowait postinstall skipifsilent
