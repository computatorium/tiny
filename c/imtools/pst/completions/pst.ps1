# Dot-source this file from your PowerShell profile.

Register-ArgumentCompleter -Native -CommandName pst, pst.exe -ScriptBlock {
    param($wordToComplete, $commandAst, $cursorPosition)

    $cur = $wordToComplete.Trim('"', "'")
    $results = New-Object System.Collections.Generic.List[System.Management.Automation.CompletionResult]
    $formats = 'png', 'jpg', 'jpeg', 'webp', 'jxl', 'avif', 'heic', 'heif', 'tiff', 'tif',
        'bmp', 'gif', 'ppm', 'pgm', 'pam', 'pbm', 'qoi', 'tga', 'ico', 'icns', 'psd', 'hdr', 'exr', 'jp2', 'j2k'

    function Add-Candidate($text, $tip) {
        if (-not $text.StartsWith($cur, [StringComparison]::OrdinalIgnoreCase)) { return }
        $completion = $text
        if ($text -match '[\s;,(){}$`''"&|<>@#]') {
            $completion = "'" + $text.Replace("'", "''") + "'"
        }
        $results.Add([System.Management.Automation.CompletionResult]::new(
            $completion, $text, 'ParameterValue', $tip))
    }

    function Add-HelpTopics($top) {
        try {
            $exe = Get-Command pst -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($exe) {
                foreach ($topic in @(& $exe.Source help topics 2>$null)) {
                    if ($topic -and (-not $top -or $topic -cnotin 'help', 'config', 'record', 'im')) {
                        Add-Candidate $topic "help for $topic"
                    }
                }
            }
        }
        catch { }
    }

    $prior = @($commandAst.CommandElements | Select-Object -Skip 1 |
        Where-Object { $_.Extent.EndOffset -lt $cursorPosition } |
        ForEach-Object { $_.Extent.Text.Trim('"', "'") })

    if ($prior.Count -gt 0 -and $prior[0] -cin 'help', '--help', '-h') {
        if ($prior.Count -eq 1) { Add-HelpTopics $false }
        return $results
    }

    if ($prior.Count -gt 0 -and $prior[0] -ceq '--formats') { return $results }
    $record = $prior.Count -gt 0 -and $prior[0] -ceq 'record'
    if ($record) { $prior = @($prior | Select-Object -Skip 1) }
    $positional = 0
    $want = ''
    $ended = $false
    foreach ($w in $prior) {
        if ($want) { $want = ''; continue }
        if ($ended) { $positional++; continue }
        if ($w -eq '--') { $ended = $true }
        elseif ($w -eq '-' -or $w -like '-.*' -or $w -notlike '-*') { $positional++ }
        elseif ($record -and $w -cin '--fps', '--duration') { $want = $w }
        elseif (-not $record -and $w -ceq '--delay') { $want = 'd' }
        elseif (-not $record -and $w -ceq '--quality') { $want = 'q' }
        elseif ($w -like '--*') { }
        elseif (-not $record -and $w -cmatch '^-[^dq]*([dq])$') { $want = $Matches[1] }
    }

    if ($want) {
        if ($want -ceq '--fps') {
            foreach ($fps in '24', '30', '60', '120') { Add-Candidate $fps 'frames per second' }
        }
        if ($want -eq 'q') {
            Add-Candidate '90' 'built-in default'
            Add-Candidate '100' 'lossless for jxl and avif'
        }
        return $results
    }

    if ((-not $ended) -and $cur -like '-*' -and $cur -notlike '-.*') {
        if ($record -and $cur -clike '--fps=*') {
            foreach ($fps in '24', '30', '60', '120') { Add-Candidate "--fps=$fps" 'frames per second' }
            return $results
        }
        if ((-not $record) -and $cur -clike '--quality=*') {
            Add-Candidate '--quality=90' 'built-in default'
            Add-Candidate '--quality=100' 'lossless for jxl and avif'
            return $results
        }
        $options = @(
            @('-c', 'include the pointer'), @('--cursor', 'include the pointer'),
            @('-s', 'suppress success messages'), @('--silent', 'suppress success messages'),
            @('-h', 'show help'), @('--help', 'show help'))
        if ($record) {
            $options += @(@('--fps', 'frames per second'), @('--duration', 'stop after this interval'),
                @('--stop-stdin', 'stop on input or EOF'), @('--', 'end options'))
        } else {
            $options += @(
                @('-d', 'wait before capture (fractions accepted)'), @('--delay', 'wait before capture (fractions accepted)'),
                @('-q', 'quality from 1 to 100'), @('--quality', 'quality from 1 to 100'),
                @('-i', 'print backend, displays, clipboard, encoders'), @('--info', 'print backend, displays, clipboard, encoders'),
                @('--formats', 'list installed screenshot writers'),
                @('-l', 'list screens and windows'), @('--list', 'list screens and windows'),
                @('-p', 'print a pixel color and copy its hex value'), @('--pick-color', 'print a pixel color and copy its hex value'),
                @('--no-copy', 'with -p, print the color without copying it'),
                @('--copy', 'also copy the screenshot as PNG'),
                @('-v', 'report backend, matched window, encoder'), @('--verbose', 'report backend, matched window, encoder'),
                @('-V', 'print the version'), @('--version', 'print the version'), @('--', 'end options'))
        }
        foreach ($o in $options) {
            if ($o[0].StartsWith($cur, [StringComparison]::Ordinal)) { Add-Candidate $o[0] $o[1] }
        }
        if ($record -or $cur -ne '-') { return $results }
    }

    if (-not $record -and $prior.Count -eq 0) {
        Add-Candidate 'help' 'show help for a topic'
        Add-Candidate 'config' 'print the settings path'
        Add-Candidate 'record' 'record screen video'
        Add-HelpTopics $true
    }

    if ($positional -eq 0) {
        Add-Candidate ':' 'all screens'
        Add-Candidate '.' 'focused window'
        Add-Candidate '@' 'pick a region or window'
        try {
            $exe = Get-Command pst -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($exe) {
                foreach ($line in @(& $exe.Source -l 2>$null)) {
                    if ($line -match '^(:\d+)\s+(\S+)') {
                        Add-Candidate $Matches[1] "screen $($Matches[2])"
                    }
                    elseif ($line -match '^(\d+)\s+(\S+)\s+(.+)$') {
                        $id = $Matches[1]
                        $geometry = $Matches[2]
                        $title = $Matches[3]
                        Add-Candidate $id "$geometry $title"
                        Add-Candidate $title "window $id"
                    }
                }
            }
        }
        catch { }
    }

    if ($positional -le 1 -and $record) { Add-Candidate '.mp4' 'timestamped MP4' }
    if ($positional -le 1 -and -not $record) {
        Add-Candidate '-' 'write to standard output'
        Add-Candidate 'im' 'open in im'
        Add-Candidate '+' 'copy to the clipboard'
        foreach ($ext in $formats) {
            Add-Candidate "-.$ext" "$ext on standard output"
            Add-Candidate "+.$ext" "$ext on the clipboard"
            Add-Candidate ".$ext" "auto-named $ext file"
        }
    }
    if ($positional -le 1 -and $cur -notlike ':*') {
        $cut = [Math]::Max($cur.LastIndexOf('/'), $cur.LastIndexOf('\')) + 1
        $dirText = $cur.Substring(0, $cut)
        $leaf = $cur.Substring($cut)
        $dirPath = if ($dirText) { $dirText } else { '.' }
        $extensions = if ($record) { 'mp4' } else { $formats }
        foreach ($item in @(Get-ChildItem -LiteralPath $dirPath -ErrorAction SilentlyContinue)) {
            if (-not $item.Name.StartsWith($leaf, [StringComparison]::OrdinalIgnoreCase)) { continue }
            if ($item.PSIsContainer) { Add-Candidate ($dirText + $item.Name + '/') 'directory' }
            elseif ($extensions -contains $item.Extension.TrimStart('.')) { Add-Candidate ($dirText + $item.Name) 'file' }
        }
    }

    $results
}
