# Installer identity. AppId and AppUserModelId date from Homebase 0.1 and must never change:
# they connect upgrades, the uninstaller, the Start shortcut and taskbar pins.
$App = @{
    AppName        = 'Homebase'
    AppExe         = 'OpenChessDb.exe'
    AppId          = 'D6E9C613-567F-4D63-B6D9-32037E9DCA7B'
    AppUserModelId = 'Homebase.OpenChessDb'
}

# The titania-ui checkout this build used: a FETCHCONTENT_SOURCE_DIR override or the pinned copy.
function Get-TitaniaUiRoot([string] $BuildDir) {
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if (!(Test-Path -LiteralPath $cache)) { throw "Configure and build $BuildDir first." }
    $override = Select-String -LiteralPath $cache -Pattern '^FETCHCONTENT_SOURCE_DIR_TITANIA_UI:\w+=(.+)$' | Select-Object -First 1
    if ($override) { return $override.Matches[0].Groups[1].Value }
    return Join-Path $BuildDir '_deps\titania_ui-src'
}
