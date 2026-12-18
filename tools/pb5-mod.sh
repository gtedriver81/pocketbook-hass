#!/bin/sh
# SD-Mod für PocketBooks mit Firmware 5.x (getestet: PB631, U631.5.20.1527)
#
# Damit hassframe das WLAN zwischen den Abrufen ganz ausschalten kann:
#  - die Sync-Dienste der Firmware (Dropbox, PocketBook Cloud, Send-to-PocketBook, Store-Push,
#    Update-Prüfung …) werden stillgelegt: ihre Verweise in /ebrmain/bin zeigen auf ein Skript,
#    das sofort endet;
#  - die Netzsuche (net_configurator) startet nicht, solange hassframe.app läuft und das WLAN
#    absichtlich aus ist (/tmp/hassframe_funk_aus). Sonst startet sie wie immer.
# Geändert werden nur Symlinks auf Partition 2 (/ebrmain, ext2). Die Programme selbst liegen
# unverändert im cramfs.img. "restore" stellt den Originalzustand wieder her.
#
# Aufruf (die microSD-Karte des PocketBooks im PC):
#   sudo tools/pb5-mod.sh status|install|restore [/dev/sdX2 | Einhängepunkt]
# Ohne Angabe sucht das Skript eine eingehängte /ebrmain-Partition.
set -eu

SERVICES="dropbox_sync download_device_parameters.app menca_sync.app pbcloud_sync.app obreeysocial.app send_to_pb.app pbpn_broker.app checkupdate"

die() { echo "Fehler: $*" >&2; exit 1; }
cmd=${1:-}
target=${2:-}
case $cmd in status|install|restore) ;; *) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;; esac
[ "$(id -u)" = 0 ] || [ "$cmd" = status ] || die "bitte mit sudo aufrufen"

is_ebrmain() { [ -f "$1/cramfs.img" ] && [ -L "$1/bin/netagent" ] && [ -d "$1/cramfs" ]; }

MNT= OWN_MOUNT=
if [ -z "$target" ]; then
    for d in /media/*/* /media/* /run/media/*/* /mnt/*; do
        if [ -d "$d" ] && is_ebrmain "$d"; then MNT=$d; break; fi
    done
    if [ -z "$MNT" ]; then
        echo "Keine eingehängte /ebrmain-Partition gefunden. Partitionen:" >&2
        lsblk -o NAME,SIZE,FSTYPE,LABEL,MOUNTPOINT >&2
        die "Partition angeben, z. B.: sudo $0 $cmd /dev/sdb2 (die ~400-MB-ext2-Partition der Karte)"
    fi
elif [ -b "$target" ]; then
    MNT=$(findmnt -nro TARGET --source "$target" 2>/dev/null | head -1 || true)
    if [ -z "$MNT" ]; then
        MNT=$(mktemp -d /tmp/pb-ebrmain.XXXXXX)
        mount "$target" "$MNT"
        OWN_MOUNT=1
    fi
else
    MNT=$target
fi
cleanup() { if [ -n "$OWN_MOUNT" ]; then sync; umount "$MNT" && rmdir "$MNT"; fi; }
trap cleanup EXIT
is_ebrmain "$MNT" || die "$MNT ist keine PocketBook-/ebrmain-Partition (cramfs.img, bin/netagent fehlen)"
echo "Partition: $MNT (Firmware $(cat "$MNT/.version" 2>/dev/null || echo ?))"

M=$MNT/hassframe
status() {
    if [ -f "$M/mod" ]; then echo "SD-Mod: installiert"; else echo "SD-Mod: nicht installiert"; fi
    for s in $SERVICES net_configurator.app; do
        printf '  %-32s -> %s\n' "$s" "$(readlink "$MNT/bin/$s" 2>/dev/null || echo FEHLT)"
    done
}

case $cmd in
status)
    status
    ;;
install)
    [ -f "$M/mod" ] && { status; die "schon installiert"; }
    for s in $SERVICES net_configurator.app; do
        [ -L "$MNT/bin/$s" ] || die "bin/$s ist kein Symlink, unerwartete Firmware: nichts geändert"
        case $(readlink "$MNT/bin/$s") in ../hassframe/*) die "bin/$s zeigt schon auf die Mod";; esac
    done
    backup=pb-ebrmain-bin-$(date +%Y%m%d-%H%M%S).tar
    tar -C "$MNT" -cf "$backup" bin
    echo "Sicherung von /ebrmain/bin: $PWD/$backup"
    mkdir -p "$M"
    : > "$M/orig.txt"
    for s in $SERVICES net_configurator.app; do
        printf '%s\t%s\n' "$s" "$(readlink "$MNT/bin/$s")" >> "$M/orig.txt"
    done
    cat > "$M/aus.sh" <<'EOS'
#!/bin/sh
# hassframe SD-Mod: Dienst der Firmware stillgelegt (Originale: /ebrmain/hassframe/orig.txt)
umask 0
echo "$(date +%s) ${0##*/} $*" >> /tmp/hassframe_dienste.log 2>/dev/null
exit 0
EOS
    cat > "$M/netzsuche.sh" <<'EOS'
#!/bin/sh
# hassframe SD-Mod: Netzsuche nur blockieren, solange hassframe.app läuft und das WLAN absichtlich aus ist
if [ -e /tmp/hassframe_funk_aus ] && pidof hassframe.app >/dev/null 2>&1; then
    umask 0
    echo "$(date +%s) $*" >> /tmp/hassframe_netzsuche.log 2>/dev/null
    exit 0
fi
exec /ebrmain/bin/net_configurator "$@"
EOS
    printf 'hassframe SD-Mod, installiert %s\nRückgängig: sudo tools/pb5-mod.sh restore\n' "$(date)" > "$M/mod"
    chmod 755 "$M" "$M/aus.sh" "$M/netzsuche.sh"
    chmod 644 "$M/orig.txt" "$M/mod"
    for s in $SERVICES; do ln -sfn ../hassframe/aus.sh "$MNT/bin/$s"; done
    ln -sfn ../hassframe/netzsuche.sh "$MNT/bin/net_configurator.app"
    sync
    status
    ;;
restore)
    [ -f "$M/orig.txt" ] || die "keine Mod gefunden ($M/orig.txt fehlt)"
    while IFS="$(printf '\t')" read -r s t; do
        [ -n "$s" ] && [ -n "$t" ] && ln -sfn "$t" "$MNT/bin/$s"
    done < "$M/orig.txt"
    rm -rf "$M"
    sync
    status
    ;;
esac
