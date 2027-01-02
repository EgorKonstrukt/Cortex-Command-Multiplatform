#Requires -Version 7.0
<#
.SYNOPSIS
Shows, validates and updates Cortex Command Multiplatform version metadata.

.DESCRIPTION
Owns the agent-friendly strict x.y.z version system for Cortex Command MP:
- Source/System/GameVersion.h (c_VersionString) is the strict X.Y.Z source of truth.
- meson.build uses X.Y.Z-dev between releases, or exact X.Y.Z with -MesonRelease.
- android/app/build.gradle.kts default androidVersionName matches X.Y.Z; versionCode is never written.
- README.md version literals (badge, table, Android defaults, versioning bullet) stay in sync.
- CHANGELOG.md is promoted only by bump/release (Keep a Changelog).

.PARAMETER Command
show, check, bump, release, or set.

.PARAMETER Argument
major|minor|patch for bump; X.Y.Z for release/set.

.PARAMETER Tag
Optional release tag (vX.Y.Z or vX.Y.Z-prerelease) validated by check.

.PARAMETER MesonRelease
For set: write exact X.Y.Z into meson.build instead of X.Y.Z-dev.

.PARAMETER DryRun
Preview mutations without writing files.

.EXAMPLE
pwsh scripts/version.ps1 show

.EXAMPLE
pwsh scripts/version.ps1 check -Tag v7.1.0

.EXAMPLE
pwsh scripts/version.ps1 bump minor -DryRun

.EXAMPLE
pwsh scripts/version.ps1 release 7.2.0

.EXAMPLE
pwsh scripts/version.ps1 set 7.1.0 -MesonRelease
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [ValidateSet('show', 'check', 'bump', 'release', 'set')]
    [string]$Command,

    [Parameter(Position = 1)]
    [string]$Argument,

    [string]$Tag,

    [switch]$MesonRelease,

    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$gameVersionPath = Join-Path $repoRoot 'Source/System/GameVersion.h'
$mesonPath = Join-Path $repoRoot 'meson.build'
$gradlePath = Join-Path $repoRoot 'android/app/build.gradle.kts'
$readmePath = Join-Path $repoRoot 'README.md'
$changelogPath = Join-Path $repoRoot 'CHANGELOG.md'

$strictVersionPattern = '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$'
$tagPattern = '^v(?<base>(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))(?:-[0-9A-Za-z.-]+)?$'

$gameVersionExtractPattern = '(?m)^[ \t]*static constexpr const char\* c_VersionString = "([^"]*)";'
$gameVersionReplacePattern = '(?m)^([ \t]*static constexpr const char\* c_VersionString = ")[^"]*(";)'
$mesonExtractPattern = "(?m)^project\([^\r\n]*?\bversion:'([^']*)'"
$mesonReplacePattern = "(?m)^(project\([^\r\n]*?\bversion:')[^']*(')"
$gradleExtractPattern = '(?m)^val androidVersionName = [^\r\n]*?\?: "([^"]*)"'
$gradleReplacePattern = '(?m)^(val androidVersionName = [^\r\n]*?\?: ")[^"]*(")'
$readmeBadgeExtractPattern = '(?m)^\[!\[Version\]\(https://img\.shields\.io/badge/version-([^)\s]+)-blue\.svg\)\]\(Source/System/GameVersion\.h\)'
$readmeBadgeReplacePattern = '(?m)^(\[!\[Version\]\(https://img\.shields\.io/badge/version-)[^)\s]+(-blue\.svg\)\]\(Source/System/GameVersion\.h\))'
$readmeTableExtractPattern = '(?m)^\| Version \| `([^`]+)` \(`Source/System/GameVersion\.h`; Meson project version `([^`]+)`\) \|'
$readmeTableReplacePattern = '(?m)^(\| Version \| `)[^`]+(` \(`Source/System/GameVersion\.h`; Meson project version `)[^`]+(`\) \|)'
$readmeDefaultsExtractPattern = '\(defaults `([^`\r\n]+)` and `([^`\r\n]+)`\)'
$readmeDefaultsReplacePattern = '(\(defaults `)[^`\r\n]+(` and `1`\))'
$readmeCurrentExtractPattern = 'current version `([^`\r\n]+)`'
$readmeCurrentReplacePattern = '(current version `)[^`\r\n]+(`)'
$changelogHeadingPattern = '(?m)^## \[([^\]\r\n]+)\](?: - (\d{4}-\d{2}-\d{2}))?[ \t]*\r?$'
$changelogUnreleasedLinePattern = '(?m)^## \[Unreleased\][ \t]*(?=\r?$)'

function Read-TextFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required file not found: $Path"
    }
    return [System.IO.File]::ReadAllText($Path)
}

function Write-TextFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Content
    )
    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($Path, $Content, $utf8NoBom)
}

function Get-Newline {
    param([Parameter(Mandatory = $true)][string]$Text)
    if ($Text.Contains("`r`n")) { return "`r`n" }
    return "`n"
}

function Assert-StrictVersion {
    param(
        [Parameter(Mandatory = $true)][string]$Value,
        [string]$Label = 'Version'
    )
    if ($Value -notmatch $strictVersionPattern) {
        throw "$Label must be strict X.Y.Z (got '$Value'); prerelease and -dev suffixes are not allowed in Source/System/GameVersion.h."
    }
}

function Get-GameVersionFromText {
    param(
        [Parameter(Mandatory = $true)][string]$Text,
        [string]$PathForMessage = 'Source/System/GameVersion.h'
    )
    $found = [regex]::Matches($Text, $gameVersionExtractPattern)
    if ($found.Count -ne 1) {
        throw "Expected exactly one c_VersionString declaration in $PathForMessage, found $($found.Count)."
    }
    return $found[0].Groups[1].Value
}

function Get-NextVersion {
    param(
        [Parameter(Mandatory = $true)][string]$Current,
        [Parameter(Mandatory = $true)][string]$Part
    )
    Assert-StrictVersion -Value $Current -Label 'Current version'
    $parsed = [regex]::Match($Current, $strictVersionPattern)
    $major = [int]$parsed.Groups[1].Value
    $minor = [int]$parsed.Groups[2].Value
    $patch = [int]$parsed.Groups[3].Value
    switch ($Part.ToLowerInvariant()) {
        'major' { return "$($major + 1).0.0" }
        'minor' { return "$major.$($minor + 1).0" }
        'patch' { return "$major.$minor.$($patch + 1)" }
        default { throw "bump expects major, minor, or patch (got '$Part')." }
    }
}

function Compare-StrictVersions {
    param(
        [Parameter(Mandatory = $true)][string]$Left,
        [Parameter(Mandatory = $true)][string]$Right
    )
    $leftMatch = [regex]::Match($Left, $strictVersionPattern)
    $rightMatch = [regex]::Match($Right, $strictVersionPattern)
    if (-not $leftMatch.Success -or -not $rightMatch.Success) {
        throw "Cannot compare non-strict versions '$Left' and '$Right'."
    }
    for ($i = 1; $i -le 3; $i++) {
        $a = [int]$leftMatch.Groups[$i].Value
        $b = [int]$rightMatch.Groups[$i].Value
        if ($a -lt $b) { return -1 }
        if ($a -gt $b) { return 1 }
    }
    return 0
}

function Replace-ExactlyOnce {
    param(
        [Parameter(Mandatory = $true)][string]$Text,
        [Parameter(Mandatory = $true)][string]$Pattern,
        [Parameter(Mandatory = $true)][string]$Replacement,
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string]$PathForMessage
    )
    $found = [regex]::Matches($Text, $Pattern)
    if ($found.Count -ne 1) {
        throw "Expected exactly one $Label in $PathForMessage, found $($found.Count)."
    }
    return [regex]::Replace($Text, $Pattern, $Replacement)
}

function Test-UnreleasedNonEmpty {
    param(
        [Parameter(Mandatory = $true)][string]$Text,
        [string]$PathForMessage = 'CHANGELOG.md'
    )
    $headings = [regex]::Matches($Text, $changelogHeadingPattern)
    if ($headings.Count -lt 1 -or $headings[0].Groups[1].Value -ne 'Unreleased') {
        throw "$PathForMessage must start with a '## [Unreleased]' section before bumping or releasing."
    }
    $bodyStart = $headings[0].Index + $headings[0].Length
    $bodyEnd = if ($headings.Count -ge 2) { $headings[1].Index } else { $Text.Length }
    $body = $Text.Substring($bodyStart, $bodyEnd - $bodyStart)
    $contentLines = @($body -split '\r?\n' | Where-Object {
            $_ -notmatch '^\s*$' -and $_ -notmatch '^###(\s|$)' -and $_ -notmatch '^\s*<!--.*-->\s*$'
        })
    return ($contentLines.Count -gt 0)
}

function New-PromotedChangelog {
    param(
        [Parameter(Mandatory = $true)][string]$Text,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$Date,
        [string]$PathForMessage = 'CHANGELOG.md'
    )
    $found = [regex]::Matches($Text, $changelogUnreleasedLinePattern)
    if ($found.Count -ne 1) {
        throw "Expected exactly one '## [Unreleased]' heading in $PathForMessage, found $($found.Count)."
    }
    $newline = Get-Newline -Text $Text
    $replacement = "## [Unreleased]$newline$newline## [$Version] - $Date"
    return [regex]::Replace($Text, $changelogUnreleasedLinePattern, $replacement)
}

function Get-VersionSyncPlan {
    param(
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$MesonVersion,
        [string]$PromoteChangelogDate
    )
    Assert-StrictVersion -Value $Version -Label 'Target version'
    if ($MesonVersion -ne $Version -and $MesonVersion -ne "$Version-dev") {
        throw "Meson version '$MesonVersion' must be '$Version' or '$Version-dev'."
    }
    if ($PromoteChangelogDate) {
        $parsedDate = [datetime]::MinValue
        if (-not [datetime]::TryParseExact($PromoteChangelogDate, 'yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture, [System.Globalization.DateTimeStyles]::None, [ref]$parsedDate)) {
            throw "Changelog date '$PromoteChangelogDate' must be YYYY-MM-DD."
        }
    }

    $plan = [System.Collections.Generic.List[object]]::new()

    # Source/System/GameVersion.h
    $old = Read-TextFile -Path $gameVersionPath
    $oldGameVersion = Get-GameVersionFromText -Text $old -PathForMessage 'Source/System/GameVersion.h'
    $new = Replace-ExactlyOnce -Text $old -Pattern $gameVersionReplacePattern -Replacement ('${1}' + $Version + '${2}') -Label 'c_VersionString declaration' -PathForMessage 'Source/System/GameVersion.h'
    $plan.Add([pscustomobject]@{
            RelativePath = 'Source/System/GameVersion.h'
            FullPath = $gameVersionPath
            OldText = $old
            NewText = $new
            Description = "c_VersionString: $oldGameVersion -> $Version"
        })

    # meson.build
    $old = Read-TextFile -Path $mesonPath
    $oldMesonMatch = [regex]::Matches($old, $mesonExtractPattern)
    if ($oldMesonMatch.Count -ne 1) {
        throw "Expected exactly one project version declaration in meson.build, found $($oldMesonMatch.Count)."
    }
    $oldMesonVersion = $oldMesonMatch[0].Groups[1].Value
    $new = Replace-ExactlyOnce -Text $old -Pattern $mesonReplacePattern -Replacement ('${1}' + $MesonVersion + '${2}') -Label 'project version declaration' -PathForMessage 'meson.build'
    $plan.Add([pscustomobject]@{
            RelativePath = 'meson.build'
            FullPath = $mesonPath
            OldText = $old
            NewText = $new
            Description = "project version: $oldMesonVersion -> $MesonVersion"
        })

    # android/app/build.gradle.kts
    $old = Read-TextFile -Path $gradlePath
    $oldGradleMatch = [regex]::Matches($old, $gradleExtractPattern)
    if ($oldGradleMatch.Count -ne 1) {
        throw "Expected exactly one default androidVersionName declaration in android/app/build.gradle.kts, found $($oldGradleMatch.Count)."
    }
    $oldGradleVersion = $oldGradleMatch[0].Groups[1].Value
    $new = Replace-ExactlyOnce -Text $old -Pattern $gradleReplacePattern -Replacement ('${1}' + $Version + '${2}') -Label 'default androidVersionName declaration' -PathForMessage 'android/app/build.gradle.kts'
    $plan.Add([pscustomobject]@{
            RelativePath = 'android/app/build.gradle.kts'
            FullPath = $gradlePath
            OldText = $old
            NewText = $new
            Description = "androidVersionName default: $oldGradleVersion -> $Version"
        })

    # README.md
    $old = Read-TextFile -Path $readmePath
    $new = Replace-ExactlyOnce -Text $old -Pattern $readmeBadgeReplacePattern -Replacement ('${1}' + $Version + '${2}') -Label 'version badge line' -PathForMessage 'README.md'
    $new = Replace-ExactlyOnce -Text $new -Pattern $readmeTableReplacePattern -Replacement ('${1}' + $Version + '${2}' + $MesonVersion + '${3}') -Label 'version table row' -PathForMessage 'README.md'
    $new = Replace-ExactlyOnce -Text $new -Pattern $readmeDefaultsReplacePattern -Replacement ('${1}' + $Version + '${2}') -Label 'Android defaults line' -PathForMessage 'README.md'
    $new = Replace-ExactlyOnce -Text $new -Pattern $readmeCurrentReplacePattern -Replacement ('${1}' + $Version + '${2}') -Label 'current version literal' -PathForMessage 'README.md'
    $plan.Add([pscustomobject]@{
            RelativePath = 'README.md'
            FullPath = $readmePath
            OldText = $old
            NewText = $new
            Description = "version literals: $Version (Meson project version $MesonVersion)"
        })

    # CHANGELOG.md (bump/release only)
    if ($PromoteChangelogDate) {
        $old = Read-TextFile -Path $changelogPath
        $new = New-PromotedChangelog -Text $old -Version $Version -Date $PromoteChangelogDate -PathForMessage 'CHANGELOG.md'
        $plan.Add([pscustomobject]@{
                RelativePath = 'CHANGELOG.md'
                FullPath = $changelogPath
                OldText = $old
                NewText = $new
                Description = "promote [Unreleased] to [$Version] - $PromoteChangelogDate and add fresh [Unreleased]"
            })
    }

    return $plan.ToArray()
}

function Invoke-SyncPlan {
    param(
        [Parameter(Mandatory = $true)][object[]]$Operations,
        [switch]$DryRun
    )
    foreach ($op in $Operations) {
        if ($op.OldText -eq $op.NewText) {
            Write-Output "  unchanged $($op.RelativePath)"
            continue
        }
        if ($DryRun) {
            Write-Output "[dry-run] would update $($op.RelativePath): $($op.Description)"
        } else {
            Write-TextFile -Path $op.FullPath -Content $op.NewText
            Write-Output "updated $($op.RelativePath): $($op.Description)"
        }
    }
}

function Invoke-VersionCheck {
    param([string]$Tag)

    $passes = [System.Collections.Generic.List[string]]::new()
    $failures = [System.Collections.Generic.List[string]]::new()
    $values = [pscustomobject]@{
        game_version = $null
        meson_version = $null
        gradle_version = $null
        readme_badge = $null
        readme_table_version = $null
        readme_table_meson = $null
        readme_defaults_version = $null
        readme_defaults_code = $null
        readme_current_version = $null
        changelog_first = $null
        changelog_second = $null
    }

    $version = $null

    # Source/System/GameVersion.h
    try {
        $text = Read-TextFile -Path $gameVersionPath
        $found = [regex]::Matches($text, $gameVersionExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("Source/System/GameVersion.h: expected exactly one c_VersionString declaration, found $($found.Count).")
        } else {
            $raw = $found[0].Groups[1].Value
            $values.game_version = $raw
            if ($raw -notmatch $strictVersionPattern) {
                $failures.Add("Source/System/GameVersion.h: c_VersionString '$raw' must be strict X.Y.Z (prerelease and -dev suffixes are rejected at runtime).")
            } else {
                $version = $raw
                $passes.Add("Source/System/GameVersion.h: c_VersionString = $version")
            }
        }
    } catch {
        $failures.Add("Source/System/GameVersion.h: $($_.Exception.Message)")
    }

    # meson.build
    $mesonRaw = $null
    try {
        $text = Read-TextFile -Path $mesonPath
        $found = [regex]::Matches($text, $mesonExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("meson.build: expected exactly one project version declaration, found $($found.Count).")
        } else {
            $mesonRaw = $found[0].Groups[1].Value
            $values.meson_version = $mesonRaw
            if ($version) {
                if ($mesonRaw -ne $version -and $mesonRaw -ne "$version-dev") {
                    $failures.Add("meson.build: project version '$mesonRaw' must be '$version' or '$version-dev'.")
                } else {
                    $passes.Add("meson.build: project version = $mesonRaw")
                }
            }
        }
    } catch {
        $failures.Add("meson.build: $($_.Exception.Message)")
    }

    # android/app/build.gradle.kts
    try {
        $text = Read-TextFile -Path $gradlePath
        $found = [regex]::Matches($text, $gradleExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("android/app/build.gradle.kts: expected exactly one default androidVersionName declaration, found $($found.Count).")
        } else {
            $raw = $found[0].Groups[1].Value
            $values.gradle_version = $raw
            if ($version) {
                if ($raw -ne $version) {
                    $failures.Add("android/app/build.gradle.kts: default androidVersionName '$raw' must be '$version'.")
                } else {
                    $passes.Add("android/app/build.gradle.kts: default androidVersionName = $raw")
                }
            }
        }
    } catch {
        $failures.Add("android/app/build.gradle.kts: $($_.Exception.Message)")
    }

    # README.md
    try {
        $text = Read-TextFile -Path $readmePath

        $found = [regex]::Matches($text, $readmeBadgeExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("README.md: expected exactly one version badge line, found $($found.Count).")
        } else {
            $raw = $found[0].Groups[1].Value
            $values.readme_badge = $raw
            if ($version) {
                if ($raw -ne $version) {
                    $failures.Add("README.md: version badge '$raw' must be '$version'.")
                } else {
                    $passes.Add("README.md: version badge = $raw")
                }
            }
        }

        $found = [regex]::Matches($text, $readmeTableExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("README.md: expected exactly one version table row, found $($found.Count).")
        } else {
            $tableVersion = $found[0].Groups[1].Value
            $tableMeson = $found[0].Groups[2].Value
            $values.readme_table_version = $tableVersion
            $values.readme_table_meson = $tableMeson
            if ($version) {
                $tableOk = $true
                if ($tableVersion -ne $version) {
                    $failures.Add("README.md: table version '$tableVersion' must be '$version'.")
                    $tableOk = $false
                }
                if ($mesonRaw) {
                    if ($tableMeson -ne $mesonRaw) {
                        $failures.Add("README.md: table Meson project version '$tableMeson' must match meson.build '$mesonRaw'.")
                        $tableOk = $false
                    }
                } elseif ($tableMeson -ne $version -and $tableMeson -ne "$version-dev") {
                    $failures.Add("README.md: table Meson project version '$tableMeson' must be '$version' or '$version-dev'.")
                    $tableOk = $false
                }
                if ($tableOk) {
                    $passes.Add("README.md: version table = $tableVersion (Meson project version $tableMeson)")
                }
            }
        }

        $found = [regex]::Matches($text, $readmeDefaultsExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("README.md: expected exactly one Android version defaults line, found $($found.Count).")
        } else {
            $defaultsVersion = $found[0].Groups[1].Value
            $defaultsCode = $found[0].Groups[2].Value
            $values.readme_defaults_version = $defaultsVersion
            $values.readme_defaults_code = $defaultsCode
            if ($version) {
                $defaultsOk = $true
                if ($defaultsVersion -ne $version) {
                    $failures.Add("README.md: Android defaults versionName '$defaultsVersion' must be '$version'.")
                    $defaultsOk = $false
                }
                if ($defaultsCode -ne '1') {
                    $failures.Add("README.md: Android local versionCode default '$defaultsCode' must be '1'.")
                    $defaultsOk = $false
                }
                if ($defaultsOk) {
                    $passes.Add("README.md: Android defaults = $defaultsVersion / $defaultsCode")
                }
            }
        }

        $found = [regex]::Matches($text, $readmeCurrentExtractPattern)
        if ($found.Count -ne 1) {
            $failures.Add("README.md: expected exactly one current version literal, found $($found.Count).")
        } else {
            $raw = $found[0].Groups[1].Value
            $values.readme_current_version = $raw
            if ($version) {
                if ($raw -ne $version) {
                    $failures.Add("README.md: current version literal '$raw' must be '$version'.")
                } else {
                    $passes.Add("README.md: current version literal = $raw")
                }
            }
        }
    } catch {
        $failures.Add("README.md: $($_.Exception.Message)")
    }

    # CHANGELOG.md
    try {
        $text = Read-TextFile -Path $changelogPath
        $headings = [regex]::Matches($text, $changelogHeadingPattern)
        if ($headings.Count -ge 1) {
            $firstLabel = '[' + $headings[0].Groups[1].Value + ']'
            if ($headings[0].Groups[2].Success) { $firstLabel += ' - ' + $headings[0].Groups[2].Value }
            $values.changelog_first = $firstLabel
        }
        if ($headings.Count -ge 2) {
            $secondLabel = '[' + $headings[1].Groups[1].Value + ']'
            if ($headings[1].Groups[2].Success) { $secondLabel += ' - ' + $headings[1].Groups[2].Value }
            $values.changelog_second = $secondLabel
        }
        if ($headings.Count -lt 2) {
            $failures.Add("CHANGELOG.md: expected '## [Unreleased]' followed by '## [X.Y.Z] - YYYY-MM-DD', found $($headings.Count) '## [...]' heading(s).")
        } else {
            $first = $headings[0]
            $second = $headings[1]
            $changelogOk = $true
            if ($first.Groups[1].Value -ne 'Unreleased') {
                $failures.Add("CHANGELOG.md: first '## [...]' section must be [Unreleased] (found [$($first.Groups[1].Value)]).")
                $changelogOk = $false
            } elseif ($first.Groups[2].Success) {
                $failures.Add("CHANGELOG.md: [Unreleased] must not carry a release date.")
                $changelogOk = $false
            }
            if ($version) {
                if ($second.Groups[1].Value -ne $version) {
                    $failures.Add("CHANGELOG.md: section after [Unreleased] must be [$version] (found [$($second.Groups[1].Value)]).")
                    $changelogOk = $false
                }
                if (-not $second.Groups[2].Success) {
                    $failures.Add("CHANGELOG.md: released version [$version] must have a ' - YYYY-MM-DD' date.")
                    $changelogOk = $false
                } else {
                    $parsedDate = [datetime]::MinValue
                    if (-not [datetime]::TryParseExact($second.Groups[2].Value, 'yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture, [System.Globalization.DateTimeStyles]::None, [ref]$parsedDate)) {
                        $failures.Add("CHANGELOG.md: release date '$($second.Groups[2].Value)' must be a valid YYYY-MM-DD date.")
                        $changelogOk = $false
                    }
                }
            } else {
                $changelogOk = $false
            }
            if ($changelogOk) {
                $passes.Add("CHANGELOG.md: [Unreleased] followed by [$($second.Groups[1].Value)] - $($second.Groups[2].Value)")
            }
        }
    } catch {
        $failures.Add("CHANGELOG.md: $($_.Exception.Message)")
    }

    # Optional release tag validation
    if ($Tag) {
        $tagMatch = [regex]::Match($Tag, $tagPattern)
        if (-not $tagMatch.Success) {
            $failures.Add("Tag '$Tag' must look like vX.Y.Z or vX.Y.Z-<prerelease>.")
        } elseif ($version) {
            $tagBase = $tagMatch.Groups['base'].Value
            if ($tagBase -ne $version) {
                $failures.Add("Tag '$Tag' base version '$tagBase' does not match Source/System/GameVersion.h '$version'.")
            } else {
                $passes.Add("Tag $Tag base version matches Source/System/GameVersion.h ($version)")
            }
        }
    }

    $passArray = $passes.ToArray()
    $failArray = $failures.ToArray()
    return [pscustomobject]@{
        Passes = $passArray
        Failures = $failArray
        Values = $values
    }
}

function Get-GitCommitCount {
    try {
        $output = & git -C $repoRoot rev-list --count HEAD 2>$null
        if ($LASTEXITCODE -eq 0 -and $output) {
            return ([string]$output).Trim()
        }
    } catch {
        return $null
    }
    return $null
}

function Write-VersionShow {
    $result = Invoke-VersionCheck
    $values = $result.Values
    $rawVersion = $values.game_version

    Write-Output "Version (Source/System/GameVersion.h): $(if ($rawVersion) { $rawVersion } else { '<missing>' })"
    if ($rawVersion -and $rawVersion -match $strictVersionPattern) {
        $nextMajor = Get-NextVersion -Current $rawVersion -Part 'major'
        $nextMinor = Get-NextVersion -Current $rawVersion -Part 'minor'
        $nextPatch = Get-NextVersion -Current $rawVersion -Part 'patch'
        Write-Output "Next versions: major $nextMajor, minor $nextMinor, patch $nextPatch"
    } else {
        Write-Output 'Next versions: n/a (GameVersion.h is not strict X.Y.Z)'
    }
    Write-Output "Meson project version: $(if ($values.meson_version) { $values.meson_version } else { '<missing>' })"
    Write-Output "Android default versionName: $(if ($values.gradle_version) { $values.gradle_version } else { '<missing>' })"
    $commitCount = Get-GitCommitCount
    Write-Output "Android versionCode (git rev-list --count HEAD): $(if ($commitCount) { $commitCount } else { '<unavailable>' })"
    Write-Output "README version badge: $(if ($values.readme_badge) { $values.readme_badge } else { '<missing>' })"
    Write-Output "README version table: $(if ($values.readme_table_version) { $values.readme_table_version } else { '<missing>' }) (Meson $(if ($values.readme_table_meson) { $values.readme_table_meson } else { '<missing>' }))"
    Write-Output "README Android defaults: $(if ($values.readme_defaults_version) { $values.readme_defaults_version } else { '<missing>' }) / $(if ($values.readme_defaults_code) { $values.readme_defaults_code } else { '<missing>' })"
    Write-Output "README current version literal: $(if ($values.readme_current_version) { $values.readme_current_version } else { '<missing>' })"
    Write-Output "CHANGELOG first section: $(if ($values.changelog_first) { $values.changelog_first } else { '<missing>' })"
    Write-Output "CHANGELOG next release: $(if ($values.changelog_second) { $values.changelog_second } else { '<missing>' })"
    if ($result.Failures.Count -gt 0) {
        Write-Output "Sync status: DRIFT ($($result.Failures.Count) issue(s); run 'pwsh scripts/version.ps1 check' for details)"
    } else {
        Write-Output 'Sync status: OK'
    }
}

function Invoke-CheckCommand {
    param([string]$Tag)
    $result = Invoke-VersionCheck -Tag $Tag
    foreach ($pass in $result.Passes) {
        Write-Output "[OK] $pass"
    }
    foreach ($failure in $result.Failures) {
        Write-Output "[FAIL] $failure"
    }
    if ($result.Failures.Count -gt 0) {
        Write-Output "Version check failed with $($result.Failures.Count) error(s)."
        exit 1
    }
    Write-Output "Version check passed ($($result.Values.game_version))."
}

function Invoke-BumpOrRelease {
    param(
        [Parameter(Mandatory = $true)][ValidateSet('bump', 'release')][string]$Mode,
        [Parameter(Mandatory = $true)][string]$Target,
        [switch]$DryRun
    )
    $gameText = Read-TextFile -Path $gameVersionPath
    $current = Get-GameVersionFromText -Text $gameText -PathForMessage 'Source/System/GameVersion.h'
    Assert-StrictVersion -Value $current -Label 'Current c_VersionString'

    $newVersion = $null
    if ($Mode -eq 'bump') {
        $newVersion = Get-NextVersion -Current $current -Part $Target
    } else {
        $candidate = $Target.Trim()
        if ($candidate -notmatch $strictVersionPattern) {
            throw "release version '$candidate' must be strict X.Y.Z (no leading v, prerelease, or -dev suffix)."
        }
        if ((Compare-StrictVersions -Left $candidate -Right $current) -le 0) {
            throw "release version $candidate must be greater than current version $current."
        }
        $newVersion = $candidate
    }

    $changelogText = Read-TextFile -Path $changelogPath
    if (-not (Test-UnreleasedNonEmpty -Text $changelogText -PathForMessage 'CHANGELOG.md')) {
        throw "CHANGELOG.md [Unreleased] section is empty; add entries before running $Mode."
    }

    $date = (Get-Date).ToString('yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture)
    $mesonVersion = "$newVersion-dev"
    $plan = @(Get-VersionSyncPlan -Version $newVersion -MesonVersion $mesonVersion -PromoteChangelogDate $date)

    Write-Output "${Mode}: $current -> $newVersion (Meson project version $mesonVersion)"
    if ($DryRun) {
        Write-Output '[dry-run] No files modified.'
    }
    Invoke-SyncPlan -Operations $plan -DryRun:$DryRun

    if ($DryRun) {
        Write-Output '[dry-run] Would run version check after update.'
    } else {
        $result = Invoke-VersionCheck
        if ($result.Failures.Count -gt 0) {
            foreach ($failure in $result.Failures) {
                Write-Output "[FAIL] $failure"
            }
            throw "Post-update version check failed with $($result.Failures.Count) error(s)."
        }
        Write-Output "Post-update version check passed ($newVersion)."
    }
}

function Invoke-SetVersion {
    param(
        [Parameter(Mandatory = $true)][string]$Target,
        [bool]$WriteMesonRelease,
        [switch]$DryRun
    )
    $candidate = $Target.Trim()
    if ($candidate -notmatch $strictVersionPattern) {
        throw "set version '$candidate' must be strict X.Y.Z (no leading v, prerelease, or -dev suffix)."
    }
    $gameText = Read-TextFile -Path $gameVersionPath
    $current = Get-GameVersionFromText -Text $gameText -PathForMessage 'Source/System/GameVersion.h'
    $mesonVersion = if ($WriteMesonRelease) { $candidate } else { "$candidate-dev" }
    $modeLabel = if ($WriteMesonRelease) { 'release' } else { 'dev' }
    $plan = @(Get-VersionSyncPlan -Version $candidate -MesonVersion $mesonVersion)

    Write-Output "set: $current -> $candidate (Meson project version $mesonVersion, $modeLabel mode; CHANGELOG not modified)"
    if ($DryRun) {
        Write-Output '[dry-run] No files modified.'
    }
    Invoke-SyncPlan -Operations $plan -DryRun:$DryRun
}

try {
    if ($Tag -and $Command -ne 'check') {
        throw "-Tag is only supported by 'check'."
    }
    if ($Command -eq 'check' -and $PSBoundParameters.ContainsKey('Tag') -and [string]::IsNullOrWhiteSpace($Tag)) {
        throw "-Tag requires a version tag such as v7.1.0."
    }
    if ($MesonRelease -and $Command -ne 'set') {
        throw "-MesonRelease is only supported by 'set'."
    }
    if ($Command -in @('show', 'check') -and -not [string]::IsNullOrWhiteSpace($Argument)) {
        throw "'$Command' does not take a positional argument (got '$Argument')."
    }

    switch ($Command) {
        'show' {
            Write-VersionShow
        }
        'check' {
            Invoke-CheckCommand -Tag $Tag
        }
        'bump' {
            if ([string]::IsNullOrWhiteSpace($Argument)) { throw "Usage: pwsh scripts/version.ps1 bump major|minor|patch [-DryRun]" }
            $bumpPart = $Argument.ToLowerInvariant()
            if ($bumpPart -notin @('major', 'minor', 'patch')) { throw "bump requires major, minor, or patch (got '$Argument')." }
            Invoke-BumpOrRelease -Mode 'bump' -Target $bumpPart -DryRun:$DryRun
        }
        'release' {
            if ([string]::IsNullOrWhiteSpace($Argument)) { throw "Usage: pwsh scripts/version.ps1 release X.Y.Z [-DryRun]" }
            Invoke-BumpOrRelease -Mode 'release' -Target $Argument -DryRun:$DryRun
        }
        'set' {
            if ([string]::IsNullOrWhiteSpace($Argument)) { throw "Usage: pwsh scripts/version.ps1 set X.Y.Z [-MesonRelease] [-DryRun]" }
            Invoke-SetVersion -Target $Argument -WriteMesonRelease $MesonRelease.IsPresent -DryRun:$DryRun
        }
    }
} catch {
    [Console]::Error.WriteLine("ERROR: $($_.Exception.Message)")
    exit 1
}
