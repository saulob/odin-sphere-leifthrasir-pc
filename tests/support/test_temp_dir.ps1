function Get-CanonicalTestDirectory([string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path) -or -not [IO.Path]::IsPathRooted($Path) -or
        $Path -match '(^|[\\/])(\.{1,2}|\.git|\.claude)([\\/]|$)') {
        throw "Unsafe test directory: '$Path'"
    }
    $absolute = [IO.Path]::GetFullPath($Path)
    if ($absolute.TrimEnd('\', '/') -ne $Path.Replace([IO.Path]::AltDirectorySeparatorChar,
            [IO.Path]::DirectorySeparatorChar).TrimEnd('\', '/')) {
        throw "Noncanonical test directory: $Path"
    }
    $anchor = [IO.Path]::GetPathRoot($absolute)
    $item = Get-Item -Force -LiteralPath $anchor -ErrorAction Stop
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Reparse point in test directory: $anchor" }
    foreach ($part in ($absolute.Substring($anchor.Length).TrimEnd('\', '/') -split '[\\/]')) {
        if (!$part) { continue }
        if ($part -match '[*?]|[. ]$') { throw "Unsafe test path segment: $part" }
        $children = @($item.GetDirectories($part))
        if ($children.Count -ne 1) { throw "Cannot resolve test directory: $Path" }
        $item = $children[0]
        if ($item.Name -in '.git', '.claude' -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unsafe test directory entry: $($item.FullName)"
        }
    }
    return $item
}

function Test-PathWithin([string]$Path, [string]$Folder) {
    $child = $Path.TrimEnd('\', '/') + '\'
    $parent = $Folder.TrimEnd('\', '/') + '\'
    return $child.StartsWith($parent, [StringComparison]::OrdinalIgnoreCase)
}

# Why $Path may never be the parent of files this repository's scripts create and delete, or $null. It looks at the text
# only: nothing is read or written at a refused place. The system folders come from Windows, not from variables.
function Get-ForbiddenWorkFolder([string]$Path, [string]$Checkout) {
    if ([string]::IsNullOrWhiteSpace($Path) -or -not [IO.Path]::IsPathRooted($Path)) { return 'an empty or relative path' }
    if ($Path -match '(^|[\\/])(\.{1,2}|\.git|\.claude)([\\/]|$)') { return 'a dot, .git or .claude segment' }
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    if ($full -eq [IO.Path]::GetPathRoot("$full\").TrimEnd('\', '/')) { return 'a drive root' }
    $drive = [IO.Path]::GetPathRoot([Environment]::GetFolderPath('Windows'))
    $system = @('Windows', 'System', 'ProgramFiles', 'ProgramFilesX86', 'CommonApplicationData' |
            ForEach-Object { [Environment]::GetFolderPath($_) }) +
        @('Program Files', 'Program Files (x86)', 'ProgramData' | ForEach-Object { Join-Path $drive $_ })
    foreach ($folder in $system) {
        if ($folder -and (Test-PathWithin $full $folder)) { return "inside the system folder $folder" }
    }
    $profileFolder = [Environment]::GetFolderPath('UserProfile')
    if ($profileFolder -and (Test-PathWithin $profileFolder $full)) { return 'the user profile or a folder above it' }
    if ((Test-PathWithin $full $Checkout) -or (Test-PathWithin $Checkout $full)) { return 'the repository or a folder above it' }
    return $null
}

# The caller's temporary folder when it is usable, else the one Windows records for the user. Never another place.
function Get-TestTemporaryParent([string]$Checkout) {
    $local = [Environment]::GetFolderPath('LocalApplicationData')
    $candidates = @([IO.Path]::GetTempPath()) + @(if ($local) { Join-Path $local 'Temp' })
    foreach ($candidate in $candidates) {
        try { $item = Get-CanonicalTestDirectory $candidate } catch { continue }
        if (-not (Get-ForbiddenWorkFolder $item.FullName $Checkout)) { return $item }
    }
    throw "Unsafe test temporary parent: $($candidates -join ', ')"
}

function New-TestTempDirectory([string]$Prefix, [string]$Checkout) {
    $root = (Get-CanonicalTestDirectory $Checkout).FullName.TrimEnd('\', '/')
    if ($Prefix -notmatch '^[a-z0-9-]+$') { throw "Unsafe test directory prefix: $Prefix" }
    $parent = Get-TestTemporaryParent $root
    $parentPath = $parent.FullName.TrimEnd('\', '/')
    # Short, so the paths below it stay within Windows' 260 characters.
    $path = Join-Path $parent.FullName ($Prefix + '-' + [guid]::NewGuid().ToString('N').Substring(0, 12))
    $item = New-Item -ItemType Directory -Path $path -ErrorAction Stop
    return [pscustomobject]@{ Path = $item.FullName; Parent = $parentPath; Checkout = $root }
}

function Remove-TestTempDirectory($Fixture) {
    $directory = Get-CanonicalTestDirectory $Fixture.Path
    $root = $Fixture.Checkout + [IO.Path]::DirectorySeparatorChar
    $path = $directory.FullName + [IO.Path]::DirectorySeparatorChar
    if (!$directory.Parent -or $directory.Parent.FullName.TrimEnd('\', '/') -ne $Fixture.Parent -or
        $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -or
        $root.StartsWith($path, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Unsafe test cleanup path: $path"
    }
    $pending = [Collections.Generic.Stack[string]]::new()
    $pending.Push($directory.FullName)
    while ($pending.Count) {
        foreach ($child in Get-ChildItem -LiteralPath ($pending.Pop()) -Force -ErrorAction Stop) {
            if (($child.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                $child.Name -in '.git', '.claude') {
                throw "Unsafe test cleanup entry: $($child.FullName)"
            }
            if ($child.PSIsContainer) { $pending.Push($child.FullName) }
        }
    }
    Remove-Item -LiteralPath $directory.FullName -Recurse -Force -ErrorAction Stop
}
