# Build/profile switching shared by the command line and the WuWa launcher.
# Profiles are immutable snapshots; switching never overwrites a saved snapshot.
Set-StrictMode -Version 2
. (Join-Path $PSScriptRoot 'WuWaGraphicsPolicy.ps1')
. (Join-Path $PSScriptRoot 'WuWaSteamStart.ps1')

$script:WuWaManaged = @('config.txt','wuwa-profile-defaults.txt','user_script.txt','cameras.txt','imgui.ini','cvars_standard.txt','cvars_data.txt','wuwa-graphics-policy.json','scripts','plugins')

# Writable state location. The development workspace keeps its existing
# extracted\build-manager folder. A portable package (app\portable.json) keeps
# read-only files in its own folder and user state under LOCALAPPDATA, so a
# re-extracted or moved package still finds its backups. Elevated helpers get
# -DataRoot explicitly: UAC does not pass the caller's environment through.
function Get-WuWaDataRoot {
    param([Parameter(Mandatory)][string]$Root, [string]$DataRoot)
    if ($DataRoot) { return [IO.Path]::GetFullPath($DataRoot).TrimEnd('\') }
    if (Test-Path -LiteralPath (Join-Path $Root 'portable.json') -PathType Leaf) {
        if (-not $env:LOCALAPPDATA) { throw 'LOCALAPPDATA is unavailable, so launcher settings have nowhere to be saved.' }
        return [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'WuWa VR Launcher')).TrimEnd('\')
    }
    return [IO.Path]::GetFullPath((Join-Path $Root 'extracted\build-manager')).TrimEnd('\')
}

function Get-WuWaBuildContext {
    param([string]$Root = (Split-Path -Parent $PSScriptRoot), [string]$Profile, [string]$DataRoot)
    if (-not $Profile) { $Profile = Join-Path $env:APPDATA 'UnrealVRMod\Client-Win64-Shipping' }
    $data = Get-WuWaDataRoot -Root $Root -DataRoot $DataRoot
    [pscustomobject]@{
        Root = [IO.Path]::GetFullPath($Root)
        Profile = [IO.Path]::GetFullPath($Profile)
        Data = $data
        Catalog = Join-Path $Root 'dev\wuwa-builds.json'
        State = Join-Path $data 'state.json'
        Backups = Join-Path $data 'snapshots'
        Settings = Join-Path $data 'settings.json'
    }
}

# Game start preference written by the portable launcher. Without a settings
# file the original behavior applies: open the official launcher at its
# default path. 'manual' means the player presses Play in Steam/Epic/etc.
function Get-WuWaLaunchSettings {
    param($Context)
    $result = [pscustomobject]@{ Mode = 'launcher'; Launcher = ''; Shipping = '' }
    if (-not (Test-Path -LiteralPath $Context.Settings -PathType Leaf)) { return $result }
    $saved = Get-Content -LiteralPath $Context.Settings -Raw -Encoding UTF8 | ConvertFrom-Json
    $mode = ''
    if ($saved.PSObject.Properties['gameStart']) { $mode = [string]$saved.gameStart }
    if ($mode -eq 'manual') { $result.Mode = 'manual'; return $result }
    if ($mode -and $mode -notin @('launcher','steam')) { throw 'Launcher settings name an unknown game start method. Choose the game location again.' }
    $path = ''
    if ($saved.PSObject.Properties['gameLauncher']) { $path = [string]$saved.gameLauncher }
    if ($mode -eq 'steam') {
        $game = Get-WuWaSteamGame -Bootstrap $path
        $result.Mode = 'steam'; $result.Launcher = $game.Bootstrap; $result.Shipping = $game.Shipping
        return $result
    }
    if ($path) {
        if (-not [IO.Path]::IsPathRooted($path) -or $path -match '["\r\n]' -or [IO.Path]::GetFileName($path) -ne 'launcher.exe' -or -not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "The saved game launcher was not found: $path. Choose the game location again, or select 'I will start the game myself'."
        }
        $result.Launcher = [IO.Path]::GetFullPath($path)
    }
    return $result
}

function Get-WuWaBuildCatalog {
    param($Context)
    $catalog = Get-Content -LiteralPath $Context.Catalog -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($catalog.schema -ne 1) { throw 'Unsupported WuWa build catalog.' }
    return $catalog.builds
}

function Get-WuWaBusyProcesses {
    @(Get-Process -Name 'Client-Win64-Shipping','Wuthering Waves','Custom_UEVR_Injector','UEVRInjector' -ErrorAction SilentlyContinue)
}

function Assert-WuWaProfileIdle {
    $busy = @(Get-WuWaBusyProcesses)
    if ($busy.Count) { throw ('Close WuWa and the injector before changing builds. Running: ' + (($busy | ForEach-Object { $_.ProcessName + ' (' + $_.Id + ')' }) -join ', ')) }
}

function Assert-WuWaBuildFiles {
    param($Context, $Build)
    $runtime = [IO.Path]::GetFullPath((Join-Path $Context.Root $Build.runtime))
    $runtimeRoot = [IO.Path]::GetFullPath((Join-Path $Context.Root 'runtime')) + '\'
    if (-not $runtime.StartsWith($runtimeRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Runtime is outside this project.' }
    foreach ($name in @('UEVRBackend.dll','Custom_UEVR_Injector.exe','openxr_loader.dll','openvr_api.dll','LuaVR.dll')) {
        if (-not (Test-Path -LiteralPath (Join-Path $runtime $name) -PathType Leaf)) { throw "Missing build file: $name" }
    }
    if ((Get-FileHash -LiteralPath (Join-Path $runtime 'UEVRBackend.dll') -Algorithm SHA256).Hash -ne $Build.sha256) { throw "Backend hash differs from the registered build: $($Build.name)" }
    return $runtime
}

function Get-WuWaSelectedRuntime {
    param($Context)
    $path = Join-Path $Context.Profile 'injector_config.txt'
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    # Written as UTF-8 below; Windows PowerShell would otherwise read ANSI and
    # garble a folder name with non-English characters.
    $lines = @(Get-Content -LiteralPath $path -Encoding UTF8 | Where-Object { $_ -like 'custom_var_urvr_folder=*' })
    if ($lines.Count -ne 1) { throw 'Injector must have exactly one backend selection.' }
    return $lines[0].Substring('custom_var_urvr_folder='.Length).Trim()
}

# '' when the file is not there or cannot be read now: an unplugged drive, or an antivirus program holding it.
function Get-WuWaReadableHash {
    param([string]$Path)
    try {
        if (-not [IO.File]::Exists($Path)) { return '' }
        return [string](Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
    } catch { return '' }
}

# The version in use, when the new package was never told about it (every private test, up to Test 35). The launcher
# wrote down which backend it checked and applied, and where. As long as no other backend sits there now, the settings
# in the profile are that version's and go along to the new one. A backend that is gone or unreadable changes nothing
# about that; a different one, or a name without a record, hands over nothing. Never an error: this also runs on Launch
# and Reset.
function Get-WuWaInstalledPredecessor {
    param($State, [string]$Runtime)
    foreach ($name in @('selected','selectedRuntime','selectedBackendSha256')) {
        if (-not $State.PSObject.Properties[$name] -or -not $State.$name) { return $null }
    }
    if ($State.selectedRuntime -ne $Runtime -or $State.selectedBackendSha256 -notmatch '^[a-fA-F0-9]{64}$') { return $null }
    try {
        $hash = Get-WuWaReadableHash ([IO.Path]::Combine($Runtime, 'UEVRBackend.dll'))
        if ($hash -and $hash -ne $State.selectedBackendSha256) { return $null }
        $policy = ''
        if ($State.PSObject.Properties['selectedGraphicsPolicy']) { $policy = [string]$State.selectedGraphicsPolicy }
        else {
            # Older launchers did not record the policy; that package's own build list has it, if it can still be read.
            try {
                $list = [IO.Path]::Combine([IO.Path]::GetDirectoryName([IO.Path]::GetDirectoryName($Runtime)), 'dev\wuwa-builds.json')
                $entry = @(([IO.File]::ReadAllText($list) | ConvertFrom-Json).builds | Where-Object { $_.id -eq $State.selected })
                if ($entry.Count -eq 1 -and $entry[0].PSObject.Properties['graphicsPolicy']) { $policy = [string]$entry[0].graphicsPolicy }
            } catch { $policy = '' }
        }
        return [pscustomobject]@{ id=$State.selected; sha256=$State.selectedBackendSha256; graphicsPolicy=$policy }
    } catch { return $null }
}

# The mod keeps the previous settings file beside the current one. A file that is there but holds nothing (a power
# cut) gets those back, before anything here decides that the player has no settings. A deleted file stays deleted.
function Repair-WuWaSettingsFiles {
    param([string]$Profile)
    foreach ($name in @('config.txt','cameras.txt')) {
        $path = Join-Path $Profile $name
        $kept = $path + '.bak'
        if ((Test-Path -LiteralPath $path -PathType Leaf) -and -not (Test-WuWaConfigHasSettings $path) -and (Test-WuWaConfigHasSettings $kept)) {
            Copy-Item -LiteralPath $kept -Destination $path -Force
        }
    }
}

function Get-WuWaPreviousBuildId {
    param($Context, $Catalog, $State, [string]$Runtime, [string]$Id)
    if (-not $Runtime) { return '' }
    # The same version once more ("Repair mod files" installs it in a new folder), and the injector still points at the copy
    # this launcher applied: its settings, whatever has happened to that copy's backend since. A damaged one is the reason
    # for the repair.
    if ($Id -and $State.selected -eq $Id -and (Get-WuWaProperty $State 'selectedRuntime') -eq $Runtime) { return $Id }
    $samePath = @($Catalog | Where-Object { [IO.Path]::GetFullPath((Join-Path $Context.Root $_.runtime)) -eq $Runtime })
    if ($samePath.Count) {
        if (@($samePath | Where-Object id -eq $State.selected).Count) { return $State.selected }
        return $samePath[0].id
    }
    # Portable packages share user state but have different absolute runtime
    # paths. A matching ID alone is insufficient: verify the old backend too.
    $selected = @($Catalog | Where-Object id -eq $State.selected)
    if ($selected.Count -eq 0) {
        # A one-build package can name an exact compatible predecessor without
        # bundling its runtime. Never inherit settings by a build name alone.
        $compatible = @($Catalog | ForEach-Object {
            if ($_.PSObject.Properties['settingsFrom']) { $_.settingsFrom }
        } | Where-Object { $_.id -eq $State.selected -and $_.sha256 -match '^[a-fA-F0-9]{64}$' })
        if ($compatible.Count -eq 1) { $selected = $compatible }
    }
    if ($selected.Count -ne 1) {
        if (Get-WuWaInstalledPredecessor $State $Runtime) { return $State.selected }
        return ''
    }
    # Not Join-Path: Windows PowerShell stops there when the drive is unplugged.
    $hash = Get-WuWaReadableHash ([IO.Path]::Combine($Runtime, 'UEVRBackend.dll'))
    if ($hash) {
        if ($hash -eq $selected[0].sha256) { return $State.selected }
        return ''
    }
    # A folder move can remove the old path. Only reuse a previously recorded
    # selection of this exact path/hash; legacy unknown selections stay separate.
    if ($State.PSObject.Properties['selectedRuntime'] -and $State.PSObject.Properties['selectedBackendSha256'] -and
        $State.selectedRuntime -eq $Runtime -and $State.selectedBackendSha256 -eq $selected[0].sha256) {
        return $State.selected
    }
    return ''
}

function Copy-WuWaManagedProfile {
    param([string]$Source, [string]$Destination)
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    foreach ($name in $script:WuWaManaged) {
        $path = Join-Path $Source $name
        if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination (Join-Path $Destination $name) -Recurse -Force }
    }
}

function Get-WuWaProfileHashes {
    param([string]$Path)
    $base = [IO.Path]::GetFullPath($Path).TrimEnd('\') + '\'
    $result = @{}
    foreach ($name in $script:WuWaManaged) {
        $item = Join-Path $base $name
        if (-not (Test-Path -LiteralPath $item)) { continue }
        $files = @(Get-Item -LiteralPath $item)
        if ($files[0].PSIsContainer) { $files = @(Get-ChildItem -LiteralPath $item -File -Recurse) }
        foreach ($file in $files) { $result[$file.FullName.Substring($base.Length)] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash }
    }
    return $result
}

function Assert-WuWaSameProfile {
    param([string]$First, [string]$Second)
    $a = Get-WuWaProfileHashes $First
    $b = Get-WuWaProfileHashes $Second
    if ($a.Count -ne $b.Count) { throw 'Profile file count differs after copying.' }
    foreach ($key in $a.Keys) { if (-not $b.ContainsKey($key) -or $a[$key] -ne $b[$key]) { throw "Profile verification failed: $key" } }
}

function Get-WuWaSnapshotHashes {
    param([string]$Profile)
    $hashes = Get-WuWaProfileHashes $Profile
    $injector = Join-Path $Profile 'injector_config.txt'
    if (Test-Path -LiteralPath $injector -PathType Leaf) {
        $hashes['injector_config.txt'] = (Get-FileHash -LiteralPath $injector -Algorithm SHA256).Hash
    }
    return $hashes
}

function Save-WuWaSnapshotManifest {
    param([string]$Snapshot)
    $hashes = Get-WuWaSnapshotHashes (Join-Path $Snapshot 'profile')
    [ordered]@{schema=1;files=$hashes} | ConvertTo-Json -Depth 4 |
        Set-Content -LiteralPath (Join-Path $Snapshot 'profile-manifest.json') -Encoding UTF8
}

function Assert-WuWaSnapshot {
    param([string]$Snapshot)
    $manifestPath = Join-Path $Snapshot 'profile-manifest.json'
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw 'This backup has no recorded file inventory. Automatic restore cannot verify older or incomplete backups; your active settings were not changed. Keep the backup for manual recovery.'
    }
    $manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if (-not $manifest.PSObject.Properties['schema'] -or $manifest.schema -ne 1 -or
        -not $manifest.PSObject.Properties['files'] -or $manifest.files -isnot [pscustomobject]) {
        throw 'The backup file inventory is invalid. Your active settings were not changed.'
    }
    $profile = Join-Path $Snapshot 'profile'
    if (-not (Test-Path -LiteralPath $profile -PathType Container)) { throw 'The backup profile folder is missing. Your active settings were not changed.' }
    if ((Get-Item -LiteralPath $profile).Attributes -band [IO.FileAttributes]::ReparsePoint -or
        @(Get-ChildItem -LiteralPath $profile -Recurse -Force | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count) {
        throw 'The backup contains linked files or folders. Your active settings were not changed.'
    }
    $actual = Get-WuWaSnapshotHashes $profile
    $expected = @($manifest.files.PSObject.Properties)
    if ($expected.Count -ne $actual.Count) { throw 'The backup is incomplete or has extra files. Your active settings were not changed.' }
    foreach ($entry in $expected) {
        if (-not $actual.ContainsKey($entry.Name) -or $entry.Value -notmatch '^[a-fA-F0-9]{64}$' -or $actual[$entry.Name] -ne $entry.Value) {
            throw ('The backup is missing or changed: ' + $entry.Name + '. Your active settings were not changed.')
        }
    }
}

# ---- Changing the files in the active profile ----
# Until 28 Dec 2026 the old files were deleted first and the new ones copied in after that. A file that another program
# held stopped it in between, the rescue stopped at the same file, and the next try took the emptied profile for the
# player's settings. Now:
#  - the new files are prepared and checked in <profile>\.wuwa-switch\new, on the same drive;
#  - the old ones are renamed to .wuwa-switch\old. A rename takes the whole item or nothing, and a held file fails here,
#    before anything is gone; what was already renamed goes back;
#  - state.json is the decision: if it names this switch's backup, the switch counts; if not, it is taken back, now or at
#    the next start after a power cut (Resume-WuWaProfileSwitch);
#  - only then are the old files deleted.
$script:WuWaSwitchFolder = '.wuwa-switch'
# The mod's spare copies belong to the settings being replaced; left behind, they could bring those back later.
$script:WuWaSwitched = @($script:WuWaManaged) + @('injector_config.txt','config.txt.bak','config.txt.new','cameras.txt.bak','cameras.txt.new')

function Get-WuWaProperty {
    param($Object, [string]$Name)
    if ($null -ne $Object -and $Object.PSObject.Properties[$Name]) { return $Object.$Name }
    return $null
}

# On the disk before it returns: after a power cut a file must not be there with nothing in it.
function Write-WuWaTextThrough {
    param([string]$Path, [string]$Text)
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($Text)
    $file = [IO.FileStream]::new($Path, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $file.Write($bytes, 0, $bytes.Length); $file.Flush($true) } finally { $file.Dispose() }
}

function Sync-WuWaFiles {
    param([string]$Folder)
    foreach ($item in @(Get-ChildItem -LiteralPath $Folder -File -Recurse -Force)) {
        try {
            $file = [IO.FileStream]::new($item.FullName, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::ReadWrite)
            try { $file.Flush($true) } finally { $file.Dispose() }
        } catch { } # read-only: Windows writes it out by itself, only later
    }
}

function Move-WuWaItem {
    param([string]$From, [string]$To)
    for ($try = 1; ; $try++) {
        try {
            if ([IO.Directory]::Exists($From)) { [IO.Directory]::Move($From, $To) } else { [IO.File]::Move($From, $To) }
            return
        } catch {
            # A virus scanner may look at a file for a moment.
            if ($try -ge 10) { throw }
            Start-Sleep -Milliseconds 100
        }
    }
}

function Assert-WuWaProfileFolder {
    param([string]$Profile)
    $root = [IO.Path]::GetFullPath($Profile).TrimEnd('\')
    if (-not (Test-Path -LiteralPath $root -PathType Container)) { throw 'Active profile directory does not exist.' }
    if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Refusing a linked active profile directory.' }
    foreach ($name in $script:WuWaSwitched) {
        $target = [IO.Path]::GetFullPath((Join-Path $root $name))
        # Resolve and bound every change to an exact managed child.
        if ([IO.Path]::GetDirectoryName($target) -ne $root) { throw 'Invalid managed profile path.' }
        if (Test-Path -LiteralPath $target) {
            $item = Get-Item -LiteralPath $target -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Refusing a linked profile component: $name" }
            if ($item.PSIsContainer) {
                if (@(Get-ChildItem -LiteralPath $target -Recurse -Force | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count) { throw "Refusing links inside $name" }
            }
        }
    }
    return $root
}

# Puts a checked copy of $Source in the profile's staging folder and returns that folder. Nothing active changes.
function New-WuWaStagedProfile {
    # A verified snapshot may legitimately have no config, even if its folder existed.
    param([string]$Source, [string]$Profile, [switch]$AllowEmpty)
    if (-not $AllowEmpty -and -not (Test-Path -LiteralPath (Join-Path $Source 'config.txt') -PathType Leaf)) { throw 'Saved profile has no config.txt.' }
    $root = Assert-WuWaProfileFolder $Profile
    $stage = Join-Path $root $script:WuWaSwitchFolder
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    $folder = New-Item -ItemType Directory -Path $stage
    $folder.Attributes = $folder.Attributes -bor [IO.FileAttributes]::Hidden
    $new = Join-Path $stage 'new'
    New-Item -ItemType Directory -Path (Join-Path $stage 'old') | Out-Null
    Copy-WuWaManagedProfile $Source $new
    Assert-WuWaSameProfile $Source $new
    return $new
}

function Switch-WuWaProfile {
    param([string]$Profile, [string]$Backup)
    $root = Assert-WuWaProfileFolder $Profile
    $stage = Join-Path $root $script:WuWaSwitchFolder
    $new = Join-Path $stage 'new'
    Sync-WuWaFiles $new
    $there = @($script:WuWaSwitched | Where-Object { Test-Path -LiteralPath (Join-Path $root $_) })
    Write-WuWaTextThrough (Join-Path $stage 'switch.json') ([ordered]@{ schema=1; backup=$Backup; there=$there } | ConvertTo-Json)
    foreach ($name in $there) {
        try { Move-WuWaItem (Join-Path $root $name) (Join-Path $stage ('old\' + $name)) }
        catch { throw ('Another program is using "' + $name + '" in the UEVR profile: an editor, a command window or a virus scan. Close it and try again. Your settings were not changed. (' + $_.Exception.GetBaseException().Message + ')') }
    }
    foreach ($name in $script:WuWaSwitched) {
        $item = Join-Path $new $name
        if (Test-Path -LiteralPath $item) { Move-WuWaItem $item (Join-Path $root $name) }
    }
}

# The switch counts: the old files can go. If one of them is held now, the next switch clears it away.
function Complete-WuWaProfileSwitch {
    param([string]$Profile)
    $stage = Join-Path $Profile $script:WuWaSwitchFolder
    try {
        # First the record: without it the rest is only rubbish, never something to put back.
        $record = Join-Path $stage 'switch.json'
        if (Test-Path -LiteralPath $record) { Remove-Item -LiteralPath $record -Force -ErrorAction Stop }
        if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction Stop }
    } catch { }
}

# Every old file back in its place, from wherever the switch stopped. Can itself be cut off and run again.
function Undo-WuWaProfileSwitch {
    param([string]$Profile)
    $stage = Join-Path $Profile $script:WuWaSwitchFolder
    $recordPath = Join-Path $stage 'switch.json'
    if (Test-Path -LiteralPath $recordPath) {
        # An empty list is an answer too: nothing was there, so all of it goes (a first install). A function would return it
        # as nothing at all.
        $there = @()
        $known = $false
        try {
            $record = Get-Content -LiteralPath $recordPath -Raw -Encoding UTF8 | ConvertFrom-Json
            $known = [bool]$record.PSObject.Properties['there']
            if ($known) { $there = @($record.there) }
        } catch { $known = $false }
        $started = (Get-Item -LiteralPath $recordPath).LastWriteTimeUtc.AddSeconds(2)
        foreach ($name in $script:WuWaSwitched) {
            $target = Join-Path $Profile $name
            $kept = Join-Path $stage ('old\' + $name)
            $now = Test-Path -LiteralPath $target
            if (Test-Path -LiteralPath $kept) {
                # Played since, without the launcher: those settings are the newest. The older ones are in the backup.
                if ($now -and $name -in @('config.txt','cameras.txt') -and (Get-Item -LiteralPath $target).LastWriteTimeUtc -gt $started -and
                    (Test-WuWaConfigHasSettings $target)) { continue }
                if ($now) { Remove-Item -LiteralPath $target -Recurse -Force }
                Move-WuWaItem $kept $target
            } elseif ($now -and $known -and $name -notin $there -and (Get-Item -LiteralPath $target -Force).LastWriteTimeUtc -le $started) {
                Remove-Item -LiteralPath $target -Recurse -Force # the switch brought it; anything newer the mod or the player made
            }
        }
    }
    Complete-WuWaProfileSwitch $Profile
}

# A switch that a power cut, a shutdown or a closed launcher stopped half way.
function Resume-WuWaProfileSwitch {
    param($Context, $State)
    $stage = Join-Path $Context.Profile $script:WuWaSwitchFolder
    if (-not (Test-Path -LiteralPath $stage -PathType Container)) { return }
    $backup = Get-WuWaInterruptedBackup $Context
    if ($backup -and (Get-WuWaProperty $State 'lastBackup') -eq $backup) { Complete-WuWaProfileSwitch $Context.Profile }
    else { Undo-WuWaProfileSwitch $Context.Profile }
}

function Get-WuWaInterruptedBackup {
    param($Context)
    try {
        $record = Join-Path $Context.Profile ($script:WuWaSwitchFolder + '\switch.json')
        if (-not (Test-Path -LiteralPath $record -PathType Leaf)) { return '' }
        return [string](Get-WuWaProperty (Get-Content -LiteralPath $record -Raw -Encoding UTF8 | ConvertFrom-Json) 'backup')
    } catch { return '' }
}

# ---- state.json: which version is in use, and where every version's settings are kept ----

function Read-WuWaStateFile {
    param([string]$Path)
    try {
        if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
        $state = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($state -is [pscustomobject] -and $state.PSObject.Properties['selected'] -and (Get-WuWaProperty $state 'savedProfiles') -is [pscustomobject]) { return $state }
    } catch { }
    return $null
}

# Damaged or gone (a power cut, a disk error): its spare copy, and before launchers kept one, what the newest switch
# wrote down. With a fresh state instead, "Restore pre-mod settings" would give back the mod's own.
function Get-WuWaBuildState {
    param($Context)
    foreach ($path in @($Context.State, ($Context.State + '.bak'))) {
        $state = Read-WuWaStateFile $path
        if ($state) { return $state }
    }
    $state = Get-WuWaStateFromBackups $Context
    if ($state) { return $state }
    [pscustomobject]@{ selected = ''; savedProfiles = [pscustomobject]@{}; lastBackup = ''; changedAt = '' }
}

function Get-WuWaStateFromBackups {
    param($Context)
    if (-not (Test-Path -LiteralPath $Context.Backups -PathType Container)) { return $null }
    $runtime = try { Get-WuWaSelectedRuntime $Context } catch { '' }
    foreach ($folder in @(Get-ChildItem -LiteralPath $Context.Backups -Directory | Sort-Object Name -Descending)) {
        $state = Read-WuWaStateFile (Join-Path $folder.FullName 'state-before.json')
        if (-not $state) { continue }
        $switch = try { Get-Content -LiteralPath (Join-Path $folder.FullName 'transaction.json') -Raw -Encoding UTF8 | ConvertFrom-Json } catch { $null }
        if (-not $switch -or (Get-WuWaInterruptedBackup $Context) -eq $folder.FullName) { return $state }
        $from = Get-WuWaStepFrom $switch $state
        $restore = (Get-WuWaProperty $switch 'action') -eq 'restore-original'
        $previous = [string]$(if ($restore) { Get-WuWaProperty $state 'selectedRuntime' } else { Get-WuWaProperty $switch 'previousRuntime' })
        $hash = [string](Get-WuWaProperty $switch 'targetHash')
        $applied = $hash -and $runtime -and (Get-WuWaReadableHash ([IO.Path]::Combine($runtime, 'UEVRBackend.dll'))) -eq $hash
        if ($runtime -eq $previous -and -not $applied) { return $state } # that switch was taken back
        if ($from) { Set-WuWaSavedProfile $state $from (Join-Path $folder.FullName 'profile') }
        $started = [string](Get-WuWaProperty $switch 'startedAt')
        $values = if ($restore) { @{ selected=''; selectedRuntime=''; selectedBackendSha256=''; restoredOriginalAt=$started } }
            else { @{ selected=[string](Get-WuWaProperty $switch 'to'); selectedRuntime=$runtime; selectedBackendSha256=$hash; restoredOriginalAt='' } }
        if (-not $restore -and -not $state.selected -and -not (Get-WuWaProperty $state 'originalBackup')) { $values.originalBackup = $folder.FullName }
        $values.lastBackup = $folder.FullName; $values.changedAt = $started
        foreach ($name in $values.Keys) { $state | Add-Member -NotePropertyName $name -NotePropertyValue $values[$name] -Force }
        if (-not $restore) { $state.PSObject.Properties.Remove('selectedGraphicsPolicy') } # not written down there
        return $state
    }
    return $null
}

function Save-WuWaBuildState {
    param($Context, $State)
    New-Item -ItemType Directory -Path (Split-Path -Parent $Context.State) -Force | Out-Null
    $text = $State | ConvertTo-Json -Depth 12
    $temp = $Context.State + '.tmp'
    Write-WuWaTextThrough $temp $text
    # Windows PowerShell deletes the old file before it renames the new one. Cut off there, the spare copy still says
    # what was before, so an unfinished switch is taken back.
    Move-Item -LiteralPath $temp -Destination $Context.State -Force
    try { Write-WuWaTextThrough ($Context.State + '.bak') $text } catch { }
}

# Never swaps a version's settings for a copy without any.
function Set-WuWaSavedProfile {
    param($State, [string]$Id, [string]$Path)
    $kept = $State.savedProfiles.PSObject.Properties[$Id]
    if ($kept -and (Test-WuWaConfigHasSettings (Join-Path $kept.Value 'config.txt')) -and -not (Test-WuWaConfigHasSettings (Join-Path $Path 'config.txt'))) { return }
    $State.savedProfiles | Add-Member -NotePropertyName $Id -NotePropertyValue $Path -Force
}

function Test-WuWaTimingDefaultNeeded {
    param([string]$Profile)
    $path = Join-Path $Profile 'cvars_data.txt'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $true }
    return -not (@(Get-Content -LiteralPath $path -Encoding UTF8) -match '^\s*Engine_r\.OneFrameThreadLag\s*=')
}

function Test-WuWaFileHasText {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    return [bool]([IO.File]::ReadAllText($Path).Trim([char]0, [char]9, [char]10, [char]13, [char]32))
}

function Test-WuWaConfigHasSettings {
    param([string]$Path)
    # UEVR keeps key=value lines. A missing or blank config.txt is a player resetting the mod
    # (Lelouche, 2 Nov): UEVR would start on its own defaults instead of the supplied ones.
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    return @(@(Get-Content -LiteralPath $Path -Encoding UTF8) -match '^\s*[^#;\s][^=]*=').Count -gt 0
}

function Initialize-WuWaTimingDefault {
    param([string]$Profile)
    # A supplied default, not a per-launch override of an explicit user choice.
    # Called only inside the backed-up profile transaction, with the game closed.
    if (-not (Test-WuWaTimingDefaultNeeded $Profile)) { return }
    $path = Join-Path $Profile 'cvars_data.txt'
    $lines = @()
    if (Test-Path -LiteralPath $path -PathType Leaf) { $lines = @(Get-Content -LiteralPath $path -Encoding UTF8) }
    $lines += 'Engine_r.OneFrameThreadLag=0'
    [IO.File]::WriteAllLines($path, [string[]]$lines, [Text.UTF8Encoding]::new($false))
}

function New-WuWaCompatibleProfile {
    param([string]$Before, [string]$Supplied, [string]$Destination, [switch]$DiscardGraphicsPolicyReceipt)
    # Keep camera, graphics, CVars and personal extra files. Only the release's
    # named scripts/plugins and its defaults marker are updated. The original
    # verified snapshot remains immutable for rollback.
    Copy-WuWaManagedProfile $Before $Destination
    if ($DiscardGraphicsPolicyReceipt) {
        # An older package helper cannot remove a receipt it does not know.
        # Its rollback may leave that receipt beside restored legacy graphics.
        # Discard only this staged copy, never the immutable before-snapshot.
        $receipt = Join-Path $Destination 'wuwa-graphics-policy.json'
        if (Test-Path -LiteralPath $receipt) {
            if (Test-Path -LiteralPath $receipt -PathType Container) { throw 'Unexpected graphics policy receipt directory in the staged profile.' }
            Remove-Item -LiteralPath $receipt -Force
        }
    }
    foreach ($name in @('scripts','plugins','wuwa-profile-defaults.txt')) {
        $source = Join-Path $Supplied $name
        if (-not (Test-Path -LiteralPath $source)) { continue }
        $target = Join-Path $Destination $name
        if (Test-Path -LiteralPath $source -PathType Container) {
            New-Item -ItemType Directory -Path $target -Force | Out-Null
            foreach ($child in @(Get-ChildItem -LiteralPath $source -Force)) {
                Copy-Item -LiteralPath $child.FullName -Destination $target -Recurse -Force
            }
        } else { Copy-Item -LiteralPath $source -Destination $target -Force }
    }
    # No settings to carry over (deleted or empty): the supplied ones, never an empty file.
    if (-not (Test-WuWaConfigHasSettings (Join-Path $Destination 'config.txt'))) {
        Copy-Item -LiteralPath (Join-Path $Supplied 'config.txt') -Destination (Join-Path $Destination 'config.txt') -Force
    }
    return $Destination
}

# The player goes on with the settings in use, but an older version wrote those: it has no line for a setting that came
# later, and such a setting would go back to its default without a word (moved shortcuts did, found 29 Dec 2026). Those
# lines come from the set that was not chosen; a line that is there stays as it is.
function Add-WuWaLaterSettings {
    param([string]$Config, [string]$From)
    if (-not (Test-Path -LiteralPath $Config -PathType Leaf) -or -not (Test-Path -LiteralPath $From -PathType Leaf)) { return }
    $bytes = [Text.Encoding]::GetEncoding(28591) # one character per byte, there and back
    $text = $bytes.GetString([IO.File]::ReadAllBytes($Config))
    $key = [regex]'(?m)^(?:\u00EF\u00BB\u00BF)?((?:VR_)?WuWa\w+)=[^\r\n]*'
    $known = @{}
    foreach ($line in $key.Matches($text)) { $known[$line.Groups[1].Value] = $true }
    $later = [ordered]@{}
    foreach ($line in $key.Matches($bytes.GetString([IO.File]::ReadAllBytes($From)))) {
        $name = $line.Groups[1].Value
        if (-not $known.ContainsKey($name)) { $later[$name] = $line.Value -replace '^\u00EF\u00BB\u00BF', '' }
    }
    if ($later.Count -eq 0) { return }
    if ($text -and -not $text.EndsWith("`n")) { $text += "`r`n" }
    [IO.File]::WriteAllBytes($Config, $bytes.GetBytes($text + (@($later.Values) -join "`r`n") + "`r`n"))
}

# ---- Which settings a version starts with ----
# Settings are kept per version. A new version takes the ones in use, and a version used before gets its own back. After
# going back a version there are two sets worth having: the ones in use, and the ones of the version that was left, which
# the player may have tuned for weeks. state.leftSettings remembers the second until the player has chosen, and the app
# asks (Get-WuWaSettingsChoice). Not asked, for example by an older app: a version used before gets its own back, a new
# one takes the settings that were changed last, and the others stay on offer.

function Get-WuWaSettingValues {
    param([string]$Profile)
    $values = @{}
    foreach ($name in @('config.txt','cameras.txt')) {
        $path = Join-Path $Profile $name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { continue }
        foreach ($line in @(Get-Content -LiteralPath $path -Encoding UTF8)) {
            $at = $line.IndexOf('=')
            if ($at -le 0) { continue }
            $key = $line.Substring(0, $at).Trim()
            # The mod counts these itself; they are nobody's choice.
            if ($key -match '^(FrameworkConfig_MenuOpen|WuWaSetup_Version|WuWaControls_\w*(TipsShown|HintShown|HintsShown))$') { continue }
            $value = $line.Substring($at + 1).Trim()
            $number = 0.0
            if ([double]::TryParse($value, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$number)) { $value = [Math]::Round($number, 4).ToString([Globalization.CultureInfo]::InvariantCulture) }
            $values[$name + '|' + $key] = $value
        }
    }
    return $values
}

function Test-WuWaSameSettings {
    param([string]$First, [string]$Second)
    if (-not $First -or -not $Second) { return $false }
    $a = Get-WuWaSettingValues $First
    $b = Get-WuWaSettingValues $Second
    if ($a.Count -ne $b.Count) { return $false }
    foreach ($key in $a.Keys) { if (-not $b.ContainsKey($key) -or $a[$key] -cne $b[$key]) { return $false } }
    return $true
}

function Get-WuWaSettingsTime {
    param([string]$Profile)
    $times = @(@('config.txt','cameras.txt') | ForEach-Object { Join-Path $Profile $_ } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        ForEach-Object { (Get-Item -LiteralPath $_).LastWriteTime } | Sort-Object -Descending)
    if ($times.Count) { return $times[0].ToString('o') }
    return ''
}

function Get-WuWaGraphicsPolicyOf {
    param($Catalog, $Build, $Installed, [string]$Id)
    $known = @($Catalog | Where-Object id -eq $Id)
    # For a one-build portable package, settingsFrom supplies that predecessor metadata.
    if ($known.Count -ne 1 -and $Build.PSObject.Properties['settingsFrom']) { $known = @($Build.settingsFrom | Where-Object id -eq $Id) }
    if ($known.Count -ne 1 -and $Installed -and $Installed.id -eq $Id) { $known = @($Installed) }
    if ($known.Count -eq 1) { return [string](Get-WuWaProperty $known[0] 'graphicsPolicy') }
    return ''
}

# Was leftSettings written, or passed on, at the newest step? An older launcher does not know it and leaves the one from
# before its own step in the file (28 Dec 2026: back to 4.0.0, then an update, and the newest settings were not offered).
function Test-WuWaLeftSettingsCurrent {
    param($State)
    $at = [string](Get-WuWaProperty $State 'leftSettingsAt')
    return [bool]($State.PSObject.Properties['leftSettings'] -and $at -and $at -eq [string](Get-WuWaProperty $State 'lastBackup'))
}

# Which version a recorded step left. A package older than that version does not know its name and writes an empty 'from'
# (28 Dec 2026: 1.2.8, 4.0.0, back with 1.2.8's own script, forward again: the settings of 4.0.0 were only in a backup).
# The state from before the step has the name. It counts for the folder that was in use, also when a file in it was changed
# or damaged since: the player is asked which settings to use, and an offer too many costs less than settings never seen again.
function Get-WuWaStepFrom {
    param($Switch, $Was)
    $from = [string](Get-WuWaProperty $Switch 'from')
    $runtime = [string](Get-WuWaProperty $Switch 'previousRuntime')
    if (-not $from -and $runtime -and $Was) {
        if ($runtime -eq [string](Get-WuWaProperty $Was 'selectedRuntime')) { $from = [string](Get-WuWaProperty $Was 'selected') }
    }
    return $from
}

# Were these settings left as they were since going back to the version in use? It started with its own ones, or, the
# first time by a script that handed nothing over, with the ones its package supplies.
function Test-WuWaUntouchedSince {
    param($State, $Left, [string]$Profile)
    if ($Left.returnedProfile) { return (Test-WuWaSameSettings $Profile $Left.returnedProfile) }
    try {
        $app = [IO.Path]::GetDirectoryName([IO.Path]::GetDirectoryName([string]$State.selectedRuntime))
        $entry = @(([IO.File]::ReadAllText([IO.Path]::Combine($app, 'dev\wuwa-builds.json')) | ConvertFrom-Json).builds | Where-Object { $_.id -eq $State.selected })
        $supplied = Get-WuWaSettingValues ([IO.Path]::Combine($app, $entry[0].seed))
        $now = Get-WuWaSettingValues $Profile
        foreach ($key in $supplied.Keys) { if ($now.ContainsKey($key) -and $now[$key] -cne $supplied[$key]) { return $false } }
    } catch { } # that package is gone: the ones from before going back are on offer first
    return $true
}

# Nothing was changed since going back to the version these settings belong to: then the ones left before that are the
# newest, and going back once more, or an uninstall, does not end their offer (28 Dec 2026).
function Get-WuWaEarlierLeftSettings {
    param($Context, $State, [string]$Id, [string]$Profile, [int]$Depth = 0)
    if (-not $Id -or $Depth -ge 20) { return $null }
    $earlier = Get-WuWaLeftSettings $Context $State $Id $Depth
    if (-not $earlier -or (Get-WuWaProperty $earlier 'inUseIsNewer') -or -not (Test-WuWaConfigHasSettings (Join-Path $earlier.profile 'config.txt'))) { return $null }
    if (-not (Test-WuWaUntouchedSince $State $earlier $Profile)) { return $null }
    return $earlier
}

# The settings of the version that was left when the player went back to $OldId.
function Get-WuWaLeftSettings {
    param($Context, $State, [string]$OldId, [int]$Depth = 0)
    if (Test-WuWaLeftSettingsCurrent $State) {
        $left = $State.leftSettings
        if ($left -and (Get-WuWaProperty $left 'returnedTo') -eq $OldId) { return $left }
        return $null
    }
    # An older launcher made the newest step and did not write it down; the backup of that step tells.
    $folder = [string](Get-WuWaProperty $State 'lastBackup')
    for ($steps = 0; $folder -and $steps -lt 20; $steps++) {
        try {
            $switch = Get-Content -LiteralPath (Join-Path $folder 'transaction.json') -Raw -Encoding UTF8 -ErrorAction Stop | ConvertFrom-Json
            $was = Read-WuWaStateFile (Join-Path $folder 'state-before.json')
        } catch { return $null }
        # An uninstall in between: what was in use before it is what the player left.
        $uninstalled = (Get-WuWaProperty $switch 'action') -eq 'restore-original'
        if (-not $was -or (-not $uninstalled -and (Get-WuWaProperty $switch 'to') -ne $OldId)) { return $null }
        $from = Get-WuWaStepFrom $switch $was
        if ($from -and $from -ne $OldId) {
            $own = $was.savedProfiles.PSObject.Properties[$OldId]
            # Handed over: an ordinary update. With an empty 'from', or after an uninstall, nothing was: that version
            # started with its supplied settings.
            if (-not $own -and -not $uninstalled -and (Get-WuWaProperty $switch 'from')) { return $null }
            $left = [pscustomobject]@{ build=$from; profile=(Join-Path $folder 'profile'); graphicsPolicy=[string](Get-WuWaProperty $was 'selectedGraphicsPolicy') }
            $earlier = Get-WuWaEarlierLeftSettings $Context $was $from $left.profile ($Depth + 1)
            # Only a look at the other version and back: the ones left first are the ones in use again, and nothing is newer.
            if ($earlier -and $earlier.build -eq $OldId) { return $null }
            if ($earlier) { $left = $earlier }
            return [pscustomobject]@{ build=$left.build; profile=$left.profile; graphicsPolicy=[string](Get-WuWaProperty $left 'graphicsPolicy'); returnedTo=$OldId; returnedProfile=$(if ($own) { $own.Value } else { '' }); inUseIsNewer=$false }
        }
        $folder = [string](Get-WuWaProperty $was 'lastBackup')
    }
    return $null
}

# Uninstalled, or put back to before the mod: that step kept the mod's settings.
function Get-WuWaUninstalledSettings {
    param($Context, $State, $Catalog, $Build)
    if ($State.selected -or -not (Get-WuWaProperty $State 'restoredOriginalAt') -or -not (Get-WuWaProperty $State 'lastBackup')) { return $null }
    try {
        $folder = [string]$State.lastBackup
        for ($steps = 0; $folder -and $steps -lt 20; $steps++) {
            $switch = Get-Content -LiteralPath (Join-Path $folder 'transaction.json') -Raw -Encoding UTF8 -ErrorAction Stop | ConvertFrom-Json
            if ((Get-WuWaProperty $switch 'action') -ne 'restore-original') { return $null }
            $was = Read-WuWaStateFile (Join-Path $folder 'state-before.json')
            if ($switch.from) { break }
            # Pressed twice: the first time tells.
            $folder = if ($was) { [string](Get-WuWaProperty $was 'lastBackup') } else { '' }
        }
        if (-not $folder -or -not $switch.from) { return $null }
        $left = [pscustomobject]@{ build=[string]$switch.from; profile=(Join-Path $folder 'profile'); graphicsPolicy=[string](Get-WuWaProperty $State 'selectedGraphicsPolicy') }
        if ($was) {
            $earlier = Get-WuWaEarlierLeftSettings $Context $was $left.build $left.profile
            if ($earlier) { $left = $earlier }
        }
        if (-not (Test-WuWaConfigHasSettings (Join-Path $left.profile 'config.txt'))) { return $null }
        $policy = [string](Get-WuWaProperty $left 'graphicsPolicy')
        if (-not $policy) { $policy = Get-WuWaGraphicsPolicyOf $Catalog $Build $null $left.build }
        return [pscustomobject]@{ kind='uninstalled'; build=$left.build; profile=$left.profile; graphicsPolicy=$policy }
    } catch { return $null }
}

# current: what the version in use hands over. other: the second set, if there is one. use: which one wins unasked.
function Get-WuWaSettingsSources {
    param($Context, $State, $Catalog, $Build, [string]$OldId, $Installed, [string]$Active)
    $result = [pscustomobject]@{ current=$null; other=$null; use='supplied' }
    if ($OldId -and $OldId -ne $Build.id -and ($Installed -or ($Build.PSObject.Properties['settingsFrom'] -and @($Build.settingsFrom | Where-Object id -eq $OldId).Count -eq 1)) -and
        ((Test-Path -LiteralPath (Join-Path $Active 'config.txt') -PathType Leaf) -or (Test-Path -LiteralPath (Join-Path $Active 'cameras.txt') -PathType Leaf))) {
        $result.current = [pscustomobject]@{ build=$OldId; profile=$Active; graphicsPolicy=(Get-WuWaGraphicsPolicyOf $Catalog $Build $Installed $OldId) }
        $result.use = 'current'
    }
    # Forward again to the version that was left, and the older one did not write its settings down: not the copy from an
    # earlier visit, if there is one.
    $left = if ($OldId) { Get-WuWaLeftSettings $Context $State $OldId }
    if ($left -and $left.build -eq $Build.id -and (Test-WuWaConfigHasSettings (Join-Path $left.profile 'config.txt'))) {
        $result.other = [pscustomobject]@{ kind='own'; build=$Build.id; profile=$left.profile; graphicsPolicy='' }
        $result.use = 'saved'
        return $result
    }
    $saved = $State.savedProfiles.PSObject.Properties[$Build.id]
    # A snapshot taken while config.txt was missing is not saved settings to return to.
    if ($saved -and (Test-WuWaFileHasText (Join-Path $saved.Value 'config.txt'))) {
        $result.other = [pscustomobject]@{ kind='own'; build=$Build.id; profile=$saved.Value; graphicsPolicy='' }
        $result.use = 'saved'
        return $result
    }
    if ($OldId) {
        if ($left -and (Test-WuWaConfigHasSettings (Join-Path $left.profile 'config.txt'))) {
            $result.other = [pscustomobject]@{ kind='left'; build=$left.build; profile=$left.profile; graphicsPolicy=[string](Get-WuWaProperty $left 'graphicsPolicy') }
            # Changed since going back, or at a step before: the settings in use are the newest.
            if (-not $result.current -or (-not (Get-WuWaProperty $left 'inUseIsNewer') -and (Test-WuWaUntouchedSince $State $left $Active))) { $result.use = 'saved' }
        }
        return $result
    }
    # Uninstalled, and now a version that has no settings of its own.
    $uninstalled = Get-WuWaUninstalledSettings $Context $State $Catalog $Build
    if ($uninstalled) {
        $result.other = $uninstalled
        $result.use = 'saved'
    }
    return $result
}

# For the app, before it applies a version: the settings the player can choose from, the suggested one first. Fewer
# than two: nothing to ask.
function Get-WuWaSettingsChoice {
    param($Context, [string]$Id)
    $none = [pscustomobject]@{ kind=''; options=@() }
    $catalog = @(Get-WuWaBuildCatalog $Context)
    $build = @($catalog | Where-Object id -eq $Id)
    if ($build.Count -ne 1) { throw 'Unknown or duplicate build ID.' }
    $build = $build[0]
    $state = Get-WuWaBuildState $Context
    if (Test-Path -LiteralPath (Join-Path $Context.Profile $script:WuWaSwitchFolder)) {
        $lock = Enter-WuWaSwitchLock
        try { Assert-WuWaProfileIdle; Resume-WuWaProfileSwitch $Context $state } finally { Exit-WuWaSwitchLock $lock }
    }
    $runtime = Get-WuWaSelectedRuntime $Context
    $oldId = Get-WuWaPreviousBuildId $Context $catalog $state $runtime $Id
    if ($oldId -eq $Id) { return $none }
    $sources = Get-WuWaSettingsSources $Context $state $catalog $build $oldId (Get-WuWaInstalledPredecessor $state $runtime) $Context.Profile
    if (-not $sources.other) { return $none }
    if ($sources.other.kind -eq 'own') {
        # Forward again to the version that was left, with nothing changed in the older one: no question. Unless that step
        # already said that the ones in use are the newest: then this would replace them without a word.
        $returned = Get-WuWaLeftSettings $Context $state $oldId
        if ($returned -and $returned.build -eq $Id -and -not (Get-WuWaProperty $returned 'inUseIsNewer') -and (Test-WuWaSameSettings $Context.Profile $returned.returnedProfile)) { return $none }
    }
    $names = Get-WuWaProperty $state 'buildNames'
    $describe = { param($Key, $From) [pscustomobject]@{ key=$Key; build=$From.build; name=[string](Get-WuWaProperty $names $From.build); changedAt=(Get-WuWaSettingsTime $From.profile) } }
    $options = @(& $describe 'saved' $sources.other)
    if ($sources.other.kind -eq 'uninstalled') { $options += [pscustomobject]@{ key='supplied'; build=$Id; name=''; changedAt='' } }
    elseif ($sources.current -and (Test-WuWaConfigHasSettings (Join-Path $Context.Profile 'config.txt')) -and -not (Test-WuWaSameSettings $Context.Profile $sources.other.profile)) { $options += & $describe 'current' $sources.current }
    if ($options.Count -lt 2) { return $none }
    if ($sources.use -eq 'current') { $options = @($options[1], $options[0]) }
    return [pscustomobject]@{ kind=$sources.other.kind; options=$options }
}

function Enter-WuWaSwitchLock {
    $mutex = [Threading.Mutex]::new($false, 'Local\WuWaVRBuildProfileSwitch')
    $held = $false
    try { $held = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $held = $true }
    if (-not $held) { $mutex.Dispose(); throw 'Another build switch is running.' }
    return $mutex
}

function Exit-WuWaSwitchLock {
    param($Mutex)
    $Mutex.ReleaseMutex()
    $Mutex.Dispose()
}

function Select-WuWaBuild {
    param($Context, [string]$Id, [switch]$ResetToSupplied, [ValidateSet('','current','saved','supplied')][string]$Settings = '')
    $lock = Enter-WuWaSwitchLock
    try {
        Assert-WuWaProfileIdle
        $catalog = @(Get-WuWaBuildCatalog $Context)
        $build = @($catalog | Where-Object id -eq $Id)
        if ($build.Count -ne 1) { throw 'Unknown or duplicate build ID.' }
        $build = $build[0]
        $state = Get-WuWaBuildState $Context
        Resume-WuWaProfileSwitch $Context $state
        $graphicsPolicy = [string](Get-WuWaProperty $build 'graphicsPolicy')
        # Reject malformed receipts before staging can discard an orphaned
        # marker left by a genuinely policy-unaware predecessor.
        $null = Test-WuWaGraphicsPolicyNeeded $Context.Profile $graphicsPolicy
        $runtime = Assert-WuWaBuildFiles $Context $build
        if (-not $ResetToSupplied) { Repair-WuWaSettingsFiles $Context.Profile }
        $oldRuntime = Get-WuWaSelectedRuntime $Context
        $oldId = Get-WuWaPreviousBuildId $Context $catalog $state $oldRuntime $Id
        $installed = Get-WuWaInstalledPredecessor $state $oldRuntime
        $supplied = [IO.Path]::GetFullPath((Join-Path $Context.Root $build.seed))
        if (-not (Test-Path -LiteralPath (Join-Path $supplied 'config.txt'))) { throw 'Target profile is missing.' }
        if (-not $ResetToSupplied -and $state.selected -eq $Id -and $oldRuntime -eq $runtime -and
            (Test-WuWaConfigHasSettings (Join-Path $Context.Profile 'config.txt')) -and
            -not (Test-WuWaGraphicsPolicyNeeded $Context.Profile $graphicsPolicy) -and
            ($graphicsPolicy -cin $script:WuWaGraphicsPolicyNames -or -not (Test-WuWaTimingDefaultNeeded $Context.Profile))) {
            # Repair state written by older helpers: a past restore is no longer
            # current evidence once a mod profile is selected again. Also when only a spare copy of the state is left.
            if ((Get-WuWaProperty $state 'restoredOriginalAt') -or -not (Read-WuWaStateFile $Context.State)) {
                $state | Add-Member -NotePropertyName restoredOriginalAt -NotePropertyValue '' -Force
                Save-WuWaBuildState $Context $state
            }
            return [pscustomobject]@{ selected=$Id; changed=$false; backup=$state.lastBackup }
        }
        $backup = Join-Path $Context.Backups ((Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N').Substring(0,6))
        $before = Join-Path $backup 'profile'
        # A fresh PC has no UEVR profile or injector settings yet. Record what
        # existed, so rollback can return to exactly that and not invent files.
        $profileExisted = Test-Path -LiteralPath $Context.Profile -PathType Container
        Copy-WuWaManagedProfile $Context.Profile $before
        Assert-WuWaSameProfile $Context.Profile $before
        $injector = Join-Path $Context.Profile 'injector_config.txt'
        $injectorExisted = Test-Path -LiteralPath $injector -PathType Leaf
        if ($injectorExisted) { Copy-Item -LiteralPath $injector -Destination (Join-Path $before 'injector_config.txt') }
        Save-WuWaSnapshotManifest $backup
        if (Test-Path -LiteralPath (Join-Path $Context.Profile 'log.txt')) { Copy-Item -LiteralPath (Join-Path $Context.Profile 'log.txt') -Destination (Join-Path $backup 'backend.log') }
        $state | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $backup 'state-before.json') -Encoding UTF8
        [pscustomobject]@{ from=$oldId; to=$Id; previousRuntime=$oldRuntime; profile=$Context.Profile; targetHash=$build.sha256; startedAt=(Get-Date).ToString('o'); profileExisted=$profileExisted; injectorExisted=$injectorExisted } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $backup 'transaction.json') -Encoding UTF8

        # Copies from verified snapshots only, never from the active folder.
        $source = $supplied
        $sources = $null
        $leftIsCurrent = Test-WuWaLeftSettingsCurrent $state
        $use = 'supplied'
        if ($ResetToSupplied) { }
        elseif ($oldId -eq $Id) {
            $source = $before
            if (-not (Test-WuWaConfigHasSettings (Join-Path $before 'config.txt'))) {
                # Only config.txt is missing or blank: put the supplied one back and keep
                # every other file (cameras, CVars, personal scripts) from the snapshot.
                $source = Join-Path $backup 'restored-config'
                Copy-WuWaManagedProfile $before $source
                Copy-Item -LiteralPath (Join-Path $supplied 'config.txt') -Destination (Join-Path $source 'config.txt') -Force
            }
        } else {
            $sources = Get-WuWaSettingsSources $Context $state $catalog $build $oldId $installed $before
            $use = $sources.use
            if (($Settings -eq 'current' -and $sources.current) -or ($Settings -eq 'saved' -and $sources.other) -or $Settings -eq 'supplied') { $use = $Settings }
            $from = $null
            if ($use -eq 'current') { $from = $sources.current }
            elseif ($use -eq 'saved' -and $sources.other.kind -eq 'own') { $source = $sources.other.profile }
            elseif ($use -eq 'saved') { $from = $sources.other }
            if ($from) {
                # Only policy-aware predecessors can carry a meaningful receipt.
                $discardReceipt = $graphicsPolicy -cin $script:WuWaGraphicsPolicyNames -and $from.graphicsPolicy -cnotin $script:WuWaGraphicsPolicyNames
                $source = New-WuWaCompatibleProfile -Before $from.profile -Supplied $supplied -Destination (Join-Path $backup 'upgraded-profile') -DiscardGraphicsPolicyReceipt:$discardReceipt
                if ($use -eq 'current' -and $sources.other) { Add-WuWaLaterSettings (Join-Path $source 'config.txt') (Join-Path $sources.other.profile 'config.txt') }
            }
        }
        Assert-WuWaProfileIdle
        try {
            if (-not $profileExisted) { New-Item -ItemType Directory -Path $Context.Profile -Force | Out-Null }
            $new = New-WuWaStagedProfile $source $Context.Profile
            Invoke-WuWaGraphicsPolicy -Profile $new -Policy $graphicsPolicy
            # The opt-in policy supplies timing once and preserves subsequent
            # edits, including removing it. Legacy packages keep their behavior.
            if (-not $graphicsPolicy) { Initialize-WuWaTimingDefault $new }
            $injectorLines = @()
            if ($injectorExisted) { $injectorLines = @(Get-Content -LiteralPath (Join-Path $before 'injector_config.txt') -Encoding UTF8 | Where-Object { $_ -notmatch '^custom_var_(urvr_folder|last_pid|auto_focus|auto_inject|auto_close)=' }) }
            $injectorLines += @(('custom_var_urvr_folder=' + $runtime), 'custom_var_last_pid=0', 'custom_var_auto_focus=0', 'custom_var_auto_inject=1', 'custom_var_auto_close=1')
            [IO.File]::WriteAllLines((Join-Path $new 'injector_config.txt'), [string[]]$injectorLines, [Text.UTF8Encoding]::new($false))
            Switch-WuWaProfile $Context.Profile $backup
            if ((Get-WuWaSelectedRuntime $Context) -ne $runtime) { throw 'Injector selection verification failed.' }
            if ($oldId) { Set-WuWaSavedProfile $state $oldId $before }
            if ($sources) {
                # The set that was not used stays on offer at the next version change, until the player has chosen one.
                $left = $null
                $returned = Get-WuWaLeftSettings $Context $state $oldId
                $earlier = Get-WuWaEarlierLeftSettings $Context $state $oldId $before
                if ($sources.other -and $sources.other.kind -eq 'own' -and $earlier -and $earlier.build -ne $Id) {
                    # Went back once more with nothing changed in between. The ones left first were not part of this choice.
                    $left = [pscustomobject]@{ build=$earlier.build; profile=$earlier.profile; graphicsPolicy=[string](Get-WuWaProperty $earlier 'graphicsPolicy'); returnedTo=$Id; returnedProfile=$source; inUseIsNewer=$false }
                } elseif (-not $Settings -and $sources.current -and $sources.other -and -not (Test-WuWaSameSettings $before $sources.other.profile)) {
                    $rest = if ($use -eq 'current') { $sources.other } else { $sources.current }
                    # Nothing was changed after going back: that set is only where the other one started from. If it was the
                    # newest already at that step (tuned before an update), it is still the newest and stays on offer.
                    $nothingNew = $use -eq 'saved' -and $returned -and -not (Get-WuWaProperty $returned 'inUseIsNewer') -and (Test-WuWaSameSettings $before $returned.returnedProfile)
                    if (-not $nothingNew) { $left = [pscustomobject]@{ build=$rest.build; profile=$rest.profile; graphicsPolicy=$rest.graphicsPolicy; returnedTo=$Id; returnedProfile=$source; inUseIsNewer=($use -eq 'current') } }
                } elseif ($Settings -eq 'saved' -and $sources.other -and $sources.other.kind -eq 'own' -and $sources.current -and -not ($returned -and $returned.build -eq $Id)) {
                    # The player went back and wants that version's own settings there. The ones they left were not turned down.
                    $left = [pscustomobject]@{ build=$oldId; profile=$before; graphicsPolicy=$sources.current.graphicsPolicy; returnedTo=$Id; returnedProfile=$source; inUseIsNewer=$false }
                } elseif ($sources.other -and $sources.other.kind -eq 'own') {
                    # Uninstalled, and then an older version with settings of its own: the ones in use before that stay on offer.
                    $uninstalled = Get-WuWaUninstalledSettings $Context $state $catalog $build
                    if ($uninstalled -and $uninstalled.build -ne $Id) {
                        $left = [pscustomobject]@{ build=$uninstalled.build; profile=$uninstalled.profile; graphicsPolicy=$uninstalled.graphicsPolicy; returnedTo=$Id; returnedProfile=$source; inUseIsNewer=$false }
                    }
                }
                $state | Add-Member -NotePropertyName leftSettings -NotePropertyValue $left -Force
            }
            # A repair or a reset passes on what was noted; a record from before an older launcher's step stays unmarked.
            if ($sources -or $leftIsCurrent) { $state | Add-Member -NotePropertyName leftSettingsAt -NotePropertyValue $backup -Force }
            # The first change made from this data folder is the player's
            # pre-mod state. Keep a pointer so it can be restored later.
            if (-not $state.selected -and -not $state.PSObject.Properties['originalBackup']) {
                $state | Add-Member -NotePropertyName originalBackup -NotePropertyValue $backup -Force
            }
            $state.selected = $Id
            $state | Add-Member -NotePropertyName selectedRuntime -NotePropertyValue $runtime -Force
            $state | Add-Member -NotePropertyName selectedBackendSha256 -NotePropertyValue $build.sha256 -Force
            $state | Add-Member -NotePropertyName selectedGraphicsPolicy -NotePropertyValue $graphicsPolicy -Force
            $state | Add-Member -NotePropertyName restoredOriginalAt -NotePropertyValue '' -Force
            if ((Get-WuWaProperty $state 'buildNames') -isnot [pscustomobject]) { $state | Add-Member -NotePropertyName buildNames -NotePropertyValue ([pscustomobject]@{}) -Force }
            $state.buildNames | Add-Member -NotePropertyName $Id -NotePropertyValue ([string](Get-WuWaProperty $build 'name')) -Force
            $state | Add-Member -NotePropertyName lastBackup -NotePropertyValue $backup -Force
            $state | Add-Member -NotePropertyName changedAt -NotePropertyValue (Get-Date).ToString('o') -Force
            Save-WuWaBuildState $Context $state
        } catch {
            Undo-WuWaProfileSwitch $Context.Profile
            throw
        }
        Complete-WuWaProfileSwitch $Context.Profile
        $settingsFrom = if ($use -eq 'saved') { $sources.other.build } elseif ($use -eq 'current' -or $oldId -eq $Id) { $oldId } else { '' }
        return [pscustomobject]@{ selected=$Id; changed=$true; runtime=$runtime; backup=$backup; source=$source; sha256=$build.sha256; settings=$use; settingsFrom=$settingsFrom }
    } finally { Exit-WuWaSwitchLock $lock }
}

# Put the managed UEVR profile and injector selection back to the snapshot
# taken before this data folder first changed them. The current settings are
# snapshotted first and stay available if that build, or a newer one, is applied
# again. Files UEVR itself created (logs, caches) are left in place, not deleted.
function Restore-WuWaOriginalProfile {
    param($Context)
    $lock = Enter-WuWaSwitchLock
    try {
        Assert-WuWaProfileIdle
        $state = Get-WuWaBuildState $Context
        Resume-WuWaProfileSwitch $Context $state
        $recorded = $state.PSObject.Properties['originalBackup']
        if (-not $recorded -or -not $recorded.Value) { throw 'This launcher has not changed your UEVR profile, so there is nothing to restore.' }
        $original = [IO.Path]::GetFullPath([string]$recorded.Value).TrimEnd('\')
        $backupRoot = [IO.Path]::GetFullPath($Context.Backups).TrimEnd('\') + '\'
        if (-not $original.StartsWith($backupRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'The recorded pre-install backup is outside this launcher''s backup folder.' }
        $transactionPath = Join-Path $original 'transaction.json'
        if (-not (Test-Path -LiteralPath $transactionPath -PathType Leaf)) { throw "The pre-install backup is incomplete: $original" }
        $transaction = Get-Content -LiteralPath $transactionPath -Raw | ConvertFrom-Json
        if ([IO.Path]::GetFullPath([string]$transaction.profile) -ne $Context.Profile) { throw 'The original backup belongs to a different UEVR profile. Nothing was changed.' }
        Assert-WuWaSnapshot $original
        $source = Join-Path $original 'profile'
        $profileExisted = $true
        if ($transaction.PSObject.Properties['profileExisted']) { $profileExisted = [bool]$transaction.profileExisted }
        $injectorExisted = Test-Path -LiteralPath (Join-Path $source 'injector_config.txt') -PathType Leaf
        if ($transaction.PSObject.Properties['injectorExisted']) { $injectorExisted = [bool]$transaction.injectorExisted }
        if ($injectorExisted -and -not (Test-Path -LiteralPath (Join-Path $source 'injector_config.txt') -PathType Leaf)) { throw 'The pre-install injector settings are missing from the backup.' }
        $injector = Join-Path $Context.Profile 'injector_config.txt'
        $backup = Join-Path $Context.Backups ((Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N').Substring(0,6))
        $current = Join-Path $backup 'profile'
        Copy-WuWaManagedProfile $Context.Profile $current
        Assert-WuWaSameProfile $Context.Profile $current
        $hadInjector = Test-Path -LiteralPath $injector -PathType Leaf
        if ($hadInjector) { Copy-Item -LiteralPath $injector -Destination (Join-Path $current 'injector_config.txt') }
        Save-WuWaSnapshotManifest $backup
        $state | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $backup 'state-before.json') -Encoding UTF8
        [pscustomobject]@{ action='restore-original'; from=$state.selected; original=$original; profile=$Context.Profile; startedAt=(Get-Date).ToString('o'); profileExisted=$true; injectorExisted=$hadInjector } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $backup 'transaction.json') -Encoding UTF8
        Assert-WuWaProfileIdle
        try {
            if (-not (Test-Path -LiteralPath $Context.Profile -PathType Container)) { New-Item -ItemType Directory -Path $Context.Profile -Force | Out-Null }
            $new = New-WuWaStagedProfile $source $Context.Profile -AllowEmpty
            if ($injectorExisted) { Copy-Item -LiteralPath (Join-Path $source 'injector_config.txt') -Destination (Join-Path $new 'injector_config.txt') -Force }
            Switch-WuWaProfile $Context.Profile $backup
            if ($state.selected) { Set-WuWaSavedProfile $state ([string]$state.selected) $current }
            $state.selected = ''
            $state | Add-Member -NotePropertyName selectedRuntime -NotePropertyValue '' -Force
            $state | Add-Member -NotePropertyName selectedBackendSha256 -NotePropertyValue '' -Force
            $state | Add-Member -NotePropertyName lastBackup -NotePropertyValue $backup -Force
            $state | Add-Member -NotePropertyName changedAt -NotePropertyValue (Get-Date).ToString('o') -Force
            $state | Add-Member -NotePropertyName restoredOriginalAt -NotePropertyValue $state.changedAt -Force
            Save-WuWaBuildState $Context $state
        } catch {
            Undo-WuWaProfileSwitch $Context.Profile
            throw
        }
        Complete-WuWaProfileSwitch $Context.Profile
        return [pscustomobject]@{ restored=$true; original=$original; backup=$backup; profile=$Context.Profile; profileExisted=$profileExisted }
    } finally { Exit-WuWaSwitchLock $lock }
}
