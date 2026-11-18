function __pst_pos
    set -l toks (commandline -opc)
    set -e toks[1]
    if test "$toks[1]" = --formats
        echo help
        return
    end
    if contains -- "$toks[1]" help --help -h
        if test (count $toks) -eq 1
            echo topic
        else
            echo help
        end
        return
    end
    set -l record 0
    if test "$toks[1]" = record
        set -e toks[1]
        set record 1
    end
    set -l n 0
    set -l skip 0
    set -l ended 0
    for t in $toks
        if test $skip -eq 1
            set skip 0
            continue
        end
        if test $ended -eq 1
            set n (math $n + 1)
            continue
        end
        switch $t
            case --
                set ended 1
            case - '-.*'
                set n (math $n + 1)
            case --delay --quality
                test $record -eq 0; and set skip 1
            case --fps --duration
                test $record -eq 1; and set skip 1
            case '--*'
            case '-*'
                if test $record -eq 0; and string match -rq -- '^-[^dq]*[dq]$' $t
                    set skip 1
                end
            case '*'
                set n (math $n + 1)
        end
    end
    if test $skip -eq 1
        echo value
    else
        echo $n
    end
end

function __pst_record
    set -l words (commandline -opc)
    test "$words[2]" = record
end

function __pst_capture
    not __pst_record; and not contains -- (__pst_pos) topic help
end

function __pst_window_word
    test (__pst_pos) = 0
end

function __pst_dest_word
    set -l p (__pst_pos)
    test "$p" = 0 -o "$p" = 1
end

function __pst_topics
    if test "$argv[1]" = top
        command pst help topics 2>/dev/null | string match -vr '^(help|config|record|im)$'
    else
        command pst help topics 2>/dev/null
    end
end

function __pst_windows
    command -sq pst; or return
    command pst -l 2>/dev/null | while read -l line
        set -l m (string match -r -- '^(:\d+)\s+(\S+)' $line)
        if test (count $m) -eq 3
            printf '%s\t%s\n' $m[2] "screen $m[3]"
            continue
        end
        set m (string match -r -- '^(\d+)\s+(\S+)\s+(.+)$' $line)
        if test (count $m) -eq 4
            printf '%s\t%s %s\n' $m[2] $m[3] $m[4]
            printf '%s\twindow %s\n' $m[4] $m[2]
        end
    end
end

function __pst_files
    set -l tok (commandline -ct)
    string match -q -- ':*' $tok; and return
    set -l extensions (string join '|' (__pst_formats))
    __pst_record; and set extensions mp4
    __fish_complete_path $tok | string match -ri -- "^.*/(?:\t.*)?\$|^.*\.(?:$extensions)(?:\t.*)?\$"
end

function __pst_formats
    printf '%s\n' png jpg jpeg webp jxl avif heic heif tiff tif bmp gif ppm pgm pam pbm qoi tga ico icns psd hdr exr jp2 j2k
end

complete -c pst -f

complete -c pst -n __pst_capture -s c -l cursor -d 'include the pointer'
complete -c pst -n __pst_capture -s d -l delay -x -d 'wait before capture (fractions accepted)'
complete -c pst -n __pst_capture -s q -l quality -x -a '90 100' -d 'quality from 1 to 100'
complete -c pst -n __pst_capture -s i -l info -d 'print backend, displays, clipboard, encoders'
complete -c pst -n __pst_capture -l formats -d 'list installed screenshot writers'
complete -c pst -n __pst_capture -s l -l list -d 'list screens and windows'
complete -c pst -n __pst_capture -s p -l pick-color -d 'print a pixel color and copy its hex value'
complete -c pst -n __pst_capture -l no-copy -d 'with -p, print the color without copying it'
complete -c pst -n __pst_capture -l copy -d 'also copy the screenshot as PNG'
complete -c pst -n __pst_capture -s s -l silent -d 'suppress success messages'
complete -c pst -n __pst_capture -s v -l verbose -d 'report backend, matched window, encoder'
complete -c pst -n __pst_capture -s h -l help -d 'show help'
complete -c pst -n __pst_capture -s V -l version -d 'print the version'
complete -c pst -n __pst_record -s c -l cursor -d 'include the pointer'
complete -c pst -n __pst_record -s s -l silent -d 'suppress the saved path'
complete -c pst -n __pst_record -s h -l help -d 'show recording help'
complete -c pst -n __pst_record -l fps -x -a '24 30 60 120' -d 'frames per second'
complete -c pst -n __pst_record -l duration -x -d 'stop after this many seconds'
complete -c pst -n __pst_record -l stop-stdin -d 'stop on input or EOF'

complete -c pst -n 'test (count (commandline -opc)) -eq 1' -a help -d 'show help for a topic'
complete -c pst -n 'test (count (commandline -opc)) -eq 1' -a config -d 'print the settings path'
complete -c pst -n 'test (count (commandline -opc)) -eq 1' -a record -d 'record screen video'
complete -c pst -n 'test (count (commandline -opc)) -eq 1' -a '(__pst_topics top)' -d 'help topic'
complete -c pst -n 'test (__pst_pos) = topic' -a '(__pst_topics topic)'

complete -c pst -n __pst_window_word -a ':' -d 'all screens'
complete -c pst -n __pst_window_word -a '.' -d 'focused window'
complete -c pst -n __pst_window_word -a '@' -d 'pick a region or window'
complete -c pst -n __pst_window_word -a '(__pst_windows)'

function __pst_image_dest
    not __pst_record; and __pst_dest_word
end
complete -c pst -n __pst_image_dest -a im -d 'open in im'
complete -c pst -n __pst_image_dest -a '-' -d 'write to standard output'
complete -c pst -n __pst_image_dest -a '+' -d 'copy to the clipboard'
complete -c pst -n '__pst_record; and __pst_dest_word' -a .mp4 -d 'timestamped MP4'
for ext in (__pst_formats)
    complete -c pst -n __pst_image_dest -a "-.$ext" -d "$ext on standard output"
    complete -c pst -n __pst_image_dest -a "+.$ext" -d "$ext on the clipboard"
    complete -c pst -n __pst_image_dest -a ".$ext" -d "auto-named $ext file"
end
complete -c pst -n __pst_dest_word -a '(__pst_files)'
