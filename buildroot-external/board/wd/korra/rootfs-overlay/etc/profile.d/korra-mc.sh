# UTF-8 & terminal defaults for SSH sessions (Midnight Commander, etc.)
export LANG="C.UTF-8"
export LC_ALL="C.UTF-8"
_korra_t="${TERM:-}"
if [ -z "$_korra_t" ] || [ "$_korra_t" = "dumb" ] || [ ! -r "/usr/share/terminfo/$(printf '%.1s' "$_korra_t")/$_korra_t" ]; then
  export TERM="xterm-256color"
fi
unset _korra_t
