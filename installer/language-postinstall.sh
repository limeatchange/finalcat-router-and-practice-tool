#!/bin/sh
# Records the language picked in the installer. The app adopts it once at its next launch.
D="/Library/Application Support/Finalcat Router"
mkdir -p "$D" && echo "@LANGUAGE@ $(date +%s)" > "$D/installer-language" && chmod 755 "$D" && chmod 644 "$D/installer-language"
exit 0
