# Apply KorraOS timezone in interactive shells
[ -r /etc/TZ ] && export TZ="$(cat /etc/TZ)"
