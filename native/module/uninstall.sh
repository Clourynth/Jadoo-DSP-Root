#!/system/bin/sh
# Bind mounts disappear on the next boot. Only the working copies need cleaning.
rm -rf "${0%/*}/work"
