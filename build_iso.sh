#!/bin/bash
# Builds okOS: a bootable live ISO (BIOS + UEFI) whose whole interface is the ArchiveTV UI.
#   sudo ./build_iso.sh            # everything, into ./out/okos-<version>.iso
#   sudo ./build_iso.sh apps       # just the programs (ArchiveTV, okos-home) and theme assets
# Runs on Ubuntu 24.04 (x86-64) as root. Needs internet access to archive.ubuntu.com.
# Work files go to $WORK (default /var/tmp/okos-build).
set -euo pipefail
VERSION=0.15.0
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-/var/tmp/okos-build}
OUT=${OUT:-$HERE/out}
KVER=${KVER:-6.8.0-151-generic}
MIRROR=${MIRROR:-http://archive.ubuntu.com/ubuntu}
FF=$WORK/ffmin
ROOT=$WORK/rootfs
ISO=$WORK/iso
mkdir -p "$WORK" "$OUT"
say() { printf '\n\033[1;35m== %s\033[0m\n' "$*"; }

host_deps() {
    say "build tools"
    apt-get install -y --no-install-recommends debootstrap squashfs-tools xorriso grub-pc-bin grub-efi-amd64-bin grub-common \
        mtools gcc make nasm pkg-config libdrm-dev libasound2-dev zlib1g-dev libgnutls28-dev libvterm-dev git libwebkit2gtk-4.1-dev libgtk-3-dev cmake libgl-dev libegl-dev libpng-dev python3-fonttools dpkg-dev imagemagick python3 >/dev/null
}

ffmpeg_min() {
    [ -f "$FF/lib/libavcodec.a" ] && return
    say "a small static FFmpeg (the decoders archive.org and radio stations need, https + HLS)"
    grep -q '^Types: deb deb-src' /etc/apt/sources.list.d/ubuntu.sources || { sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources; apt-get update -qq; }
    mkdir -p "$WORK/ffsrc"; cd "$WORK/ffsrc"
    [ -d ffmpeg-6.1.1 ] || { apt-get source --download-only ffmpeg; tar xf ffmpeg_6.1.1.orig.tar.xz; }
    cd ffmpeg-6.1.1
    ./configure --prefix="$FF" --disable-everything --disable-programs --disable-doc --disable-autodetect \
        --enable-network --enable-gnutls --enable-protocol=file,http,https,tcp,tls,hls,crypto,httpproxy,data \
        --enable-static --disable-shared --disable-avdevice --disable-avfilter --disable-swscale --disable-postproc \
        --enable-pthreads --enable-zlib --enable-x86asm \
        --enable-decoder=h264,hevc,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,h263,h263p,mpeg1video,mpeg2video,theora,vp3,vp6,vp6f,vp8,vp9,flv,wmv1,wmv2,wmv3,vc1,mjpeg,cinepak,svq1,svq3,indeo3,aac,aac_latm,aac_fixed,mp3,mp3float,mp2,mp2float,mp1,ac3,eac3,vorbis,opus,flac,alac,pcm_s16le,pcm_s16be,pcm_u8,pcm_s24le,pcm_f32le,adpcm_ima_wav,adpcm_ms,wmav1,wmav2,amrnb \
        --enable-demuxer=mov,matroska,ogg,avi,mpegps,mpegts,flv,mp3,aac,wav,asf,flac,h264,m4v,mpegvideo,amr,hls,adts,latm,loas,pls \
        --enable-parser=h264,hevc,mpeg4video,mpegvideo,aac,aac_latm,mpegaudio,ac3,vorbis,opus,vp3,vp8,vp9,flac,h263,vc1,mjpeg \
        --extra-cflags="-O2 -mtune=core2" >/dev/null
    make -j"$(nproc)" >/dev/null && make install >/dev/null
}

apps() {
    say "programs"
    "$HERE/apps/archivetv/src/build_linux.sh" "$FF"
    "$HERE/shell/build.sh" "$FF"
    "$HERE/apps/radio/src/build_linux.sh" "$FF"
    "$HERE/apps/store/src/build_linux.sh" "$FF"
    "$HERE/apps/pixel/src/build_linux.sh" "$FF"
    "$HERE/apps/files/src/build_linux.sh" "$FF"
    "$HERE/apps/notes/src/build_linux.sh" "$FF"
    "$HERE/apps/books/src/build_linux.sh" "$FF"
    "$HERE/apps/terminal/src/build_linux.sh" "$FF"
    "$HERE/apps/games/src/build_linux.sh" "$FF"
    "$HERE/apps/browser/src/build_linux.sh"
    "$HERE/tools/build_cores.sh" "$WORK"
    say "theme assets (from THEMES[] in libatv/ui.c)"
    A=$WORK/assets; mkdir -p "$A/grub"
    python3 "$HERE/tools/themes.py" "$HERE/libatv" "$A"
    python3 -c "import json;print('\n'.join(t['name'].lower().replace(' ','-') for t in json.load(open('$A/themes.json'))['themes']))" > "$A/console/order.txt"
    gcc -O1 -DHOST -I"$HERE/libatv" -o "$WORK/render_boot" "$HERE/tools/render_boot.c" "$HERE/libatv/ui.c" -w
    ATV_SPRITES="$HERE/assets/sprites" "$WORK/render_boot" 1280 768 1 "$A/grub"
    convert "$A/grub/background.ppm" "PNG24:$A/grub/background.png"; convert "$A/grub/select_c.ppm" -scale 8x8 "PNG24:$A/grub/select_c.png"; rm -f "${A:?}"/grub/*.ppm
    for p in nw n ne w e sw s se; do cp "$A/grub/select_c.png" "$A/grub/select_$p.png"; done
    grub-mkfont -s 52 -o "$A/grub/m5x7.pf2" "$A/m5x7-4x.bdf"
    . "$A/grub/colors.txt"
    BG=$(python3 -c "import json;print(json.load(open('$A/themes.json'))['themes'][1]['bg1'])")
    sed -e "s/@MENU_X@/$MENU_X/g; s/@MENU_Y@/$MENU_Y/g; s/@MENU_W@/$MENU_W/g; s/@MENU_H@/$((MENU_H - 30))/g; s/@BAR_Y@/$((MENU_Y + MENU_H - 12))/g" \
        -e "s/@TEXT@/$TEXT/g; s/@HITEXT@/$HITEXT/g; s/@ACCENT@/$ACCENT/g; s/@BG@/$BG/g" "$HERE/os/grub/theme.txt.in" > "$A/grub/theme.txt"
    O=$HERE/apps/archivetv/overlays
    [ -f "$O/scanv_1280x768.ovl" ] || python3 "$HERE/tools/make_overlay.py" "$O/scanv.ovl" 1280 768 "$O/scanv_1280x768.ovl"
}

rootfs() {
    [ -f "$ROOT/.packages-done" ] && return
    say "Ubuntu 24.04 base"
    [ -d "$ROOT/usr" ] || debootstrap --variant=minbase --components=main,universe noble "$ROOT" "$MIRROR"
    mounts
    cat > "$ROOT/etc/apt/sources.list.d/ubuntu.sources" <<EOF
Types: deb
URIs: $MIRROR/
Suites: noble noble-updates noble-backports
Components: main restricted universe multiverse
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg

Types: deb
URIs: http://security.ubuntu.com/ubuntu/
Suites: noble-security
Components: main restricted universe multiverse
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
    : > "$ROOT/etc/apt/sources.list"
    printf '#!/bin/sh\nexit 101\n' > "$ROOT/usr/sbin/policy-rc.d"; chmod +x "$ROOT/usr/sbin/policy-rc.d"
    say "packages"
    chroot "$ROOT" apt-get update
    DEBIAN_FRONTEND=noninteractive chroot "$ROOT" apt-get install -y --no-install-recommends $(grep -v '^#' "$HERE/os/packages.txt" | sed "s/6.8.0-151-generic/$KVER/" | xargs)
    chroot "$ROOT" apt-get clean
    touch "$ROOT/.packages-done"
}
mounts() {
    mountpoint -q "$ROOT/proc" && return
    mount --bind /dev "$ROOT/dev"; mount --bind /dev/pts "$ROOT/dev/pts"; mount -t proc proc "$ROOT/proc"; mount -t sysfs sys "$ROOT/sys"
}
umounts() { for m in sys proc dev/pts dev; do umount -l "$ROOT/$m" 2>/dev/null || true; done; }

configure() {
    say "okOS"
    mounts
    # packages added to os/packages.txt since the rootfs was made
    MISSING=""
    for p in $(grep -v '^#' "$HERE/os/packages.txt" | grep -v '^linux-' | xargs); do
        chroot "$ROOT" dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "ok installed" || MISSING="$MISSING $p"
    done
    if [ -n "$MISSING" ]; then
        say "adding packages:$MISSING"
        chroot "$ROOT" apt-get update
        DEBIAN_FRONTEND=noninteractive chroot "$ROOT" apt-get install -y --no-install-recommends $MISSING
        chroot "$ROOT" apt-get clean
    fi
    cp -a "$HERE/os/rootfs/." "$ROOT/"
    chmod 440 "$ROOT/etc/sudoers.d/okos"
    # the user (casper's live session uses the same name)
    if ! chroot "$ROOT" id okos >/dev/null 2>&1; then
        chroot "$ROOT" useradd -m -u 1000 -s /bin/bash -c okOS -G sudo,video,audio,input,render,netdev,plugdev okos 2>/dev/null \
            || chroot "$ROOT" useradd -m -u 1000 -s /bin/bash -c okOS -G sudo,video,audio,input okos
        echo 'okos:okos' | chroot "$ROOT" chpasswd
    fi
    for g in render netdev plugdev; do chroot "$ROOT" getent group $g >/dev/null && chroot "$ROOT" usermod -aG $g okos; done
    install -o 1000 -g 1000 -m 644 "$ROOT/etc/skel-okos/.bash_profile" "$ROOT/home/okos/.bash_profile"
    mkdir -p "$ROOT/home/okos/Apps" "$ROOT/home/okos/.config/okos"; chroot "$ROOT" chown -R okos:okos /home/okos
    # programs + data
    install -m 755 "$HERE/shell/build/okos-home" "$ROOT/usr/bin/okos-home"
    install -m 755 "$HERE/apps/terminal/build/okos-term" "$ROOT/usr/bin/okos-term"
    install -m 755 "$HERE/apps/browser/build/okos-browser" "$ROOT/usr/bin/okos-browser"
    D=$ROOT/opt/okos/apps/ArchiveTV; rm -rf "$D"; mkdir -p "$D/overlays" "$D/music"
    S=$HERE/apps/archivetv
    install -m 755 "$S/build/archivetv" "$S/launch.sh" "$D/"
    cp -r "$S/config.json" "$S/icon.png" "$S/icon_tile.png" "$S/guide.txt" "$S/channels.txt" "$S/cacert.pem" "$S/README.txt" "$S/sfx" "$D/"
    cp "$S/music/music.ogg" "$S/music/music.txt" "$D/music/"
    cp "$S/overlays/effects.txt" "$S/overlays/scanv.ovl" "$S/overlays/scanv_1280x768.ovl" "$D/overlays/"
    # Radio and the Store
    for app in radio store pixel files notes books; do
        D=$ROOT/opt/okos/apps/$(sed -n 's/.*"label"[^"]*"\([^"]*\)".*/\1/p' "$HERE/apps/$app/config.json"); rm -rf "$D"; mkdir -p "$D"
        install -m 755 "$HERE/apps/$app/build/$app" "$HERE/apps/$app/launch.sh" "$D/"
        cp -r "$HERE/apps/$app/config.json" "$S/sfx" "$D/"
        for f in icon.png stations.m3u catalog.txt; do [ -f "$HERE/apps/$app/$f" ] && cp "$HERE/apps/$app/$f" "$D/"; done
    done
    # Games, with its emulator cores
    D=$ROOT/opt/okos/apps/Games; rm -rf "$D"; mkdir -p "$D/cores"
    install -m 755 "$HERE/apps/games/build/games" "$HERE/apps/games/launch.sh" "$D/"
    cp -r "$HERE/apps/games/config.json" "$S/sfx" "$D/"
    install -m 644 "$HERE"/apps/games/build/cores/*_libretro.so "$HERE"/apps/games/cores/*.opt "$D/cores/"
    [ -d "$HERE/apps/games/build/cores/PPSSPP" ] && cp -r "$HERE/apps/games/build/cores/PPSSPP" "$D/cores/"
    mkdir -p "$D/demos"; cp "$HERE"/apps/games/demos/* "$D/demos/"
    # Terminal, Claude and Web (they run in okos-term)
    for app in terminal claude web; do
        D=$ROOT/opt/okos/apps/$(sed -n 's/.*"label"[^"]*"\([^"]*\)".*/\1/p' "$HERE/apps/$app/config.json"); rm -rf "$D"; mkdir -p "$D"
        install -m 755 "$HERE/apps/$app/launch.sh" "$D/"; cp "$HERE/apps/$app/config.json" "$D/"
    done
    mkdir -p "$ROOT/usr/share/fonts/okos" "$ROOT/usr/share/okos/foot"
    rm -f "$ROOT/usr/share/fonts/okos/m5x7-term.bdf"; cp "$WORK/assets/m5x7-term.ttf" "$ROOT/usr/share/fonts/okos/"
    cp "$WORK/assets/foot/"*.ini "$ROOT/usr/share/okos/foot/"
    chroot "$ROOT" fc-cache -f >/dev/null 2>&1 || true
    mkdir -p "$ROOT/usr/share/okos/store" "$ROOT/etc/okos" "$ROOT/usr/share/okos/sprites"
    cp "$HERE"/assets/sprites/*.spr "$ROOT/usr/share/okos/sprites/"
    cp "$HERE/store/catalog.txt" "$ROOT/usr/share/okos/store/catalog.txt"
    [ -f "$ROOT/etc/okos/store.url" ] || echo "https://okcyborg.com/okos/catalog.txt" > "$ROOT/etc/okos/store.url"
    A=$WORK/assets; U=$ROOT/usr/share/okos; mkdir -p "$U"
    cp -r "$S/sfx" "$A/console" "$A/themes.json" "$A/m5x7-2x.psf" "$U/"
    # system bits
    echo okos > "$ROOT/etc/hostname"; printf '127.0.0.1 localhost\n127.0.1.1 okos\n' > "$ROOT/etc/hosts"
    ln -sf /usr/share/zoneinfo/America/Los_Angeles "$ROOT/etc/localtime"; echo America/Los_Angeles > "$ROOT/etc/timezone"
    cat > "$ROOT/etc/os-release" <<EOF
PRETTY_NAME="okOS $VERSION"
NAME="okOS"
VERSION_ID="$VERSION"
VERSION="$VERSION (Ubuntu 24.04 base)"
ID=okos
ID_LIKE="ubuntu debian"
HOME_URL="https://okcyborg.com"
UBUNTU_CODENAME=noble
VERSION_CODENAME=noble
EOF
    echo "$VERSION" > "$U/version"   # okOS's own version (os-release can be swapped by Ubuntu's base-files)
    for f in etc/os-release usr/lib/os-release; do   # keep Ubuntu's updates from replacing okOS's os-release
        chroot "$ROOT" dpkg-divert --local --no-rename --divert "/$f.ubuntu" --add "/$f" >/dev/null 2>&1 || true
    done
    [ "$ROOT/etc/os-release" -ef "$ROOT/usr/lib/os-release" ] || cp --remove-destination "$ROOT/etc/os-release" "$ROOT/usr/lib/os-release"
    chmod -R a+rX "$ROOT/opt/okos" "$ROOT/usr/share/okos"
    chroot "$ROOT" systemctl enable getty@tty1.service getty@tty2.service NetworkManager.service systemd-timesyncd.service okos-splash.service >/dev/null 2>&1 || true
    chroot "$ROOT" systemctl enable okos-zram.service >/dev/null 2>&1 || true
    # a quicker, quieter boot: nothing here needs these (updates are Settings' job, and the log lives in memory)
    chroot "$ROOT" systemctl disable motd-news.timer dpkg-db-backup.timer e2scrub_all.timer e2scrub_reap.service apt-daily.timer apt-daily-upgrade.timer NetworkManager-wait-online.service >/dev/null 2>&1 || true
    chroot "$ROOT" systemctl mask apt-daily.service apt-daily-upgrade.service ldconfig.service >/dev/null 2>&1 || true   # apt runs ldconfig itself
    chroot "$ROOT" systemctl disable console-setup.service >/dev/null 2>&1 || true   # okOS sets its own console font
    # remote login is installed but off until it's turned on in Settings (with a fresh password)
    chroot "$ROOT" systemctl disable ssh.service ssh.socket >/dev/null 2>&1 || true
    rm -f "$ROOT"/etc/ssh/ssh_host_*
    chroot "$ROOT" systemctl mask systemd-networkd-wait-online.service NetworkManager-wait-online.service apt-daily.timer apt-daily-upgrade.timer >/dev/null 2>&1 || true
    # boot quietly: no kernel/console chatter on the screen we draw on
    printf 'kernel.printk = 3 3 3 3\n' > "$ROOT/etc/sysctl.d/20-okos-quiet.conf"
    rm -f "$ROOT/usr/sbin/policy-rc.d"
    prune
}

prune() {
    say "trimming"
    rm -rf "$ROOT"/usr/share/doc/* "$ROOT"/usr/share/man/* "$ROOT"/usr/share/info/* "$ROOT"/var/lib/apt/lists/* "$ROOT"/var/cache/apt/*.bin
    find "$ROOT/usr/share/locale" -mindepth 1 -maxdepth 1 ! -name 'en*' ! -name 'locale.alias' -exec rm -rf {} + 2>/dev/null || true
    M=$ROOT/lib/modules/$KVER/kernel
    # GPUs this machine class will never have, datacenter networking, and other big unused drivers
    rm -rf "$M/drivers/gpu/drm/amd" "$M/drivers/gpu/drm/nouveau" "$M/drivers/gpu/drm/radeon" "$M/drivers/gpu/drm/xe" \
           "$M/drivers/infiniband" "$M/drivers/net/ethernet/mellanox" "$M/drivers/net/ethernet/chelsio" "$M/drivers/net/ethernet/qlogic" \
           "$M/drivers/net/ethernet/broadcom/bnx2x" "$M/drivers/net/ethernet/intel/ice" "$M/drivers/net/ethernet/intel/i40e" \
           "$M/drivers/scsi/qla2xxx" "$M/drivers/scsi/lpfc" "$M/drivers/scsi/mpt3sas" "$M/drivers/scsi/megaraid" \
           "$M/drivers/media/pci" "$M/drivers/media/dvb-frontends" "$M/drivers/media/tuners" "$M/drivers/staging" "$M/sound/soc" \
           "$M/drivers/net/wireless/mediatek/mt76/mt7996" "$M/drivers/net/wireless/ath/ath12k" "$M/drivers/net/wireless/ath/ath11k" "$M/drivers/net/wireless/ath/ath10k"
    chroot "$ROOT" depmod -a "$KVER"
    # Wi-Fi firmware: keep what fits a 2009-2020 laptop or a USB dongle
    F=$ROOT/lib/firmware
    find "$F" -name 'iwlwifi-*' \( -name '*-so-*' -o -name '*-gl-*' -o -name '*-ma-*' -o -name '*-ty-*' -o -name '*-bz-*' -o -name '*-sc-*' \) -delete 2>/dev/null || true
    rm -rf "$F/intel/ipu" "$F/intel/vsc" "$F/intel/ibt-"* 2>/dev/null || true
}

image() {
    say "initramfs (casper live boot)"
    mounts
    chroot "$ROOT" update-initramfs -c -k "$KVER" 2>/dev/null || chroot "$ROOT" update-initramfs -u -k "$KVER"
    rm -rf "$ISO"; mkdir -p "$ISO/casper" "$ISO/boot/grub/themes/okos" "$ISO/.disk"
    cp "$ROOT/boot/vmlinuz-$KVER" "$ISO/casper/vmlinuz"
    cp "$ROOT/boot/initrd.img-$KVER" "$ISO/casper/initrd"
    umounts
    say "squashfs"
    rm -f "$ISO/casper/filesystem.squashfs"
    mksquashfs "$ROOT" "$ISO/casper/filesystem.squashfs" -comp xz -Xbcj x86 -b 1M -noappend -e boot -e .packages-done -e etc/skel-okos >/dev/null
    du -sx --block-size=1 "$ROOT" | cut -f1 > "$ISO/casper/filesystem.size"
    echo "okOS $VERSION - Release amd64 ($(date +%Y%m%d))" > "$ISO/.disk/info"
    cp "$HERE/os/grub/grub.cfg" "$ISO/boot/grub/grub.cfg"
    cp "$WORK/assets/grub/"{background.png,select_*.png,m5x7.pf2,theme.txt} "$ISO/boot/grub/themes/okos/"
    say "ISO"
    grub-mkrescue -o "$OUT/okos-$VERSION.iso" "$ISO" -- -volid OKOS 2>&1 | tail -1
    ls -la "$OUT/okos-$VERSION.iso"
}

# the update bundle: everything okOS puts on top of Ubuntu, for okos-update on installed systems
bundle() {
    say "update bundle"
    B=$WORK/bundle; rm -rf "$B"; mkdir -p "$B/root"
    ( cd "$ROOT"
      { echo opt/okos; echo usr/share/okos; echo usr/share/fonts/okos; echo usr/bin/okos-home; echo usr/bin/okos-term; echo usr/bin/okos-browser; echo etc/os-release; echo usr/lib/os-release
        ( cd "$HERE/os/rootfs" && find . \( -type f -o -type l \) ! -path './etc/skel-okos/*' ! -path './etc/casper.conf' | sed 's|^\./||' ); } \
      | while read -r f; do [ -e "$f" ] || [ -L "$f" ] && echo "$f"; done | tar -cf - -T - ) | tar -xf - -C "$B/root"
    grep -v '^#' "$HERE/os/packages.txt" | tr ' ' '\n' | grep -v '^$' > "$B/packages.txt"
    echo "$VERSION" > "$B/version.txt"
    cat > "$B/post.sh" <<'POST'
chmod 440 /etc/sudoers.d/okos 2>/dev/null
chmod -R a+rX /opt/okos /usr/share/okos 2>/dev/null
systemctl daemon-reload
systemctl enable getty@tty1.service getty@tty2.service NetworkManager.service systemd-timesyncd.service >/dev/null 2>&1
fc-cache -f >/dev/null 2>&1
echo 2000 > /sys/module/block/parameters/events_dfl_poll_msecs 2>/dev/null
# 0.13.1: compressed memory, fewer writes to the card, a quicker boot
systemctl enable --now okos-zram.service >/dev/null 2>&1
sysctl -q --system >/dev/null 2>&1
systemctl restart systemd-journald >/dev/null 2>&1
systemctl disable --now motd-news.timer dpkg-db-backup.timer e2scrub_all.timer e2scrub_reap.service apt-daily.timer apt-daily-upgrade.timer NetworkManager-wait-online.service >/dev/null 2>&1
systemctl mask apt-daily.service apt-daily-upgrade.service ldconfig.service >/dev/null 2>&1
systemctl disable console-setup.service >/dev/null 2>&1
# okOS's os-release, kept safe from Ubuntu's base-files updates
for f in etc/os-release usr/lib/os-release; do
    dpkg-divert --local --no-rename --divert "/$f.ubuntu" --add "/$f" >/dev/null 2>&1
    [ -f "$(dirname "$0")/root/$f" ] && cp --remove-destination "$(dirname "$0")/root/$f" "/$f"
done
POST
    F=okos-update-$VERSION.tar.gz
    tar -czf "$OUT/$F" -C "$B" --owner=0 --group=0 root packages.txt version.txt post.sh
    S=$(sha256sum "$OUT/$F" | cut -d' ' -f1); Z=$(stat -c %s "$OUT/$F")
    ( cd "$OUT" && sha256sum "$F" > "$F.sha256" )
    printf 'version %s\nfile %s\nsha256 %s\nsize %s\n' "$VERSION" "$F" "$S" "$Z" > "$OUT/latest.txt"
    ls -la "$OUT/$F"
}

[ "${1:-all}" = apps ] || trap umounts EXIT
case "${1:-all}" in
    apps) host_deps; ffmpeg_min; apps ;;
    image) configure; image; bundle ;;
    bundle) bundle ;;
    all) host_deps; ffmpeg_min; apps; rootfs; configure; image; bundle ;;
    *) echo "usage: $0 [all|apps|image|bundle]"; exit 2 ;;
esac
