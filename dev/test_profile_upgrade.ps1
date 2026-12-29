param([Parameter(Mandatory)][string]$OutputRoot)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../launcher/dev/WuWaBuildProfiles.ps1')
# Test only: fixtures use inert text files as DLLs and never launch or touch UEVR.
function Assert-WuWaProfileIdle { }
function Check([bool]$Value, [string]$Message) { if (-not $Value) { throw $Message } }
function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null
    [IO.File]::WriteAllText($Path, $Text, [Text.UTF8Encoding]::new($false))
}
function Fixture {
    $root = Join-Path ([IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N'))
    foreach ($id in @('old','new')) {
        foreach ($file in @('UEVRBackend.dll','Custom_UEVR_Injector.exe','openxr_loader.dll','openvr_api.dll','LuaVR.dll')) {
            Write-Text (Join-Path $root "runtime/$id/$file") "$id fixture, never executable"
        }
    }
    $ctx = Get-WuWaBuildContext -Root $root -Profile (Join-Path $root 'profile') -DataRoot (Join-Path $root 'data')
    $oldHash = (Get-FileHash (Join-Path $root 'runtime/old/UEVRBackend.dll')).Hash
    $build = [pscustomobject]@{id='new';name='New';runtime='runtime/new';seed='builds/new/profile';sha256=(Get-FileHash (Join-Path $root 'runtime/new/UEVRBackend.dll')).Hash;settingsFrom=@([pscustomobject]@{id='old';sha256=$oldHash})}
    Write-Text $ctx.Catalog ([pscustomobject]@{schema=1;builds=@($build)} | ConvertTo-Json -Depth 8)
    Write-Text (Join-Path $root 'builds/new/profile/config.txt') 'WindowMode_PlaneWidth=2.4'
    Write-Text (Join-Path $root 'builds/new/profile/scripts/02_controls.lua') 'new controls'
    Write-Text (Join-Path $root 'builds/new/profile/scripts/lang/zh.json') 'new language'
    Write-Text (Join-Path $root 'builds/new/profile/wuwa-profile-defaults.txt') 'new defaults marker'
    Write-Text (Join-Path $ctx.Profile 'config.txt') 'WindowMode_PlaneWidth=7.25'
    Write-Text (Join-Path $ctx.Profile 'cameras.txt') 'personal camera'
    Write-Text (Join-Path $ctx.Profile 'cvars_data.txt') 'Engine_r.OneFrameThreadLag=1'
    Write-Text (Join-Path $ctx.Profile 'scripts/02_controls.lua') 'old controls'
    Write-Text (Join-Path $ctx.Profile 'scripts/lang/zh.json') 'old language'
    Write-Text (Join-Path $ctx.Profile 'scripts/personal.lua') 'personal script'
    Write-Text (Join-Path $ctx.Profile 'injector_config.txt') ('custom_var_urvr_folder='+(Join-Path $root 'runtime/old'))
    $state = [pscustomobject]@{selected='old';selectedRuntime=(Join-Path $root 'runtime/old');selectedBackendSha256=$oldHash;savedProfiles=[pscustomobject]@{};lastBackup='';changedAt=''}
    Save-WuWaBuildState $ctx $state
    return $ctx
}
function Text([string]$Path) { Get-Content -LiteralPath $Path -Raw }

$c=Fixture
$result=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=7.25') 'Width reset'
Check ((Text (Join-Path $c.Profile 'cameras.txt')) -eq 'personal camera') 'Camera reset'
Check ((Text (Join-Path $c.Profile 'cvars_data.txt')) -eq 'Engine_r.OneFrameThreadLag=1') 'Explicit CVar overridden'
Check ((Text (Join-Path $c.Profile 'scripts/02_controls.lua')) -eq 'new controls') 'Controls not upgraded'
Check ((Text (Join-Path $c.Profile 'scripts/lang/zh.json')) -eq 'new language') 'Nested localization not upgraded'
Check ((Text (Join-Path $c.Profile 'scripts/personal.lua')) -eq 'personal script') 'Extra personal script lost'
Check ((Text (Join-Path $result.backup 'profile/scripts/02_controls.lua')) -eq 'old controls') 'Snapshot mutated'
Assert-WuWaSnapshot $result.backup
$again=Select-WuWaBuild $c 'new'
Check (-not $again.changed) 'Same selected package should be a no-op'

$c=Fixture
Write-Text (Join-Path $c.Root 'runtime/old/UEVRBackend.dll') 'different untrusted backend'
$null=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') 'Wrong predecessor hash inherited'

$c=Fixture
$null=Select-WuWaBuild $c 'new' -ResetToSupplied
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') 'Explicit reset ignored'

$c=Fixture
$state=Get-WuWaBuildState $c
$saved=Join-Path $c.Root 'saved-new'
Write-Text (Join-Path $saved 'config.txt') 'saved target preference'
$state.savedProfiles | Add-Member -NotePropertyName new -NotePropertyValue $saved
Save-WuWaBuildState $c $state
$null=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'saved target preference') 'Saved target lost precedence'

# First use -> restore -> apply again must revoke the restoration receipt.
# Otherwise a removal UI can delete a package the injector points at again.
$c=Fixture
$state=Get-WuWaBuildState $c
$state.selected=''
Save-WuWaBuildState $c $state
$first=Select-WuWaBuild $c 'new'
$null=Restore-WuWaOriginalProfile $c
$state=Get-WuWaBuildState $c
Check ([bool]$state.restoredOriginalAt -and -not $state.selected) 'Restore receipt not established'
Check ((Get-WuWaSelectedRuntime $c) -eq (Join-Path $c.Root 'runtime/old')) 'Original injector selection not restored'
$null=Select-WuWaBuild $c 'new'
$state=Get-WuWaBuildState $c
Check ($state.selected -eq 'new' -and -not $state.restoredOriginalAt) 'Reapply retained obsolete restoration receipt'
Check ((Get-WuWaSelectedRuntime $c) -eq (Join-Path $c.Root 'runtime/new')) 'Reapply injector selection wrong'
Assert-WuWaSnapshot $first.backup

# Re-selecting an already active build must repair stale receipts from older helpers.
$state | Add-Member -NotePropertyName restoredOriginalAt -NotePropertyValue '2026-10-01T00:00:00Z' -Force
Save-WuWaBuildState $c $state
$again=Select-WuWaBuild $c 'new'
Check (-not $again.changed -and -not (Get-WuWaBuildState $c).restoredOriginalAt) 'No-op selection retained obsolete restoration receipt'

# Deleting or blanking config.txt (Lelouche, 2 Nov) must bring the supplied one back on the next
# apply: the launch used to stop at the missing file, and a blank one ran on UEVR's own defaults.
foreach ($blank in @($null, '', "`r`n# comment`r`n")) {
    $c=Fixture
    $null=Select-WuWaBuild $c 'new'
    $config=Join-Path $c.Profile 'config.txt'
    if ($null -eq $blank) { Remove-Item -LiteralPath $config } else { Write-Text $config $blank }
    $fixed=Select-WuWaBuild $c 'new'
    Check $fixed.changed 'Missing or blank config.txt left in place'
    Check ((Text $config) -eq 'WindowMode_PlaneWidth=2.4') 'Supplied config.txt not restored'
    Check ((Text (Join-Path $c.Profile 'cameras.txt')) -eq 'personal camera') 'Config restore reset the camera file'
    Check ((Text (Join-Path $c.Profile 'cvars_data.txt')) -eq 'Engine_r.OneFrameThreadLag=1') 'Config restore reset a CVar'
    Check ((Text (Join-Path $c.Profile 'scripts/personal.lua')) -eq 'personal script') 'Config restore lost a personal script'
    Check ((Get-WuWaSelectedRuntime $c) -eq (Join-Path $c.Root 'runtime/new')) 'Config restore changed the injector selection'
    Assert-WuWaSnapshot $fixed.backup
    Check (-not (Select-WuWaBuild $c 'new').changed) 'Restored config.txt is not a no-op next time'
}

# From one private test to the next: the old package lives elsewhere and the new one does not name it. On
# 23 Dec 2026 this put the owner's camera height and HUD distance back to the supplied ones.
function Unlisted-Fixture([string]$Policy) {
    $c = Fixture
    $catalog = Get-Content -LiteralPath $c.Catalog -Raw | ConvertFrom-Json
    $catalog.builds[0].settingsFrom = @([pscustomobject]@{id='release';sha256=('A' * 64)})
    Write-Text $c.Catalog ($catalog | ConvertTo-Json -Depth 8)
    $app = Join-Path $c.Root 'installed/app'
    New-Item -ItemType Directory -Path (Join-Path $app 'runtime') -Force | Out-Null
    Move-Item -LiteralPath (Join-Path $c.Root 'runtime/old') -Destination (Join-Path $app 'runtime/old')
    $runtime = [IO.Path]::GetFullPath((Join-Path $app 'runtime/old'))
    $hash = (Get-FileHash (Join-Path $runtime 'UEVRBackend.dll')).Hash
    $entry = [pscustomobject]@{id='old';name='Old';runtime='runtime/old';seed='builds/old/profile';sha256=$hash}
    if ($Policy) { $entry | Add-Member -NotePropertyName graphicsPolicy -NotePropertyValue $Policy }
    Write-Text (Join-Path $app 'dev/wuwa-builds.json') ([pscustomobject]@{schema=1;builds=@($entry)} | ConvertTo-Json -Depth 8)
    Write-Text (Join-Path $c.Profile 'injector_config.txt') ('custom_var_urvr_folder=' + $runtime)
    $state = Get-WuWaBuildState $c
    $state.selectedRuntime = $runtime; $state.selectedBackendSha256 = $hash
    Save-WuWaBuildState $c $state
    return $c
}
$c=Unlisted-Fixture ''
$old=(Get-WuWaBuildState $c).selectedRuntime
$result=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=7.25') 'Unlisted predecessor: settings reset'
Check ((Text (Join-Path $c.Profile 'cameras.txt')) -eq 'personal camera') 'Unlisted predecessor: camera reset'
Check ((Text (Join-Path $c.Profile 'scripts/personal.lua')) -eq 'personal script') 'Unlisted predecessor: personal script lost'
Check ((Text (Join-Path $c.Profile 'scripts/02_controls.lua')) -eq 'new controls') 'Unlisted predecessor: scripts not upgraded'
Check ((Get-WuWaBuildState $c).savedProfiles.old -eq (Join-Path $result.backup 'profile')) 'Unlisted predecessor: its settings are not kept for going back'
$c=Unlisted-Fixture ''
$null=Select-WuWaBuild $c 'new' -ResetToSupplied
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') 'Unlisted predecessor: explicit reset ignored'
# The player deleted the old package before switching: the launcher checked it when it applied it, and recorded that.
$c=Unlisted-Fixture 'game-settings-v2'
Remove-Item -LiteralPath (Join-Path $c.Root 'installed') -Recurse -Force
$null=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=7.25') 'Deleted predecessor: settings reset'
Check ([bool](Get-WuWaBuildState $c).savedProfiles.old) 'Deleted predecessor: its settings are not kept for going back'

# On a drive that is unplugged now (Join-Path fails for those). Launch and Reset must still work.
# A letter PowerShell has never heard of: Join-Path accepts a mapped network drive that is only disconnected.
$free=@(90..68 | ForEach-Object { [string][char]$_ } | Where-Object { -not (Get-PSDrive -Name $_ -ErrorAction SilentlyContinue) -and -not (Test-Path ($_ + ':\')) })[0]
foreach ($case in @(@('unlisted',$false),@('unlisted',$true),@('listed',$false),@('listed',$true))) {
    $reset=$case[1]
    $c=Unlisted-Fixture ''
    $state=Get-WuWaBuildState $c
    if ($case[0] -eq 'listed') {
        $catalog=Get-Content -LiteralPath $c.Catalog -Raw | ConvertFrom-Json
        $catalog.builds[0].settingsFrom=@([pscustomobject]@{id='old';sha256=$state.selectedBackendSha256})
        Write-Text $c.Catalog ($catalog | ConvertTo-Json -Depth 8)
    }
    $state.selectedRuntime="${free}:\WuWa VR\app\runtime\old"
    Save-WuWaBuildState $c $state
    Write-Text (Join-Path $c.Profile 'injector_config.txt') ('custom_var_urvr_folder=' + $state.selectedRuntime)
    $null=Select-WuWaBuild $c 'new' -ResetToSupplied:$reset
    Check ((Text (Join-Path $c.Profile 'config.txt')) -eq $(if ($reset) { 'WindowMode_PlaneWidth=2.4' } else { 'WindowMode_PlaneWidth=7.25' })) "Unplugged drive ($($case[0]), reset: $reset)"
}

# A power cut left config.txt empty; the mod's spare copy has the settings. Before a launch and on a version change.
foreach ($empty in @('', ([string][char]0 * 200))) {
    $c=Unlisted-Fixture ''
    Write-Text (Join-Path $c.Profile 'config.txt') $empty
    Write-Text (Join-Path $c.Profile 'config.txt.bak') 'WindowMode_PlaneWidth=6.5'
    $null=Select-WuWaBuild $c 'new'
    Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=6.5') 'Empty settings: the spare copy was not used on a version change'
    Check (-not (Test-Path (Join-Path $c.Profile 'config.txt.bak'))) 'The old spare copy stayed after a version change'
    Write-Text (Join-Path $c.Profile 'config.txt') $empty
    Write-Text (Join-Path $c.Profile 'config.txt.bak') 'WindowMode_PlaneWidth=5.5'
    $null=Select-WuWaBuild $c 'new'
    Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=5.5') 'Empty settings: the spare copy was not used before a launch'
}
# Without a spare copy: the supplied settings, never an empty file; the rest of the profile stays.
$c=Unlisted-Fixture ''
Write-Text (Join-Path $c.Profile 'config.txt') ''
$null=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') 'Empty settings carried to the new version'
Check ((Text (Join-Path $c.Profile 'cameras.txt')) -eq 'personal camera') 'Empty settings: cameras lost'
# Deleting config.txt is how players reset: the spare copy must not bring it back, then or later.
$c=Unlisted-Fixture ''
$null=Select-WuWaBuild $c 'new'
Write-Text (Join-Path $c.Profile 'config.txt.bak') 'WindowMode_PlaneWidth=5.5'
Remove-Item -LiteralPath (Join-Path $c.Profile 'config.txt')
$null=Select-WuWaBuild $c 'new'
Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') 'Deleted settings came back'
Check (-not (Test-Path (Join-Path $c.Profile 'config.txt.bak'))) 'The spare copy of deleted settings stayed'
$c=Unlisted-Fixture ''
Write-Text (Join-Path $c.Profile 'config.txt.bak') 'WindowMode_PlaneWidth=5.5'
$null=Select-WuWaBuild $c 'new' -ResetToSupplied
Check (-not (Test-Path (Join-Path $c.Profile 'config.txt.bak'))) 'The spare copy stayed after a reset'

# Antivirus holds or has removed the old backend, or its build list is damaged: the launcher's record still stands.
foreach ($odd in @('held','gone','list','broken','nohash','nolist')) {
    $c=Unlisted-Fixture ''
    $state=Get-WuWaBuildState $c; $list=Join-Path $c.Root 'installed/app/dev/wuwa-builds.json'
    $backend=Join-Path $state.selectedRuntime 'UEVRBackend.dll'; $lock=$null
    switch ($odd) {
        'held'   { $lock=[IO.File]::Open($backend,'Open','Read','None') }
        'gone'   { Remove-Item -LiteralPath $backend }
        'list'   { Write-Text $list ((Text $list) -replace '"id":\s*"old"','"id":"other"') }
        'broken' { Write-Text $list '{ not json' }
        'nohash' { Write-Text $list '{"schema":1,"builds":[{"id":"old","name":"Old"}]}' }
        'nolist' { Remove-Item -LiteralPath $list }
    }
    try { $null=Select-WuWaBuild $c 'new' } finally { if ($lock) { $lock.Dispose() } }
    Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=7.25') "Settings reset ($odd)"
    Check ([bool](Get-WuWaBuildState $c).savedProfiles.old) "Settings not kept for going back ($odd)"
}

foreach ($wrong in @('backend','record','runtime','norecord')) {
    $c=Unlisted-Fixture ''
    $state=Get-WuWaBuildState $c
    switch ($wrong) {
        'backend' { Write-Text (Join-Path $state.selectedRuntime 'UEVRBackend.dll') 'another backend' }
        'record'  { $state.selectedBackendSha256 = 'B' * 64; Save-WuWaBuildState $c $state }
        'runtime' { $state.selectedRuntime = Join-Path $c.Root 'elsewhere'; Save-WuWaBuildState $c $state }
        'norecord' { $state.selectedBackendSha256 = ''; Save-WuWaBuildState $c $state }
    }
    $null=Select-WuWaBuild $c 'new'
    Check ((Text (Join-Path $c.Profile 'config.txt')) -eq 'WindowMode_PlaneWidth=2.4') "Unproven predecessor inherited ($wrong)"
}

# ---- 28 Dec 2026: settings lost around a version change ----
# One package folder per version, as the launcher installs them, all sharing one data folder.
function New-World {
    $root = Join-Path ([IO.Path]::GetFullPath($OutputRoot)) ('w' + [guid]::NewGuid().ToString('N').Substring(0, 12))
    [pscustomobject]@{ Root=$root; Profile=(Join-Path $root 'UnrealVRMod/Client-Win64-Shipping'); Data=(Join-Path $root 'data'); Known=@() }
}
function Install($World, [string]$Id, [string]$Folder = $Id) {
    $app = Join-Path $World.Root "versions/$Folder/app"
    foreach ($file in @('UEVRBackend.dll','Custom_UEVR_Injector.exe','openxr_loader.dll','openvr_api.dll','LuaVR.dll')) { Write-Text (Join-Path $app "runtime/$Id/$file") "$Id fixture, never executable" }
    $hash = (Get-FileHash (Join-Path $app "runtime/$Id/UEVRBackend.dll")).Hash
    $build = [pscustomobject]@{id=$Id;name="Name of $Id";runtime="runtime/$Id";seed="builds/$Id/profile";sha256=$hash;graphicsPolicy='game-settings-v2';settingsFrom=@($World.Known | Where-Object id -ne $Id)}
    Write-Text (Join-Path $app 'dev/wuwa-builds.json') ([pscustomobject]@{schema=1;builds=@($build)} | ConvertTo-Json -Depth 8)
    Write-Text (Join-Path $app "builds/$Id/profile/config.txt") "Height=0.000000`r`nHud=2.000000`r`n"
    Write-Text (Join-Path $app "builds/$Id/profile/scripts/controls.lua") "controls of $Id"
    Write-Text (Join-Path $app "builds/$Id/profile/scripts/lang/zh.json") "language of $Id"
    $World.Known = @($World.Known | Where-Object id -ne $Id) + [pscustomobject]@{id=$Id;sha256=$hash;graphicsPolicy='game-settings-v2'}
    Get-WuWaBuildContext -Root $app -Profile $World.Profile -DataRoot $World.Data
}
# What the mod saves while the player plays. The counters are its own.
function Play($World, [string]$Height, [string]$Counter = '1') {
    Write-Text (Join-Path $World.Profile 'config.txt') "FrameworkConfig_MenuOpen=false`r`nHeight=$Height`r`nHud=3.250000`r`nWuWaControls_TipsShown=$Counter`r`n"
    Write-Text (Join-Path $World.Profile 'cameras.txt') "camera_up_offset0=$Height`r`n"
}
function Height($World) {
    foreach ($name in @('config.txt','cameras.txt')) {
        $path = Join-Path $World.Profile $name
        if (-not (Test-Path -LiteralPath $path)) { return "no $name" }
        $line = @(Get-Content -LiteralPath $path | Where-Object { $_ -match '^(Height|camera_up_offset0)=' })[0]
        if ($name -eq 'config.txt') { $value = $line.Split('=')[1] } elseif ($line.Split('=')[1] -ne $value) { return "$value in config.txt, but $line" }
    }
    return $value
}
function Controls($World) { Text (Join-Path $World.Profile 'scripts/controls.lua') }
function Choice($Context, [string]$Id) { $c = Get-WuWaSettingsChoice $Context $Id; return $c.kind + ': ' + (@($c.options | ForEach-Object { $_.key + ' ' + $_.build }) -join ', ') }
function Assert-Clean($World) { Check (-not (Test-Path (Join-Path $World.Profile '.wuwa-switch'))) 'The staging folder was left in the profile' }

# Uninstall ("Restore pre-mod settings"), then a newer version: the settings come back, as they do for the same one.
$w=New-World; $a=Install $w 'v1'
$null=Select-WuWaBuild $a 'v1'; Play $w '14.5'
$null=Restore-WuWaOriginalProfile $a
Check ((Height $w) -eq 'no config.txt') 'The profile is not as it was before the mod'
$b=Install $w 'v2'
Check ((Choice $b 'v2') -eq 'uninstalled: saved v1, supplied v2') "After an uninstall the app does not say that settings are there: $(Choice $b 'v2')"
Check ((Get-WuWaSettingsChoice $b 'v2').options[0].name -eq 'Name of v1' -and (Get-WuWaSettingsChoice $b 'v2').options[0].changedAt) 'The choice names no version or date'
$result=Select-WuWaBuild $b 'v2'
Check ((Height $w) -eq '14.5' -and (Controls $w) -eq 'controls of v2') "Settings lost by uninstall + newer version: $(Height $w)"
Check ($result.settingsFrom -eq 'v1') 'The result does not say whose settings came back'
$null=Restore-WuWaOriginalProfile $b
$null=Select-WuWaBuild (Install $w 'v3') 'v3' -Settings supplied
Check ((Height $w) -eq 'no cameras.txt' -and (Text (Join-Path $w.Profile 'config.txt')) -match 'Height=0.000000') 'The player chose the defaults'
Check ((Text (Join-Path $w.Data 'state.json')) -match '"v2"') 'The settings that were not chosen are not kept'

# Back to the previous version for a while, then an update: the newest settings are not forgotten.
function Back-World {
    $w=New-World; $script:v1=Install $w 'v1'; $null=Select-WuWaBuild $script:v1 'v1'; Play $w '9'
    $script:v2=Install $w 'v2'; $null=Select-WuWaBuild $script:v2 'v2'; Play $w '14.5'
    return $w
}
$w=Back-World
Check ((Choice $v1 'v1') -eq 'own: saved v1, current v2') "Going back: $(Choice $v1 'v1')"
$null=Select-WuWaBuild $v1 'v1'
Check ((Height $w) -eq '9') 'Going back did not bring the settings of that version'
Check ((Choice $v2 'v2') -eq ': ') 'Forward again with nothing changed: there is nothing to ask'
Play $w '9' '2' # opened the menu, a tip was counted
$v3=Install $w 'v3'
Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Update after going back: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'
Check ((Height $w) -eq '14.5' -and (Controls $w) -eq 'controls of v3') "Not asked: the newest settings must win, got $(Height $w)"
Play $w '15'; $v4=Install $w 'v4'
Check ((Choice $v4 'v4') -eq ': ') 'An ordinary update asks something'
$null=Select-WuWaBuild $v4 'v4'; Check ((Height $w) -eq '15') 'An ordinary update lost the settings'
# The player answers.
foreach ($case in @(@('saved','14.5'),@('current','9'))) {
    $w=Back-World; $null=Select-WuWaBuild $v1 'v1' -Settings saved
    $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') 'No question after an answered step back'
    $null=Select-WuWaBuild $v3 'v3' -Settings $case[0]
    Check ((Height $w) -eq $case[1]) "Chose $($case[0]), got $(Height $w)"
    Check ((Choice (Install $w 'v4') 'v4') -eq ': ') 'Asked again after an answer'
}
# A setting that came with v2 (moved shortcuts, 4.0.0): v1 has no line for it. Going on with the settings changed in v1
# must not put it back to its default, neither in v2 again nor in a version after it, asked or not.
$latin = [Text.Encoding]::GetEncoding(28591)
$moved = "WuWaControls_PadRecenter=1`r`nWuWaControls_PadGameUi=0`r`nWuWa_Name=" + $latin.GetString([Text.Encoding]::UTF8.GetBytes([string][char]0x9EA6 + ' = ' + [char]0xDC)) + "`r`nVR_WuWaLater=`r`n"
function Raw($World) { $latin.GetString([IO.File]::ReadAllBytes((Join-Path $World.Profile 'config.txt'))) }
foreach ($next in @('v2','v3')) { foreach ($asked in @($true,$false)) {
    if ($next -eq 'v2' -and -not $asked) { continue } # v2 then gets its own set back, whole
    $w=Back-World; $file=Join-Path $w.Profile 'config.txt'
    [IO.File]::WriteAllBytes($file, $latin.GetBytes((Raw $w) + $moved + "Unrelated=5`r`n"))
    $null=Select-WuWaBuild $v1 'v1' -Settings saved; Check (-not (Raw $w).Contains('PadRecenter')) 'v1 did not get its own settings back'
    Play $w '11'; [IO.File]::WriteAllBytes($file, $latin.GetBytes((Raw $w).TrimEnd() + "`r`nWuWa_Known=mine")); $played = Raw $w
    $to = if ($next -eq 'v2') { $v2 } else { Install $w 'v3' }
    if ($asked) { $null=Select-WuWaBuild $to $next -Settings current } else { $null=Select-WuWaBuild $to $next }
    $now = Raw $w
    Check ($now -ceq ($played + "`r`n" + $moved)) "$next, asked $asked`: the later settings were lost, or something else changed:`n$now"
    Check ((Height $w) -eq '11') "$next`: the settings in use were not taken: $(Height $w)"
} }
# Known in both: the ones in use count, and no line comes twice.
$w=Back-World; $file=Join-Path $w.Profile 'config.txt'; [IO.File]::WriteAllText($file, (Raw $w) + "WuWaControls_PadRecenter=1`r`n")
$null=Select-WuWaBuild $v1 'v1' -Settings saved; Play $w '11'; [IO.File]::WriteAllText($file, (Raw $w) + "WuWaControls_PadRecenter=5`r`n")
$null=Select-WuWaBuild $v2 'v2' -Settings current; Check (([regex]::Matches((Raw $w), 'PadRecenter=')).Count -eq 1 -and (Raw $w).Contains('PadRecenter=5')) 'A setting both sets have was changed or doubled'
$w=Back-World; $null=Select-WuWaBuild $v1 'v1' -Settings current
Check ((Height $w) -eq '14.5' -and (Controls $w) -eq 'controls of v1') "Going back with the settings in use: $(Height $w)"
Check ((Choice (Install $w 'v3') 'v3') -eq ': ') 'Brought along: there is only one set'
$null=Select-WuWaBuild $v2 'v2'; Check ((Height $w) -eq '14.5') 'And forward again'
# Changed in the older version since: those are the newest now. The others stay on offer until the player has chosen.
$w=Back-World; $null=Select-WuWaBuild $v1 'v1'; Play $w '11'
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: current v1, saved v2') "Changed after going back: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '11') "The settings in use were changed last, got $(Height $w)"
$v4=Install $w 'v4'; Check ((Choice $v4 'v4') -eq 'left: current v3, saved v2') "Not asked yet, and not offered again: $(Choice $v4 'v4')"
# The step back was made by an older launcher, which did not write it down.
$w=Back-World; $null=Select-WuWaBuild $v1 'v1'
$state=Get-WuWaBuildState $v1; $state.PSObject.Properties.Remove('leftSettings'); Save-WuWaBuildState $v1 $state
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Step back by an older launcher: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') 'Step back by an older launcher: settings lost'
# As it really is: the update before that was made by this launcher, and the older one leaves its empty record in the file.
function Keep-Record($State, $Noted) { foreach ($name in 'leftSettings','leftSettingsAt') { if ($Noted.PSObject.Properties[$name]) { $State | Add-Member -NotePropertyName $name -NotePropertyValue $Noted.$name -Force } } }
$w=Back-World; $noted=Get-WuWaBuildState $v2; Check ($noted.PSObject.Properties['leftSettings'] -and -not $noted.leftSettings) 'An ordinary update writes an empty record'
$null=Select-WuWaBuild $v1 'v1'
$state=Get-WuWaBuildState $v1; Keep-Record $state $noted; Save-WuWaBuildState $v1 $state
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Step back by an older launcher, record kept: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Step back by an older launcher, record kept: settings lost, got $(Height $w)"
# A package older than the version that is left does not know its name: 'from' stays empty and nothing is saved under it.
function Forget-Record($Context, $Noted) { $state = Get-WuWaBuildState $Context; foreach ($name in 'leftSettings','leftSettingsAt') { $state.PSObject.Properties.Remove($name) }; Keep-Record $state $Noted; Save-WuWaBuildState $Context $state }
function Three-World {
    $w=New-World; $script:v0=Install $w 'v0'; $null=Select-WuWaBuild $script:v0 'v0'; Play $w '5'
    $script:v1=Install $w 'v1'; $null=Select-WuWaBuild $script:v1 'v1'; Play $w '9'
    $script:v2=Install $w 'v2'; $null=Select-WuWaBuild $script:v2 'v2'; Play $w '14.5'; return $w
}
# As an older script leaves it that hands nothing over: the settings its package supplies.
function Supplied($World) { Write-Text (Join-Path $World.Profile 'config.txt') "Height=0.000000`r`nHud=2.000000`r`nWuWaControls_TipsShown=1`r`n"; Write-Text (Join-Path $World.Profile 'cameras.txt') "camera_up_offset0=0.000000`r`n" }
function Step-Nameless($World, $Newer, $Older) {
    $noted = Get-WuWaBuildState $Newer; $null = Select-WuWaBuild $Older 'v1'; $state = Get-WuWaBuildState $Older
    $state.savedProfiles.PSObject.Properties.Remove('v2'); Keep-Record $state $noted; Save-WuWaBuildState $Older $state
    $record = Join-Path $state.lastBackup 'transaction.json'; $step = Text $record | ConvertFrom-Json; $step.from = ''; Write-Text $record ($step | ConvertTo-Json -Depth 8)
}
$w=Back-World; Step-Nameless $w $v2 $v1; Check ((Choice $v2 'v2') -eq ': ') "Nameless step, nothing changed: there is nothing to ask, got $(Choice $v2 'v2')"
$null=Select-WuWaBuild $v2 'v2'; Check ((Height $w) -eq '14.5') "Nameless step, forward again: settings lost, got $(Height $w)"
$w=Back-World; Step-Nameless $w $v2 $v1; Play $w '11'; Check ((Choice $v2 'v2') -eq 'own: saved v2, current v1') "Nameless step, changed after going back: $(Choice $v2 'v2')"
$null=Select-WuWaBuild $v2 'v2' -Settings current; Check ((Height $w) -eq '11') "Nameless step, the ones in use were chosen, got $(Height $w)"
$w=Back-World; Step-Nameless $w $v2 $v1; $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Nameless step, then an update: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Nameless step, then an update: settings lost, got $(Height $w)"
# Released versions only, which write nothing down: back, tuned there, a look at the newer one, back again, then an update.
# What was tuned is in use and is the newest: nothing older comes before it.
function Old-Step($Context, [string]$Id) { $null = Select-WuWaBuild $Context $Id; Forget-Record $Context ([pscustomobject]@{}) }
foreach ($how in 'updated','uninstalled first') {
    $w=New-World; $v1=Install $w 'v1'; Old-Step $v1 'v1'; Play $w '9'; $v2=Install $w 'v2'; Old-Step $v2 'v2'
    Old-Step $v1 'v1'; Play $w '14.5'; Old-Step $v2 'v2'; Old-Step $v1 'v1'; Check ((Height $w) -eq '14.5') "Forth and back ($how): not the settings that were tuned, got $(Height $w)"
    if ($how -ne 'updated') { $null=Restore-WuWaOriginalProfile $v1 }
    $v3=Install $w 'v3'; $offer=Choice $v3 'v3'; $null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Forth and back ($how): older settings came back, got $(Height $w), offered $offer"
}
# Tuned in the older version, taken along by an update, then a step back with nothing changed: "nothing changed" does not
# make those old. They are the newest, so the step back asks, and the next version starts with them or offers them.
$w=Back-World; $null=Select-WuWaBuild $v1 'v1'; Play $w '11'; $v3=Install $w 'v3'; $null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '11') "Tuned before the update: got $(Height $w)"
$offer=Choice $v2 'v2'; Check ($offer -eq 'own: saved v2, current v3') "A step back from the newest settings does not ask: $offer"
$null=Select-WuWaBuild $v2 'v2'; Check ((Height $w) -eq '14.5') "A step back: not that version's own settings, got $(Height $w)"
$v4=Install $w 'v4'; $offer=Choice $v4 'v4'; $null=Select-WuWaBuild $v4 'v4'; Check ((Height $w) -eq '11' -and $offer -eq 'left: saved v3, current v2') "Tuned before the update, looked back, updated: got $(Height $w), offered $offer"
# There is an older copy of the version's own settings, from an earlier visit: the newest step counts.
$w=Three-World; $null=Select-WuWaBuild $v1 'v1'; Play $w '16'; $noted=Get-WuWaBuildState $v1; $older=$noted.savedProfiles.v1
$null=Select-WuWaBuild $v0 'v0'; $state=Get-WuWaBuildState $v0; if ($older) { $state.savedProfiles.v1=$older } else { $state.savedProfiles.PSObject.Properties.Remove('v1') }
Keep-Record $state $noted; Save-WuWaBuildState $v0 $state
$record=Join-Path $state.lastBackup 'transaction.json'; $step=Text $record | ConvertFrom-Json; $step.from=''; Write-Text $record ($step | ConvertTo-Json -Depth 8)
$null=Select-WuWaBuild $v1 'v1'; Check ((Height $w) -eq '16') "Nameless step, an older copy is there: got $(Height $w)"
# A file of that version was damaged, before or after going back: its settings are still there, for it and for a newer one.
foreach ($when in 'before','after') {
    $w=Back-World; $dll=Join-Path (Get-WuWaSelectedRuntime $v2) 'UEVRBackend.dll'
    if ($when -eq 'before') { Write-Text $dll 'damaged' }; Step-Nameless $w $v2 $v1; if ($when -eq 'after') { Write-Text $dll 'damaged' }
    $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Damaged $when going back, a newer version: $(Choice $v3 'v3')"
    $again=Install $w 'v2' 'v2-repaired'; $null=Select-WuWaBuild $again 'v2'; Check ((Height $w) -eq '14.5') "Damaged $when going back, then repaired: settings lost, got $(Height $w)"
}
# The older version for the first time, and changed there: those are the newest.
$w=New-World; $v1=Install $w 'v1'; $v2=Install $w 'v2'; $null=Select-WuWaBuild $v2 'v2'; Play $w '14.5'; Step-Nameless $w $v2 $v1; Play $w '11'
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: current v1, saved v2') "Older version for the first time, changed there: $(Choice $v3 'v3')"
# The same, and the older version was never used before: it starts with its supplied settings.
foreach ($next in 'v2','v3') {
    $w=New-World; $v1=Install $w 'v1'; $v2=Install $w 'v2'; $null=Select-WuWaBuild $v2 'v2'; Play $w '14.5'; Step-Nameless $w $v2 $v1; Supplied $w
    $to=if ($next -eq 'v2') { $v2 } else { Install $w 'v3' }; Check ((Choice $to $next) -match 'saved v2, current v1$') "Older version for the first time, then ${next}: $(Choice $to $next)"
    $null=Select-WuWaBuild $to $next; Check ((Height $w) -eq '14.5') "Older version for the first time, then ${next}: settings lost, got $(Height $w)"
}
# Two steps back with nothing changed in between, by this launcher (asked or not) or by an older one.
foreach ($how in 'asked','not asked','older launchers') {
    $w=Three-World; $noted=Get-WuWaBuildState $v2
    foreach ($step in @(@($v1,'v1'),@($v0,'v0'))) {
        if ($how -eq 'asked') { $null=Select-WuWaBuild $step[0] $step[1] -Settings saved } else { $null=Select-WuWaBuild $step[0] $step[1] }
        if ($how -eq 'older launchers') { Forget-Record $step[0] $noted }
    }
    Check ((Height $w) -eq '5') "Two steps back, ${how}: got $(Height $w)"
    $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v0') "Two steps back, ${how}: $(Choice $v3 'v3')"
    $null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Two steps back, ${how}, update: settings lost, got $(Height $w)"
}
# Changed in the version between: those are the newest.
$w=Three-World; $null=Select-WuWaBuild $v1 'v1'; Play $w '11'; $null=Select-WuWaBuild $v0 'v0'
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v1, current v0') "Two steps back, changed in between: $(Choice $v3 'v3')"
# Back, then uninstalled: the ones from before going back. Uninstalled twice: the first time counts.
foreach ($how in 'this launcher','older launcher') {
    $w=Back-World; $noted=Get-WuWaBuildState $v2; $null=Select-WuWaBuild $v1 'v1'; if ($how -eq 'older launcher') { Forget-Record $v1 $noted }
    $null=Restore-WuWaOriginalProfile $v1; $null=Restore-WuWaOriginalProfile $v1
    $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'uninstalled: saved v2, supplied v3') "Back by ${how}, uninstalled twice: $(Choice $v3 'v3')"
    $null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Back by ${how}, uninstalled twice: settings lost, got $(Height $w)"
}
# Uninstalled, then an older version for the first time, by its own launcher: it knows nothing of the settings from before.
$w=New-World; $v1=Install $w 'v1'; $v2=Install $w 'v2'; $null=Select-WuWaBuild $v2 'v2'; Play $w '14.5'; $noted=Get-WuWaBuildState $v2; $null=Restore-WuWaOriginalProfile $v2
$null=Select-WuWaBuild $v1 'v1' -Settings supplied; Forget-Record $v1 $noted; Supplied $w
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Uninstalled, older version for the first time: $(Choice $v3 'v3')"
$null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Uninstalled, older version for the first time: settings lost, got $(Height $w)"
# A repair in between passes the offer on.
$w=Back-World; $null=Select-WuWaBuild $v1 'v1'; Play $w '11'; $null=Select-WuWaBuild (Install $w 'v1' 'v1-repaired') 'v1' -ResetToSupplied
$v3=Install $w 'v3'; Check ((Choice $v3 'v3') -match 'saved v2') "Reset after going back: the settings that were left are not on offer: $(Choice $v3 'v3')"
# Uninstalled, then an older version with settings of its own, then an update: the ones from before the uninstall.
foreach ($older in @('this launcher','an older launcher')) {
    $w=Back-World; $null=Restore-WuWaOriginalProfile $v2; $noted=Get-WuWaBuildState $v2; $null=Select-WuWaBuild $v1 'v1'
    Check ((Height $w) -eq '9') 'The older version did not get its own settings'
    if ($older -eq 'an older launcher') { $state=Get-WuWaBuildState $v1; Keep-Record $state $noted; Save-WuWaBuildState $v1 $state }
    $v3=Install $w 'v3'; Check ((Choice $v3 'v3') -eq 'left: saved v2, current v1') "Uninstall, older version by ${older}, update: $(Choice $v3 'v3')"
    $null=Select-WuWaBuild $v3 'v3'; Check ((Height $w) -eq '14.5') "Uninstall, older version by ${older}, update: got $(Height $w)"
}

# "Repair mod files": the same version again in a new folder, because the old backend is damaged or gone.
foreach ($odd in @('damaged','gone','fine')) {
    $w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $w '14.5'
    $dll=Join-Path $a.Root 'runtime/v1/UEVRBackend.dll'
    if ($odd -eq 'damaged') { Write-Text $dll 'half of it is' } elseif ($odd -eq 'gone') { Remove-Item -LiteralPath $dll }
    $null=Select-WuWaBuild (Install $w 'v1' 'v1-repaired') 'v1'
    Check ((Height $w) -eq '14.5') "Repair reset the settings (backend $odd)"
    Check ([bool](Get-WuWaBuildState $a).savedProfiles.v1) "Repair forgot the settings (backend $odd)"
}

# Another program holds one file: nothing changes, and the next try works. Also while uninstalling.
function Start-Sleep { } # no need to wait for a virus scanner here
# The very first install stops half way: nothing of the mod stays, and it does not become "before the mod" either.
$w=New-World; $a=Install $w 'v1'; $null=New-Item -ItemType Directory -Path (Join-Path $w.Profile 'scripts') -Force; Write-Text (Join-Path $w.Profile 'scripts/mine.lua') 'mine'
$lock=[IO.File]::Open((Join-Path $w.Profile 'scripts/mine.lua'),'Open','Read','Read'); $message=''
try { $null=Select-WuWaBuild $a 'v1' } catch { $message=$_.Exception.Message } finally { $lock.Dispose() }
Check ($message -match 'not changed') "First install, a held file: $message"
Check ((@(Get-ChildItem -LiteralPath $w.Profile -Recurse -File | ForEach-Object Name) -join ',') -eq 'mine.lua') "First install, a held file: files of the mod stayed: $(@(Get-ChildItem -LiteralPath $w.Profile -Recurse -File | ForEach-Object Name) -join ', ')"
$w=New-World; $a=Install $w 'v1'; $save=${function:Save-WuWaBuildState}; ${function:Save-WuWaBuildState}={ throw 'There is not enough space on the disk.' }
try { $null=Select-WuWaBuild $a 'v1' } catch { $message=$_.Exception.Message } finally { ${function:Save-WuWaBuildState}=$save }
Check ($message -match 'not enough space') "First install, disk full: $message"
Check (@(Get-ChildItem -LiteralPath $w.Profile -Recurse -File -Force).Count -eq 0) "First install, disk full: files of the mod stayed: $(@(Get-ChildItem -LiteralPath $w.Profile -Recurse -File -Force | ForEach-Object Name) -join ', ')"
$null=Select-WuWaBuild $a 'v1'; $null=Restore-WuWaOriginalProfile $a
Check (@(Get-ChildItem -LiteralPath $w.Profile -Recurse -File | Where-Object Name -ne 'injector_config.txt').Count -eq 0) 'Uninstall after a first try that failed: not as before the mod'
foreach ($held in @('scripts/controls.lua','imgui.ini','config.txt','injector_config.txt')) {
    $w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $w '14.5'; Write-Text (Join-Path $w.Profile 'imgui.ini') 'window'
    $b=Install $w 'v2'; $before=(Get-WuWaSnapshotHashes $w.Profile | ConvertTo-Json); $selected=Text $a.State
    foreach ($action in @({ Select-WuWaBuild $b 'v2' }, { Restore-WuWaOriginalProfile $a })) {
        $lock=[IO.File]::Open((Join-Path $w.Profile $held),'Open','Read','Read'); $message=''
        try { $null=& $action } catch { $message=$_.Exception.Message } finally { $lock.Dispose() }
        Check ($message -match [regex]::Escape($held.Split('/')[0]) -and $message -match 'not changed') "Held $held, and the message is: $message"
        Check ((Get-WuWaSnapshotHashes $w.Profile | ConvertTo-Json) -eq $before) "Held ${held}: the profile was changed"
        Check ((Text $a.State) -eq $selected) "Held ${held}: the switch was written down"
        Assert-Clean $w
    }
    $null=Select-WuWaBuild $b 'v2'
    Check ((Height $w) -eq '14.5' -and (Controls $w) -eq 'controls of v2') "Held ${held}: the second try lost the settings"
}

# The power goes at any moment: before or after any file is moved, or the state is written. The process ends there, so
# nothing is put back; the next start must do it. All of the old version or all of the new one, never in between.
$moveItem=${function:Move-WuWaItem}; $undo=${function:Undo-WuWaProfileSwitch}; $complete=${function:Complete-WuWaProfileSwitch}; $saveState=${function:Save-WuWaBuildState}
function Cut([int]$At, [scriptblock]$Action) {
    $script:step=0; $script:cut=$At; $script:gone=$false
    function script:Power { if ($script:gone) { return $false }; if ($script:step++ -eq $script:cut) { $script:gone=$true; throw 'power cut' }; return $true }
    ${function:script:Move-WuWaItem}={ param([string]$From,[string]$To) $null=Power; & $moveItem $From $To }
    ${function:script:Save-WuWaBuildState}={ param($Context,$State) $null=Power; & $saveState $Context $State; $null=Power }
    ${function:script:Undo-WuWaProfileSwitch}={ param([string]$Profile) if (-not $script:gone) { & $undo $Profile } }
    ${function:script:Complete-WuWaProfileSwitch}={ param([string]$Profile) if (-not $script:gone) { $null=Power; & $complete $Profile } }
    try { $null=& $Action } catch { if ($_.Exception.Message -notmatch 'power cut') { throw } }
    finally {
        ${function:script:Move-WuWaItem}=$moveItem; ${function:script:Save-WuWaBuildState}=$saveState
        ${function:script:Undo-WuWaProfileSwitch}=$undo; ${function:script:Complete-WuWaProfileSwitch}=$complete
    }
    return $script:gone
}
$template=New-World; $a=Install $template 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $template '14.5'
Write-Text (Join-Path $template.Profile 'config.txt.bak') 'Height=13'; Write-Text (Join-Path $template.Profile 'plugins/own.txt') 'mine'
$b=Install $template 'v2'
Copy-Item -LiteralPath $template.Profile -Destination (Join-Path $template.Root 'kept-profile') -Recurse
Copy-Item -LiteralPath $template.Data -Destination (Join-Path $template.Root 'kept-data') -Recurse
$cuts=0
foreach ($kind in @('update','restore')) {
    for ($at=0; ; $at++) {
        Remove-Item -LiteralPath $template.Profile, $template.Data -Recurse -Force
        Copy-Item -LiteralPath (Join-Path $template.Root 'kept-profile') -Destination $template.Profile -Recurse
        Copy-Item -LiteralPath (Join-Path $template.Root 'kept-data') -Destination $template.Data -Recurse
        $was=Cut $at { if ($kind -eq 'update') { Select-WuWaBuild $b 'v2' } else { Restore-WuWaOriginalProfile $a } }
        if (-not $was) { break }
        $cuts++
        if ($at % 2) { $null=Get-WuWaSettingsChoice $b 'v2' } # the app looks first
        $null=Select-WuWaBuild $b 'v2'
        Check ((Height $template) -eq '14.5' -and (Controls $template) -eq 'controls of v2') "Cut off ($kind, step $at): $(Height $template), $(Controls $template)"
        Check ((Text (Join-Path $template.Profile 'plugins/own.txt')) -eq 'mine') "Cut off ($kind, step $at): the player's own file is gone"
        Assert-Clean $template
        if ($at % 3) { continue }
        $null=Select-WuWaBuild $a 'v1'
        Check ((Height $template) -eq '14.5' -and (Controls $template) -eq 'controls of v1') "Cut off ($kind, step $at), then back: $(Height $template)"
    }
}
Check ($cuts -ge 25) "Only $cuts moments were tried"
# Cut off, and then played without the launcher: what the mod saved since is the newest.
$w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $w '14.5'; $b=Install $w 'v2'
Check (Cut 1 { Select-WuWaBuild $b 'v2' }) 'Not cut off'
Play $w '16'; foreach ($name in @('config.txt','cameras.txt')) { (Get-Item (Join-Path $w.Profile $name)).LastWriteTimeUtc=[DateTime]::UtcNow.AddMinutes(5) }
$null=Select-WuWaBuild $b 'v2'; Check ((Height $w) -eq '16') "Played after the cut: $(Height $w)"
# A leftover record (its folder could not be cleared) must not take away what the mod wrote later.
$w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Remove-Item (Join-Path $w.Profile 'cameras.txt') -ErrorAction SilentlyContinue
$stage=Join-Path $w.Profile '.wuwa-switch'; Write-Text (Join-Path $stage 'switch.json') '{"schema":1,"backup":"none","there":["config.txt","scripts"]}'
(Get-Item (Join-Path $stage 'switch.json')).LastWriteTimeUtc=[DateTime]::UtcNow.AddHours(-1); Play $w '17'
$null=Select-WuWaBuild (Install $w 'v2') 'v2'; Check ((Height $w) -eq '17') "Leftover record: $(Height $w)"
# A copy without settings never takes the place of one with settings.
$w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $w '14.5'; $b=Install $w 'v2'
$null=Select-WuWaBuild $b 'v2'; $null=Select-WuWaBuild $a 'v1'; Remove-Item -LiteralPath (Join-Path $w.Profile 'config.txt')
$null=Select-WuWaBuild $b 'v2'; $null=Select-WuWaBuild $a 'v1'
Check ((Height $w) -eq '14.5') "The remembered settings were swapped for an empty copy: $(Height $w)"

# state.json damaged or gone: its spare copy, and without one the newest backup.
foreach ($spare in @($true,$false)) {
    foreach ($damage in @('empty','zeros','cut','gone')) {
        $w=New-World; Write-Text (Join-Path $w.Profile 'config.txt') 'Height=1' # another UEVR profile, from before the mod
        Write-Text (Join-Path $w.Profile 'cameras.txt') 'camera_up_offset0=1'
        $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1' -Settings supplied; Play $w '14.5'
        $all=Text $a.State
        switch ($damage) {
            'empty' { Write-Text $a.State '' }
            'zeros' { [IO.File]::WriteAllBytes($a.State, [byte[]]::new($all.Length)) }
            'cut'   { Write-Text $a.State $all.Substring(0, [int]($all.Length / 2)) }
            'gone'  { Remove-Item -LiteralPath $a.State }
        }
        if (-not $spare) { Remove-Item -LiteralPath ($a.State + '.bak') }
        $state=Get-WuWaBuildState $a
        Check ($state.selected -eq 'v1' -and $state.originalBackup -and $state.lastBackup -eq $state.originalBackup) "State $damage (spare copy: $spare): not found again"
        $null=Select-WuWaBuild $a 'v1'; Check ((Height $w) -eq '14.5') "State ${damage}: launching the same version lost the settings"
        Check ((Text $a.State) -match '"selected":\s+"v1"') "State ${damage}: not written again"
        $b=Install $w 'v2'; $null=Select-WuWaBuild $b 'v2'; Check ((Height $w) -eq '14.5') "State ${damage}: the update lost the settings"
        $null=Restore-WuWaOriginalProfile $b; Check ((Height $w) -eq '1') "State ${damage}: the settings from before the mod did not come back, but $(Height $w)"
    }
}
# After a failed switch the newest backup is not what is in use.
$w=New-World; $a=Install $w 'v1'; $null=Select-WuWaBuild $a 'v1'; Play $w '14.5'; $b=Install $w 'v2'
$lock=[IO.File]::Open((Join-Path $w.Profile 'config.txt'),'Open','Read','Read'); try { $null=Select-WuWaBuild $b 'v2' } catch { } finally { $lock.Dispose() }
Remove-Item -LiteralPath $a.State, ($a.State + '.bak')
Check ((Get-WuWaBuildState $a).selected -eq 'v1') 'A switch that was taken back counts as done'

Write-Output 'PASS: compatible upgrade/settings/scripts/backup; wrong hash/reset/saved-target precedence; restore-reapply and stale no-op restoration receipts; missing/blank config.txt restored; unlisted installed predecessor keeps settings, unproven ones do not; deleted, unplugged, held or damaged predecessor; empty, deleted and spare settings files; uninstall and newer version; going back and which settings to use; repair; held files; cut off at every step; damaged state.'
