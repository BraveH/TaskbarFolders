# Says what is wrong in the languages' files, and what is not translated yet. Needs PowerShell 7 and nothing else.
#
#   .\Test-Languages.ps1             all of them
#   .\Test-Languages.ps1 de          one
#   .\Test-Languages.ps1 -Update     after the app's own texts have changed: lists the new ones in every file,
#                                    as "" where there is no translation, and takes out those that are gone
#
# Ends with 1 if something is wrong. A text without a translation is not: it is said in English.
param([string[]]$Code, [switch]$Update)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
Import-Module (Join-Path $PSScriptRoot 'Languages.psm1') -Force
$complete = 'en', 'ar'  # kept so with every change to the app; the others may lag behind it
$directory = Join-Path $root 'languages'
$texts = Find-Texts

if ($Update) {
    $options = [Text.Json.JsonWriterOptions]@{ Indented = $true; Encoder = [Text.Encodings.Web.JavaScriptEncoder]::UnsafeRelaxedJsonEscaping }
    foreach ($file in Get-ChildItem $directory -Filter *.json) {
        $language = Read-Language $file.FullName
        if ($language.Errors.Where({ -not $_.About })) { "$($file.Name): left alone, it has errors"; continue }
        $json = [Text.Json.JsonDocument]::Parse([IO.File]::ReadAllText($file.FullName)).RootElement
        $stream = [IO.MemoryStream]::new()
        $writer = [Text.Json.Utf8JsonWriter]::new($stream, $options)
        $writer.WriteStartObject()
        foreach ($part in $json.EnumerateObject()) { if ($part.Name -cnotin 'panel', 'settings') { $part.WriteTo($writer) } }
        foreach ($part in 'panel', 'settings') {
            $writer.WriteStartObject($part)
            foreach ($english in $texts.$part.Keys) {
                $said = if ($language.Code -ceq 'en') { $english } else { [string]$language.$part[[object]$english] }
                $writer.WriteString([string]$english, $said)
            }
            $writer.WriteEndObject()
            foreach ($english in $language.$part.Keys) {
                if ($texts.$part.Contains($english) -or $language.$part[[object]$english] -eq '') { continue }
                "$($file.Name): took out ""$english"": ""$($language.$part[[object]$english])"""
            }
        }
        $writer.WriteEndObject()
        $writer.Dispose()
        [IO.File]::WriteAllText($file.FullName, [Text.Encoding]::UTF8.GetString($stream.ToArray()) + [Environment]::NewLine)
    }
}

if ($env:GITHUB_ACTIONS) { [Console]::OutputEncoding = [Text.Encoding]::UTF8 }
$failed = $false
$total = $texts.Panel.Count + $texts.Settings.Count
$files = Get-ChildItem $directory -Filter *.json | Where-Object { -not $Code -or $_.BaseName -in $Code }
if (-not $files) { throw "there is no languages\$($Code -join '.json, ').json" }
foreach ($file in $files) {
    $language = Read-Language $file.FullName
    $wrong = [Collections.Generic.List[object]]::new($language.Errors)
    $missing = [Collections.Generic.List[string]]::new()
    $english = 0
    foreach ($part in 'panel', 'settings') {
        foreach ($text in $language.$part.Keys) {
            if (-not $texts.$part.Contains($text)) {
                $wrong.Add([pscustomobject]@{ What = "$part, ""$text"": the app does not say this. Only what is right of the : is translated"; About = $text })
            }
            elseif ($language.$part[[object]$text] -ceq $text) { $english++ }
        }
        foreach ($text in $texts.$part.Keys) { if (-not $language.$part[[object]$text]) { $missing.Add("$part, ""$text""") } }
    }
    if ($language.Code -ceq 'en') {
        if ($english -ne $total) { $wrong.Add([pscustomobject]@{ What = 'is not the list of what the app says. Run tools\Test-Languages.ps1 -Update'; About = $null }) }
    }
    elseif ($missing -and $language.Code -cin $complete) {
        $wrong.Add([pscustomobject]@{ What = 'is kept complete, and has texts without a translation'; About = $null })
    }

    $forms = $language.Plurals ? ", $($language.Plurals.Forms) form$($language.Plurals.Forms -eq 1 ? '' : 's') for what is counted" : ''
    "$($file.Name): $($language.Name), $($language.RightToLeft ? 'right to left' : 'left to right')$forms; $($total - $missing.Count) of $total texts"
    foreach ($trouble in $wrong) {
        $failed = $true
        "  WRONG  $($trouble.What.Replace("`n", '\n'))"
        if ($env:GITHUB_ACTIONS) {  # beside the line, where the change is looked at
            $at = 1
            if ($trouble.About) {
                $line, $there = 0, -not $trouble.What.StartsWith('settings')
                foreach ($written in [IO.File]::ReadLines($file.FullName)) {
                    $line++
                    if ($written.Contains('"settings": {')) { $there = $true }
                    if ($there -and $written.Contains(($trouble.About.Replace('\', '\\').Replace('"', '\"').Replace("`n", '\n')) + '"')) { $at = $line; break }
                }
            }
            "::error file=languages/$($file.Name),line=$at::$($trouble.What.Replace('%', '%25').Replace("`n", '%0A'))"
        }
    }
    foreach ($text in $missing) { "  to do  $($text.Replace("`n", '\n'))" }
    if ($english -and $language.Code -cne 'en') { "  note   $english are the same as the English" }
    $windows = try { [Globalization.CultureInfo]::GetCultureInfo($language.Code) } catch { $null }
    if ($windows -and $windows.TextInfo.IsRightToLeft -ne $language.RightToLeft) {
        "  note   Windows has $($windows.EnglishName) $($windows.TextInfo.IsRightToLeft ? 'from right to left' : 'from left to right')"
    }
}
exit ($failed ? 1 : 0)
