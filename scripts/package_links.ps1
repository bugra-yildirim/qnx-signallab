# Used by package.cmd: in the package's Markdown files, a relative link whose target is not in the
# package (source files, planning documents) is pointed at the same file in the repository on GitHub.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_links.ps1 -Out dist\SignalLab-<version>-win64
param([Parameter(Mandatory = $true)][string]$Out)

$base = 'https://github.com/bugra-yildirim/qnx-signallab/blob/main/'
$root = [IO.Path]::GetFullPath($Out).TrimEnd('\')
$utf8 = New-Object System.Text.UTF8Encoding($false)
$changed = 0

Get-ChildItem -Path $root -Recurse -Filter *.md | ForEach-Object {
    $file = $_.FullName
    $dir = $_.DirectoryName
    $text = [IO.File]::ReadAllText($file, $utf8)
    $new = [regex]::Replace($text, '\]\(([^)\s#]+)(#[^)\s]*)?\)', {
        param($m)
        $target = $m.Groups[1].Value
        if ($target -match '^(https?:|mailto:)') { return $m.Value }
        $full = [IO.Path]::GetFullPath([IO.Path]::Combine($dir, $target))
        if (Test-Path -LiteralPath $full) { return $m.Value }
        if (-not $full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { return $m.Value }
        $inRepo = $full.Substring($root.Length).TrimStart('\').Replace('\', '/')
        return '](' + $base + $inRepo + $m.Groups[2].Value + ')'
    })
    if ($new -ne $text) {
        [IO.File]::WriteAllText($file, $new, $utf8)
        $script:changed++
    }
}
Write-Output "package_links: $changed file(s) with links to the repository"
