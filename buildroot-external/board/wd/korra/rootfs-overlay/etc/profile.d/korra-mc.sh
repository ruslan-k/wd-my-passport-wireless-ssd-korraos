# UTF-8 & terminal defaults for SSH sessions (Midnight Commander, etc.)
export LANG="${LANG:-C.UTF-8}"
export LC_ALL="${LC_ALL:-C.UTF-8}"
case "${TERM:-}" in
  ""|dumb) export TERM="xterm-256color" ;;
esac
