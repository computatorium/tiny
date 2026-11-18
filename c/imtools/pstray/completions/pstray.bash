_pstray() {
    COMPREPLY=()
    if (( COMP_CWORD == 1 )); then
        COMPREPLY=( $(compgen -W 'config help -h --help -V --version' -- "${COMP_WORDS[1]}") )
    fi
    return 0
}
complete -F _pstray pstray
