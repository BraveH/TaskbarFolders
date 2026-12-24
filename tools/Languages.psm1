# Reads what the app says in other languages (languages\*.json; README.md there says what is in one) and what
# it says at all, for New-Words.ps1 and Test-Languages.ps1.
#requires -Version 7
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not ('TbfSettings.Plurals' -as [type])) { Add-Type -Path (Join-Path $root 'editor\Plurals.cs') }

# In the order they are put in, and "Open" is not "open".
function New-Texts { [Collections.Specialized.OrderedDictionary]::new([StringComparer]::Ordinal) }

# What is to be filled in, each once.
function Get-Holes([string]$text) { @([regex]::Matches($text, '\{\d\}').Value | Sort-Object -Unique) -join ' ' }

# What is wrong with one text, if anything.
function Get-Trouble([string]$english, [string]$said, $plurals) {
    if ($said -cmatch '[\p{Cc}-[\n]]') { return 'has a control character in it' }
    if (($said -replace '\{\d\}') -match '[{}]') { return 'has a { or } that is not one of {0}, {1}' }
    # In a menu, the letter after a _ is the one that Alt and it choose.
    if ($said.Contains('_') -and -not $english.Contains('_')) { return 'has a _, and the English has none' }
    if (-not $english.Contains('|')) {
        if ($said.Contains('|')) { return 'has a |, which only texts that are counted have' }
        if ((Get-Holes $english) -ne (Get-Holes $said)) { return "fills in `"$(Get-Holes $said)`", and the English `"$(Get-Holes $english)`"" }
        return
    }
    if (-not $plurals) { return }
    $forms = $said.Split('|')
    if ($forms.Count -ne $plurals.Forms) { return "has $($forms.Count) forms with | between them, and nplurals says $($plurals.Forms)" }
    for ($form = 0; $form -lt $forms.Count; $form++) {
        $holes = Get-Holes $forms[$form]
        if ($holes -eq (Get-Holes $english)) { continue }
        if (('{0} ' + $holes).Trim() -ne (Get-Holes $english)) { return "form $form fills in `"$holes`", and the English `"$(Get-Holes $english)`"" }
        # "one item" can do without its number, unless the form is also for 21.
        $numbers = @(0..200 | Where-Object { $plurals.Of($_) -eq $form })
        if ($numbers.Count -gt 1) { return "form $form leaves out {0}, but is for $($numbers[0..2] -join ', ') and so on" }
    }
}

# One language's file, and what is wrong with it: Errors, each with the text it is about if it is about one.
function Read-Language([string]$path) {
    $language = [pscustomobject]@{
        Code = [IO.Path]::GetFileNameWithoutExtension($path); Name = ''; RightToLeft = $false; Plurals = $null; Dates = ''
        Panel = New-Texts; Settings = New-Texts; Errors = [Collections.Generic.List[object]]::new()
    }
    $wrong = { param($what, $about) $language.Errors.Add([pscustomobject]@{ What = $what; About = $about }) }
    if ($language.Code -cnotmatch '^[a-z]{2,3}(-[A-Z][a-z]{3})?(-([A-Z]{2}|\d{3}))?$') {
        & $wrong 'the file is named for its language: de.json, or pt-BR.json and zh-Hant.json where one language is written in several ways'
    }
    try { $json = [Text.Json.JsonDocument]::Parse([IO.File]::ReadAllText($path)) }
    catch {
        & $wrong "it is not JSON: $($_.Exception.InnerException.Message ?? $_.Exception.Message)"
        return $language
    }
    $parts = @{}
    if ($json.RootElement.ValueKind -ne 'Object') { & $wrong 'it is not JSON of the right shape'; return $language }
    foreach ($part in $json.RootElement.EnumerateObject()) {
        if ($part.Name -cnotin 'name', 'rightToLeft', 'plurals', 'dates', 'panel', 'settings') { & $wrong "there is no such thing as `"$($part.Name)`"" }
        else { $parts[$part.Name] = $part.Value }
    }
    if ($parts.name.ValueKind -eq 'String' -and $parts.name.GetString().Trim()) { $language.Name = $parts.name.GetString() }
    else { & $wrong '"name" is the language''s own name for itself: "Deutsch"' }
    if ($parts.rightToLeft.ValueKind -in 'True', 'False') { $language.RightToLeft = $parts.rightToLeft.GetBoolean() }
    else { & $wrong '"rightToLeft" is true for a language written from right to left, and false for the others' }
    if ($parts.plurals.ValueKind -eq 'String') {
        try { $language.Plurals = [TbfSettings.Plurals]::new($parts.plurals.GetString()) }
        catch { & $wrong "`"plurals`": $($_.Exception.InnerException.Message ?? $_.Exception.Message)" }
    }
    else { & $wrong '"plurals" says which form a number takes: "nplurals=2; plural=(n != 1);"' }
    if ($parts.dates) {
        $known = $parts.dates.ValueKind -eq 'String' -and
            [Globalization.CultureInfo]::GetCultures('SpecificCultures').Name -ccontains $parts.dates.GetString()
        if ($known) { $language.Dates = $parts.dates.GetString() }
        else { & $wrong '"dates" names a language and a country whose dates to use: "ar-EG"' }
    }
    foreach ($part in 'panel', 'settings') {
        if ($parts[$part].ValueKind -ne 'Object') { & $wrong "`"$part`" has its texts, each as ""English"": ""translation"""; continue }
        $texts = $language.$part
        foreach ($text in $parts[$part].EnumerateObject()) {
            if ($texts.Contains($text.Name)) { & $wrong "$part, `"$($text.Name)`": is there twice" $text.Name; continue }
            if ($text.Value.ValueKind -ne 'String') { & $wrong "$part, `"$($text.Name)`": is not a text" $text.Name; continue }
            $said = $text.Value.GetString()
            $texts.Add($text.Name, $said)
            if ($said -eq '' -or $said -ceq $text.Name) { continue }  # not translated yet
            if ($trouble = Get-Trouble $text.Name $said $language.Plurals) { & $wrong "$part, `"$($text.Name)`": $trouble" $text.Name }
        }
    }
    $language
}

# What the panel says, and the settings window, in the order it is written in the source: what goes through one
# of the functions that translate, and what en.json lists and is still written somewhere. A text that reaches
# those functions by another way (T(it), with `it` from a table) is put into en.json by hand.
function Find-Texts {
    $known = Read-Language (Join-Path $root 'languages\en.json')
    $found = @{ Panel = New-Texts; Settings = New-Texts }
    $string = '"((?:[^"\\\r\n]|\\.)+)"'
    $plain = { param($text)
        [regex]::Replace($text, '\\(?:[ux]([0-9A-Fa-f]{4})|(.))', { param($escaped)
            $code, $sign = $escaped.Groups[1].Value, $escaped.Groups[2].Value
            $code ? [string][char][Convert]::ToInt32($code, 16) : $sign -ceq 'n' ? "`n" : $sign
        })
    }
    $look = { param($part, $file, $says)
        $source = [IO.File]::ReadAllText($file)
        $said = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($call in $says) {
            foreach ($match in [regex]::Matches($source, $call)) {
                foreach ($text in $match.Groups[1].Captures.Value) { [void]$said.Add((& $plain $text)) }
            }
        }
        $written = [IO.Path]::GetExtension($file) -eq '.xaml' ? "l:T '([^']+)'" : $string
        foreach ($match in [regex]::Matches($source, $written)) {
            $text = & $plain $match.Groups[1].Value
            if (($said.Contains($text) -or $known.$part.Contains($text)) -and -not $found[$part].Contains($text)) { $found[$part].Add($text, $text) }
        }
    }
    foreach ($file in Get-ChildItem (Join-Path $root 'src') -Recurse -Filter *.cpp | Where-Object Directory -NotLike '*\loader' | Sort-Object FullName) {
        & $look Panel $file.FullName "(?:Say|Count)\((?:[\w.!]+ \? )?L$string"
    }
    & $look Settings (Join-Path $root 'editor\MainWindow.xaml') "l:T '([^']+)'"
    $calls = 'T|Count|Section|Caption|Card|ShowToast|Fault|Offer|Action|Switch|Share|Stepper|Field|Choice|Text(?!\((?:group,|path\.))'
    foreach ($file in Get-ChildItem (Join-Path $root 'editor') -Filter *.cs | Sort-Object Name) {
        & $look Settings $file.FullName "(?<![\w.])(?:$calls)\((?:[\w.]+(?:\(\w*\))?, )?$string", "\bWords\($string", "\bEntry\(""\w+"", ""[^""]+"", $string",
            "Segments\([\w.]+, ""\w+"", new\[\] \{ (?:$string(?:, )?)+ \}"
    }
    $found
}

Export-ModuleMember -Function Read-Language, Find-Texts, New-Texts
