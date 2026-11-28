# on tty1 the okOS home screen is the session; other consoles get a normal shell
if [ "$(tty)" = /dev/tty1 ] && [ -z "$OKOS_NO_HOME" ]; then exec okos-session; fi
[ -f ~/.bashrc ] && . ~/.bashrc
case "$(tty)" in /dev/tty[2-6]) PS1='\[\033[1;31m\]\u\[\033[0m\]@\[\033[1;36m\]\h\[\033[0m\] \[\033[33m\]\w\[\033[0m\] \$ ' ;; esac
