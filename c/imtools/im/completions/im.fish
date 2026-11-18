# Keep normal filename completion in every operand context.
function __im_context
    set -l words (commandline -opc)
    set -l arg
    for i in (seq 2 (count $words))
        if test -n "$arg"
            set arg
            continue
        end
        switch $words[$i]
            case --
                return 1
            case v view t tui config formats --formats help -h --help
                test $i -eq 2; and return 1
            case -j --threads
                set arg $words[$i]
            case -o --output --quality --effort
                contains -- "$words[2]" i info d diff; or set arg $words[$i]
            case --columns --cell --gap --background
                test "$words[2]" = sheet; and set arg $words[$i]
        end
    end
    test "$arg" = "$argv[1]"
end

function __im_verb
    set -l words (commandline -opc)
    contains -- "$words[2]" $argv
end

function __im_conversion
    not __im_verb i info d diff; and __im_context $argv
end

function __im_operations
    not __im_verb sheet; and __im_conversion $argv
end

function __im_sheet_option
    if not __im_verb sheet
        return 1
    end
    __im_context ""; or __im_context $argv
end

function __im_first_operand
    set -l words (commandline -opc)
    test (count $words) -eq 2; and contains -- $words[2] $argv
end

function __im_help_suffix
    set -l words (commandline -opc)
    test (count $words) -eq 2; or return 1
    switch $words[2]
        case help -h --help --
            return 1
        case i info v view t tui d diff sheet config formats --formats
            return 0
    end
    string match -q -- '-*' (commandline -ct); or return 1
    command im help "$words[2]" >/dev/null 2>&1
end

function __im_window_viewer
    set -l words (commandline -opc)
    contains -- "$words[2]" $argv; and not contains -- -- $words[3..-1]
end

function __im_output_formats
    string match -q '.*' -- (commandline -ct); or return 0
    command im formats --write 2>/dev/null | sed 's/^/./'
end

function __im_dither_methods
    set -l token (commandline -ct)
    test -n "$token"; or return 0
    string match -q -- "$token*" dither; or string match -q 'dither:*' -- "$token"; or return 0
    for method in (command im help dither 2>/dev/null | string replace -rf '^Dither methods (.*)$' '$1' | string split ' ')
        echo dither:$method
    end
end

function __im_brushes
    set -l fields (string replace -rf '^(stroke:(?:[^,]+,){6})[^,]*$' '$1' -- (commandline -ct))
    test -n "$fields"; or return 0
    for brush in (command im help stroke 2>/dev/null | string replace -rf '^Brushes (.*)$' '$1' | string lower | string split ' ')
        echo $fields$brush
    end
end

complete -c im -n '__fish_is_first_arg' -s h -l help -d 'Show usage or help for a topic'
complete -c im -n '__fish_is_first_arg' -a config -d 'Show settings file path'
complete -c im -n '__fish_is_first_arg' -a 'help' -d 'List help topics'
complete -c im -n '__im_first_operand help -h --help' -f -a '(command im help topics 2>/dev/null)' -d 'Help topic'
complete -c im -n __im_help_suffix -s h -l help -d 'Show help for this topic'
complete -c im -n '__im_verb config formats --formats' -f
complete -c im -n '__im_first_operand config' -a init -d 'Initialize the shared settings file'
complete -c im -n '__fish_is_first_arg' -a formats -d 'List available formats'
complete -c im -n '__im_first_operand formats --formats' -l read -d 'List readable extensions'
complete -c im -n '__im_first_operand formats --formats' -l write -d 'List writable extensions'
complete -c im -n '__im_window_viewer v view' -l handoff -d 'Signal that the window is ready'
complete -c im -n '__im_window_viewer v view tui' -l siblings -d 'Browse the folder around a single file'
complete -c im -n '__im_window_viewer v view t tui' -a '--' -d 'Treat following arguments as literal filenames'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -l formats -d 'List readable and writable formats'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -s V -l version -d 'Print version'
complete -c im -n '__im_context ""' -s j -l threads -x -d 'Worker threads' -a '1 2 4 8 16 32 64'
complete -c im -n '__im_context ""' -s v -l verbose -d 'Show sizes, timing and codecs'
complete -c im -n '__im_context ""' -a '--' -d 'Treat following arguments as literal filenames'
complete -c im -n '__im_conversion ""' -s o -l output -r -d 'Output file'
complete -c im -n '__im_conversion ""' -l quality -x -a '0 50 80 90 100' -d 'Encoding quality'
complete -c im -n '__im_conversion ""' -l effort -x -a '0 1 2 3 4 5 6 7 8 9' -d 'Backend-dependent effort'
complete -c im -n '__im_conversion ""' -l lossless -d 'Request lossless encoding'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a 'i info' -d 'Image information'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a 'v view' -d 'Window viewer'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a 't' -d 'Print terminal images'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a 'tui' -d 'Interactive terminal browser'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a 'd diff' -d 'Compare two images'
complete -c im -n '__im_context ""; and __fish_is_first_arg' -a sheet -d 'Make a contact sheet'
complete -c im -n '__im_operations ""' -a 'bw' -d 'Grayscale'
complete -c im -n '__im_operations ""' -a 'fh fv' -d 'Flip horizontally / vertically'
complete -c im -n '__im_operations ""' -a 'r90 r180 r270' -d 'Rotate clockwise'
complete -c im -n '__im_operations ""' -a 'll' -d 'Lossless encoding'
complete -c im -n '__im_operations ""' -a 'quantize:8 quantize:16 quantize:32 quantize:64 quantize:128 quantize:256' -d 'Reduce to at most N colors'
complete -c im -n '__im_operations ""' -a '(__im_dither_methods)' -d 'Map to a fixed palette'
complete -c im -n '__im_operations ""' -a '(__im_brushes)' -d 'Stroke brush'
complete -c im -n '__im_operations ""' -a '(__im_output_formats)' -d 'Output format'
complete -c im -n '__im_sheet_option --columns' -l columns -x -a '2 3 4 5 6 8' -d 'Maximum columns'
complete -c im -n '__im_sheet_option --cell' -l cell -x -a '80x60 160x120 240x180 320x240' -d 'Cell width and height'
complete -c im -n '__im_sheet_option --gap' -l gap -x -a '0 4 8 16' -d 'Space around each cell'
complete -c im -n '__im_sheet_option --background' -l background -x -a 'transparent FFFFFF 000000' -d 'Background color'
complete -c im -n '__im_context -j; or __im_context --threads' -f -a '1 2 4 8 16 32 64'
complete -c im -n '__im_context --quality' -f -a '0 50 80 90 100'
complete -c im -n '__im_context --effort' -f -a '0 1 2 3 4 5 6 7 8 9'
