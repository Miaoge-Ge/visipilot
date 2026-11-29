# Reject linked ancestors and volume roots when managing an installation.
function Assert-InstallRoot([string]$Root) {
  $full = [IO.Path]::GetFullPath($Root)
  if ($full.TrimEnd('\') -eq [IO.Path]::GetPathRoot($full).TrimEnd('\')) { throw 'Choose an installation subdirectory.' }
  for ($dir = [IO.DirectoryInfo]::new($full); $dir; $dir = $dir.Parent) {
    if ($dir.Exists -and ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Linked installation path: $dir" }
  }
}

# Resolve only regular package paths, including when installing into an existing tree.
function Resolve-PayloadPath([string]$Root, [string]$Relative) {
  $parts = $Relative -split '[/\\]'
  if ($parts -contains '' -or $parts -contains '.' -or $parts -contains '..' -or $Relative -match '[:*?"<>|]') {
    throw "Invalid payload path: $Relative"
  }
  $path = [IO.Path]::GetFullPath($Root)
  foreach ($part in $parts) {
    $path = Join-Path $path $part
    if (Test-Path -LiteralPath $path) {
      if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Cannot manage a linked package path: $path"
      }
    }
  }
  return $path
}

function Read-PayloadIndex([string]$Root) {
  $path = Resolve-PayloadPath $Root 'package-files.json'
  $index = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
  if ($index.product -ne 'VisiPilot' -or -not $index.files -or $index.version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid VisiPilot package inventory: $path"
  }
  return $index
}
