# Shared by the packaged installer, uninstaller and verifier. Compatible with Windows PowerShell 5.1.
function Assert-InstallRoot([string]$Root) {
  $full = [IO.Path]::GetFullPath($Root)
  if ($full.TrimEnd('\') -eq [IO.Path]::GetPathRoot($full).TrimEnd('\')) { throw 'Choose an installation subdirectory.' }
  for ($dir = [IO.DirectoryInfo]::new($full); $dir; $dir = $dir.Parent) {
    if ($dir.Exists -and ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Linked installation path: $dir" }
  }
}

function Resolve-PayloadPath([string]$Root, [string]$Relative) {
  $path = [IO.Path]::GetFullPath($Root)
  foreach ($part in ($Relative -split '[/\\]')) {
    if ([string]::IsNullOrWhiteSpace($part) -or $part -match '[. ]$|[:*?"<>|\x00-\x1f]' -or
        $part -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)') {
      throw "Invalid Windows payload path: $Relative"
    }
    if ([IO.File]::Exists($path)) { throw "Package directory collides with an existing file: $path" }
    $path = Join-Path $path $part
    $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Cannot manage a linked package path: $path" }
  }
  return $path
}

function Read-PayloadIndex([string]$Root) {
  $path = Resolve-PayloadPath $Root 'package-files.json'
  $index = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
  if ($index.product -ne 'VisiPilot' -or $index.files -isnot [array] -or $index.files.Count -eq 0 -or $index.version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid VisiPilot package inventory: $path"
  }
  $paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($entry in $index.files) {
    if ($entry.path -isnot [string] -or $entry.sha256 -isnot [string] -or $entry.sha256 -notmatch '^[a-fA-F0-9]{64}$') {
      throw "Missing file path or SHA-256 in $path"
    }
    $relative = $entry.path.Replace('\', '/')
    if ($relative -eq 'package-files.json' -or $relative -like '.visipilot-*' -or -not $paths.Add($relative)) {
      throw "Duplicate or reserved inventory path: $relative"
    }
    $null = Resolve-PayloadPath $Root $relative
  }
  return $index
}

function Assert-ReceiptInventory($Receipt, [string]$Root) {
  # Earlier receipts had no digest. Their file-level ownership checks still apply.
  if ($Receipt.PSObject.Properties['inventorySha256']) {
    $path = Resolve-PayloadPath $Root 'package-files.json'
    if ($Receipt.inventorySha256 -ne (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash) {
      throw 'Installed package inventory has changed. Restore its original copy before continuing.'
    }
  }
}
