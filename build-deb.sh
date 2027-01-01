#!/bin/bash
# Build terminal9-9notepad-plugin_1.0-1_amd64.deb — payload lands in
# /usr/lib/terminal9-plugins/; lifecycle is terminal9-plugin-maint's job.
set -euo pipefail
cd "$(dirname "$0")"
PKG=terminal9-9notepad-plugin
VER=1.0-1
WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT
P=$WORK/$PKG/usr/lib/terminal9-plugins/$PKG
mkdir -p "$P" "$WORK/$PKG/DEBIAN"

while IFS='|' read -r src dest mode; do
    [ -n "$src" ] || continue
    install -m"$mode" "$src" "$P/$dest"
done < files.list
install -m644 files.list seeds.list stale-loaders "$P/"

cat > "$WORK/$PKG/DEBIAN/control" <<EOM
Package: $PKG
Version: $VER
Section: misc
Priority: optional
Architecture: amd64
Depends: terminal9 (>= 3.9.30)
Maintainer: 0hex01 <0hex01@primarymail.org>
Description: Text-editor window for Terminal9 — pane on top, editor below. Created by 0hex01.
EOM
# Register in terminal9's plugin-packages registry so `plugin 9notepad.bash`
# routes through `apt install` for managed upgrades. The registry is owned
# by the terminal9 package and is rewritten when terminal9 upgrades, so the
# trigger re-runs this postinst and the entry is re-appended (grep-guarded).
cat > "$WORK/$PKG/DEBIAN/postinst" <<EOM
#!/bin/sh
/usr/libexec/terminal9-plugin-maint install $PKG || exit \$?
REG=/usr/share/terminal9/plugin-packages
if [ -f "\$REG" ] && ! grep -qF "$PKG" "\$REG"; then
    printf '9notepad.bash\t$PKG\n' >> "\$REG"
fi
exit 0
EOM
cat > "$WORK/$PKG/DEBIAN/postrm" <<EOM
#!/bin/sh
case \$1 in
remove|purge)
    /usr/libexec/terminal9-plugin-maint remove $PKG
    REG=/usr/share/terminal9/plugin-packages
    [ -f "\$REG" ] && sed -i '/^9notepad\\.bash[[:space:]]/d' "\$REG"
    ;;
esac
exit 0
EOM
printf 'interest-noawait /usr/share/terminal9/plugin-packages\n' \
    > "$WORK/$PKG/DEBIAN/triggers"
chmod 755 "$WORK/$PKG/DEBIAN/postinst" "$WORK/$PKG/DEBIAN/postrm"
chmod 644 "$WORK/$PKG/DEBIAN/triggers"

dpkg-deb --root-owner-group --build "$WORK/$PKG" "${PKG}_${VER}_amd64.deb"
echo "built ${PKG}_${VER}_amd64.deb"
