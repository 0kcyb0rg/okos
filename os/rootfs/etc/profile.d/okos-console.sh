# okOS text console (tty2-6): the m5x7 font and the current theme's colours
case "$(tty)" in /dev/tty[2-6])
    setfont /usr/share/okos/m5x7-2x.psf 2>/dev/null
    t=$(cat "$HOME/.config/okos/theme" 2>/dev/null || echo 1)
    name=$(sed -n "$((t + 1))p" /usr/share/okos/console/order.txt 2>/dev/null)
    [ -n "$name" ] && [ -f "/usr/share/okos/console/$name.vtrgb" ] && sudo -n setvtrgb "/usr/share/okos/console/$name.vtrgb" 2>/dev/null
    printf '\033[0;37;40m\033[2J\033[H'
    printf '\033[1;31m  okOS console\033[0m   \033[2mAlt+F1 goes back to the home screen\033[0m\n\n'
    ;;
esac
