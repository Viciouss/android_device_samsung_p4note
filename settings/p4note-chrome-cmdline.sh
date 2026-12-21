#!/system/bin/sh
#
# Writes or removes Chrome's command line file according to the properties
# set by P4noteSettings. Started by p4note-settings.rc in the shell domain,
# init itself must not write to /data/local/tmp.

FILE=/data/local/tmp/chrome-command-line

# Keep the default flags in sync with SettingsFragment.java
enabled=$(getprop persist.sys.p4note.chrome_cmdline_enabled 1)
flags=$(getprop persist.sys.p4note.chrome_cmdline "--disable-es3-gl-context")

if [ "$enabled" = "1" ]; then
    umask 022
    # Chrome skips the first token like argv[0]
    echo "_ $flags" > $FILE.tmp && mv -f $FILE.tmp $FILE
else
    rm -f $FILE
fi
