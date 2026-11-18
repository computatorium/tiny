# Bash splits colons and equals signs, so recover the full argument from COMP_LINE.

__pst_tokenize() {
  local line=${COMP_LINE:0:COMP_POINT} i c q= intok=
  __pst_toks=()
  __pst_cur=
  for ((i = 0; i < ${#line}; i++)); do
    c=${line:i:1}
    if [[ -z $q && ( $c == ' ' || $c == $'\t' ) ]]; then
      if [[ -n $intok ]]; then
        case $__pst_cur in
          \"*\" | \'*\') __pst_cur=${__pst_cur:1:${#__pst_cur}-2} ;;
        esac
        __pst_toks[${#__pst_toks[@]}]=$__pst_cur
      fi
      __pst_cur= intok=
      continue
    fi
    intok=1
    __pst_cur=$__pst_cur$c
    if [[ $q == \' ]]; then
      [[ $c == \' ]] && q=
    elif [[ $c == \\ ]]; then
      i=$((i + 1))
      __pst_cur=$__pst_cur${line:i:1}
    elif [[ -n $q ]]; then
      [[ $c == "$q" ]] && q=
    elif [[ $c == \' || $c == \" ]]; then
      q=$c
    fi
  done
  __pst_toks=("${__pst_toks[@]:1}")
}

__pst_takes_arg() {
  # Record which short option consumes the next word.
  local t=$1 i c
  case $t in
    --delay) __pst_want=d; return 0 ;;
    --quality) __pst_want=q; return 0 ;;
    --* | - | -.*) return 1 ;;
  esac
  for ((i = 1; i < ${#t}; i++)); do
    c=${t:i:1}
    case $c in
      d | q)
        if ((i == ${#t} - 1)); then __pst_want=$c; return 0; fi
        return 1 ;;
    esac
  done
  return 1
}

__pst_add() {
  local cand=$1 q
  if [[ -n $__pst_quoted ]]; then q=$cand; else printf -v q %q "$cand"; fi
  [[ $q == "$__pst_cmp"* ]] || return 0
  q=${q:${#__pst_pre}}
  [[ -n $q ]] && COMPREPLY[${#COMPREPLY[@]}]=$q
}

__pst_dest() {
  local s f ext u=$__pst_unq
  if [[ -n $record ]]; then
    __pst_add .mp4
  else
    for s in im - +; do __pst_add "$s"; done
    for ext in "${formats[@]}"; do
      for s in ".$ext" "-.$ext" "+.$ext"; do __pst_add "$s"; done
    done
  fi
  while IFS= read -r f; do
    [[ -n $f ]] && __pst_add "$f"
  done < <(compgen -d -S / -- "$u" 2>/dev/null)
  while IFS= read -r f; do
    [[ -d $f ]] && continue
    if [[ -n $record ]]; then
      [[ $f == *.[mM][pP]4 ]] && __pst_add "$f"
    else
      for ext in "${formats[@]}"; do
        [[ $f == *."$ext" ]] && __pst_add "$f"
      done
    fi
  done < <(compgen -f -- "$u" 2>/dev/null)
}

__pst_window() {
  local s l
  for s in : . @; do
    [[ $s == "$__pst_unq"* ]] && __pst_add "$s"
  done
  command -v pst >/dev/null 2>&1 || return 0
  while IFS= read -r l; do
    [[ -n $l ]] && __pst_add "$l"
  done < <(pst -l 2>/dev/null | awk '
    /^:[0-9]+[ \t]/ { print $1; next }
    /^[0-9]+[ \t]/ {
      print $1
      t = $0
      sub(/^[^ \t]+[ \t]+[^ \t]+[ \t]+/, "", t)
      if (t != $0 && t != "") print t
    }')
}

__pst_help_topics() {
  local topic
  while IFS= read -r topic; do
    case $topic in
      '') continue ;;
      help | config | record | im) [[ $1 == top ]] && continue ;;
    esac
    __pst_add "$topic"
  done < <(command pst help topics 2>/dev/null)
}

_pst() {
  local t nopos=0 want= endopts= cur record=
  local -a formats=(png jpg jpeg webp jxl avif heic heif tiff tif bmp gif ppm pgm pam pbm qoi tga ico icns psd hdr exr jp2 j2k)
  local __pst_toks __pst_cur __pst_want __pst_quoted= __pst_unq __pst_cmp __pst_pre=
  COMPREPLY=()
  __pst_tokenize
  cur=$__pst_cur

  case $cur in
    \"* | \'*)
      __pst_quoted=1
      __pst_unq=${cur:1}
      __pst_unq=${__pst_unq%"${cur:0:1}"}
      __pst_cmp=$__pst_unq ;;
    *) __pst_unq=${cur//\\/}; __pst_cmp=$cur ;;
  esac
  case $COMP_WORDBREAKS in
    *:*) __pst_pre=${__pst_cmp%"${__pst_cmp##*:}"} ;;
  esac

  case ${__pst_toks[0]-} in
    help | --help | -h)
      [[ ${#__pst_toks[@]} -eq 1 ]] && __pst_help_topics topic
      return 0 ;;
    --formats)
      return 0 ;;
    record)
      record=1
      __pst_toks=("${__pst_toks[@]:1}") ;;
  esac

  for t in "${__pst_toks[@]}"; do
    if [[ -n $want ]]; then want=; continue; fi
    if [[ -n $endopts ]]; then nopos=$((nopos + 1)); continue; fi
    case $t in
      --) endopts=1 ;;
      --fps | --duration) [[ -n $record ]] && want=$t ;;
      - | -.* | [!-]* | '') nopos=$((nopos + 1)) ;;
      *) if [[ -z $record ]] && __pst_takes_arg "$t"; then want=$__pst_want; fi ;;
    esac
  done

  if [[ -n $want ]]; then
    if [[ $want == q ]]; then
      for t in 90 100; do __pst_add "$t"; done
    elif [[ $want == --fps ]]; then
      for t in 24 30 60 120; do __pst_add "$t"; done
    fi
    return 0
  fi

  if [[ -z $endopts && $__pst_unq == -* && $__pst_unq != -.* ]]; then
    local opts
    if [[ -n $record ]]; then
      if [[ $__pst_unq == --fps=* ]]; then
        [[ $COMP_WORDBREAKS == *=* ]] && __pst_pre=--fps=
        for t in 24 30 60 120; do __pst_add "--fps=$t"; done
      else
        for t in -c -s -h --cursor --silent --help --fps --duration --stop-stdin --; do __pst_add "$t"; done
      fi
      return 0
    elif [[ $__pst_unq == --quality=* ]]; then
      [[ $COMP_WORDBREAKS == *=* ]] && __pst_pre=--quality=
      for t in 90 100; do __pst_add "--quality=$t"; done
      return 0
    elif [[ $__pst_unq == --* ]]; then
      opts="--cursor --delay --quality --info --formats --list --pick-color --no-copy --copy --silent --verbose --help --version --"
    else
      opts="-c -d -q -i -l -p -s -v -V -h --cursor --delay --quality --info --formats --list --pick-color --no-copy --copy --silent --verbose --help --version --"
    fi
    for t in $opts; do
      __pst_add "$t"
    done
    # A lone dash can also start a stdout destination.
    [[ $__pst_unq == - ]] || return 0
  fi

  if [[ -z $record && ${#__pst_toks[@]} -eq 0 ]]; then
    __pst_add help
    __pst_add config
    __pst_add record
    __pst_help_topics top
  fi
  case $nopos in
    0) __pst_window; __pst_dest ;;
    1) __pst_dest ;;
  esac

  # Newer Bash versions can suppress the space after a directory match.
  if [[ ${#COMPREPLY[@]} -eq 1 && ${COMPREPLY[0]} == */ ]] && type compopt >/dev/null 2>&1; then
    compopt -o nospace
  fi
  return 0
}

complete -F _pst pst
