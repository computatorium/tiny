# bash completion for im; unmatched words fall back to normal file completion.
_im() {
    local cur=${COMP_WORDS[COMP_CWORD]} words inspect= sheet=
    COMPREPLY=()
    if (( COMP_CWORD > 1 )); then
        case "${COMP_WORDS[1]}" in
            help|-h|--help)
                if (( COMP_CWORD == 2 )); then
                    words=$(command im help topics 2>/dev/null)
                    COMPREPLY=( $(compgen -W "$words" -- "$cur") )
                fi
                return 0 ;;
            config|formats|--formats)
                if (( COMP_CWORD == 2 )); then
                    words='-h --help --read --write'
                    [[ ${COMP_WORDS[1]} == config ]] && words='-h --help init'
                    COMPREPLY=( $(compgen -W "$words" -- "$cur") )
                fi
                if type compopt >/dev/null 2>&1; then
                    compopt +o default +o bashdefault
                fi
                return 0 ;;
            i|info|d|diff) inspect=1 ;;
            sheet) sheet=1 ;;
        esac
    fi
    local i arg= viewer=
    for ((i=1; i<COMP_CWORD; i++)); do
        if [[ -n $arg ]]; then arg=; continue; fi
        case "${COMP_WORDS[i]}" in
            --) return ;;
            v|view|t|tui) (( i == 1 )) && viewer=${COMP_WORDS[i]} ;;
            -j|--threads) [[ -z $viewer ]] && arg=${COMP_WORDS[i]} ;;
            -o|--output|--quality|--effort) [[ -z $viewer && -z $inspect ]] && arg=${COMP_WORDS[i]} ;;
            --columns|--cell|--gap|--background) [[ -n $sheet ]] && arg=${COMP_WORDS[i]} ;;
        esac
    done
    if [[ -n $viewer ]]; then
        words='--'
        [[ $viewer != t ]] && words="$words --siblings"
        [[ $viewer == v || $viewer == view ]] && words="$words --handoff"
        (( COMP_CWORD == 2 )) && words="$words -h --help"
        [[ $cur == -* ]] && COMPREPLY=( $(compgen -W "$words" -- "$cur") )
        return 0
    fi
    local help=
    if (( COMP_CWORD == 2 )) && [[ $cur == -* && ( '-h' == "$cur"* || '--help' == "$cur"* ) ]] &&
        command im help "${COMP_WORDS[1]}" >/dev/null 2>&1; then
        help='-h --help'
    fi
    local typed=${COMP_LINE:0:COMP_POINT} prefix=
    typed=${typed##*[[:space:]]}
    if [[ -z $viewer && $typed == --*=* ]]; then
        case ${typed%%=*} in
            --threads) arg=--threads ;;
            --quality|--effort) [[ -z $inspect ]] && arg=${typed%%=*} ;;
            --columns|--cell|--gap|--background) [[ -n $sheet ]] && arg=${typed%%=*} ;;
        esac
        if [[ $arg == "${typed%%=*}" ]]; then
            cur=${typed#*=}
            [[ $COMP_WORDBREAKS == *=* ]] || prefix=${typed%%=*}=
        fi
    fi
    if [[ -n $arg ]]; then
        case "$arg" in
            -o|--output) words= ;;
            -j|--threads) words='1 2 4 8 16 32 64' ;;
            --effort) words='0 1 2 3 4 5 6 7 8 9' ;;
            --quality) words='0 50 80 90 100' ;;
            --columns) words='2 3 4 5 6 8' ;;
            --cell) words='80x60 160x120 240x180 320x240' ;;
            --gap) words='0 4 8 16' ;;
            --background) words='transparent FFFFFF 000000' ;;
        esac
        COMPREPLY=( $(compgen -P "$prefix" -W "$help $words" -- "$cur") )
        return
    fi
    if [[ $cur == -* ]]; then
        words="$help -j --threads -v --verbose --"
        [[ -z $inspect ]] && words="$words -o --output --quality --effort --lossless"
        [[ -n $sheet ]] && words="$words --columns --cell --gap --background"
        (( COMP_CWORD == 1 )) && words="-h --help --formats -V --version $words"
    else
        [[ -z $inspect && -z $sheet ]] || return 0
        words='bw fh fv ll r90 r180 r270'
        (( COMP_CWORD == 1 )) && words="i info v view t tui d diff sheet config formats help $words"
        # Bash treats the colon as a word break even though im expects one operand.
        local operation= values= fields=
        if [[ -n $typed && ( quantize == "$typed"* || $typed == quantize:* ) ]]; then
            operation=quantize
            values='8 16 32 64 128 256'
        elif [[ -n $typed && ( dither == "$typed"* || $typed == dither:* ) ]]; then
            operation=dither
            values=$(command im help dither 2>/dev/null | sed -n 's/^Dither methods //p')
        elif [[ $typed == stroke:*,*,*,*,*,*,* && $typed != stroke:*,*,*,*,*,*,*,* ]]; then
            operation=stroke
            fields=${typed#stroke:}
            fields=${fields%,*},
            values=$(command im help stroke 2>/dev/null | sed -n 's/^Brushes //p' | tr '[:upper:]' '[:lower:]')
        fi
        if [[ -n $operation ]]; then
            local value candidate
            for value in $values; do
                candidate=$operation:$fields$value
                [[ $candidate == "$typed"* ]] || continue
                if [[ $typed == *:* && $COMP_WORDBREAKS == *:* ]]; then
                    COMPREPLY+=("$fields$value")
                else
                    words="$words $candidate"
                fi
            done
            (( ${#COMPREPLY[@]} )) && return 0
        fi
        if [[ $cur == .* ]]; then
            words="$words $(command im formats --write 2>/dev/null | sed 's/^/./')"
        fi
    fi
    # With no prefix, leave Tab to file completion.
    [[ -n $cur ]] && COMPREPLY=( $(compgen -W "$words" -- "$cur") )
    return 0
}
complete -o default -o bashdefault -F _im im
